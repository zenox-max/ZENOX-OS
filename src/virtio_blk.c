#include "virtio_blk.h"
#include "block.h"
#include "pci.h"
#include "paging.h"
#include "memory.h"
#include "timer.h"
#include "thread.h"
#include "io.h"
#include "string.h"

/*
 * virtio-blk over the modern virtio-pci interface (MMIO BARs).
 *
 * Transport: PCI (QEMU q35, virtio-blk-pci). Only the modern (VIRTIO 1.0+)
 * interface is supported; a legacy-only device is rejected. Requests are
 * synchronous: one three-descriptor chain is submitted and the used ring is
 * polled with a timeout. Interrupt delivery is not wired (the device's PCI
 * IRQ stays masked at the I/O APIC), which is documented, not assumed.
 */

#define VIRTIO_PCI_CAP_VNDR      0x09
#define VIRTIO_PCI_CAP_COMMON    1
#define VIRTIO_PCI_CAP_NOTIFY    2
#define VIRTIO_PCI_CAP_ISR       3
#define VIRTIO_PCI_CAP_DEVICE    4

#define VIRTIO_STATUS_ACK        1
#define VIRTIO_STATUS_DRIVER     2
#define VIRTIO_STATUS_DRIVER_OK  4
#define VIRTIO_STATUS_FEAT_OK    8
#define VIRTIO_STATUS_FAILED     0x80

#define VIRTIO_F_VERSION_1       32

#define VIRTQ_DESC_F_NEXT        1
#define VIRTQ_DESC_F_WRITE       2

#define VIRTIO_BLK_T_IN          0
#define VIRTIO_BLK_T_OUT         1

#define VIRTIO_BLK_MAX_QUEUE     256
#define VIRTIO_BLK_TIMEOUT_TICKS 200 /* 2 s at 100 Hz */

typedef struct {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} vring_desc_t;

typedef struct {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[];
} vring_avail_t;

typedef struct {
    uint32_t id;
    uint32_t len;
} vring_used_elem_t;

typedef struct {
    uint16_t flags;
    uint16_t idx;
    vring_used_elem_t ring[];
} vring_used_t;

typedef struct {
    uint32_t type;
    uint32_t reserved;
    uint64_t sector;
} virtio_blk_hdr_t;

typedef struct {
    bool     present;
    const pci_device_t *pci;
    uint64_t common;
    uint64_t notify;
    uint64_t isr;
    uint64_t device;
    uint32_t notify_multiplier;
    uint16_t queue_size;
    uint16_t queue_notify_off;
    uint64_t desc_phys;
    uint64_t avail_phys;
    uint64_t used_phys;
    uint64_t req_phys;
    uint64_t capacity;
    uint64_t features;
    uint16_t last_used;
    uint32_t requests;
    uint32_t errors;
    uint32_t timeouts;
    const char *error;
    block_device_t block;
} virtio_blk_t;

static virtio_blk_t g_blk;
static mutex_t g_lock;

/* ---------------------------------------------------------------- */
/* MMIO helpers (little-endian x86)                                  */
/* ---------------------------------------------------------------- */
static inline uint8_t  vread8(uint64_t base, uint32_t off)  { return *(volatile uint8_t *)(uintptr_t)(base + off); }
static inline uint16_t vread16(uint64_t base, uint32_t off) { return *(volatile uint16_t *)(uintptr_t)(base + off); }
static inline uint32_t vread32(uint64_t base, uint32_t off) { return *(volatile uint32_t *)(uintptr_t)(base + off); }
static inline uint64_t vread64(uint64_t base, uint32_t off) { return *(volatile uint64_t *)(uintptr_t)(base + off); }
static inline void vwrite8(uint64_t base, uint32_t off, uint8_t v)   { *(volatile uint8_t *)(uintptr_t)(base + off) = v; }
static inline void vwrite16(uint64_t base, uint32_t off, uint16_t v) { *(volatile uint16_t *)(uintptr_t)(base + off) = v; }
static inline void vwrite32(uint64_t base, uint32_t off, uint32_t v) { *(volatile uint32_t *)(uintptr_t)(base + off) = v; }
static inline void vwrite64(uint64_t base, uint32_t off, uint64_t v) { *(volatile uint64_t *)(uintptr_t)(base + off) = v; }

/* Common configuration fields (virtio 1.0). */
#define VQ_DEV_FEATURE_SEL    0x00
#define VQ_DEV_FEATURE        0x04
#define VQ_DRIVER_FEATURE_SEL 0x08
#define VQ_DRIVER_FEATURE     0x0C
#define VQ_DEVICE_STATUS      0x14
#define VQ_QUEUE_SELECT       0x16
#define VQ_QUEUE_SIZE         0x18
#define VQ_QUEUE_ENABLE       0x1C
#define VQ_QUEUE_NOTIFY_OFF   0x1E
#define VQ_QUEUE_DESC         0x20
#define VQ_QUEUE_DRIVER       0x28
#define VQ_QUEUE_DEVICE       0x30

static void status_set(uint8_t bits)
{
    vwrite8(g_blk.common, VQ_DEVICE_STATUS,
            (uint8_t)(vread8(g_blk.common, VQ_DEVICE_STATUS) | bits));
}

static uint64_t read_device_features(void)
{
    vwrite32(g_blk.common, VQ_DEV_FEATURE_SEL, 0);
    uint64_t lo = vread32(g_blk.common, VQ_DEV_FEATURE);
    vwrite32(g_blk.common, VQ_DEV_FEATURE_SEL, 1);
    uint64_t hi = vread32(g_blk.common, VQ_DEV_FEATURE);
    return lo | (hi << 32);
}

static void write_driver_features(uint64_t features)
{
    vwrite32(g_blk.common, VQ_DRIVER_FEATURE_SEL, 0);
    vwrite32(g_blk.common, VQ_DRIVER_FEATURE, (uint32_t)features);
    vwrite32(g_blk.common, VQ_DRIVER_FEATURE_SEL, 1);
    vwrite32(g_blk.common, VQ_DRIVER_FEATURE, (uint32_t)(features >> 32));
}

static void blk_reset(void)
{
    vwrite8(g_blk.common, VQ_DEVICE_STATUS, 0);
    for (int i = 0; i < 100000 && vread8(g_blk.common, VQ_DEVICE_STATUS) != 0; i++) {
    }
}

/* ---------------------------------------------------------------- */
/* Request path                                                     */
/* ---------------------------------------------------------------- */
static bool kernel_buffer_ok(uint64_t addr, uint64_t len)
{
    if (addr == 0 || len == 0 || addr >= PAGING_USER_BASE) {
        return false; /* never user memory */
    }
    uint64_t end;
    if (__builtin_add_overflow(addr, len, &end)) {
        return false;
    }
    for (uint64_t page = addr & ~(uint64_t)(PAGE_SIZE - 1u); page < end; page += PAGE_SIZE) {
        page_flags_t f;
        if (!paging_query(page, &f) || !f.present || !f.write || f.user) {
            return false;
        }
    }
    return true;
}

static int virtio_blk_request(block_device_t *bdev, uint64_t lba, uint32_t count,
                              void *buffer, uint32_t type)
{
    (void)bdev;
    virtio_blk_t *d = &g_blk;
    if (!d->present) {
        return BLOCK_ENODEV;
    }
    if (count == 0 || count > BLOCK_MAX_SECTORS) {
        return BLOCK_EINVAL;
    }
    const uint64_t bytes = (uint64_t)count * 512u;
    if (lba >= d->capacity || lba + count > d->capacity) {
        return BLOCK_EINVAL;
    }
    if (!kernel_buffer_ok((uint64_t)(uintptr_t)buffer, bytes)) {
        return BLOCK_EINVAL;
    }

    const bool locked = sched_started();
    if (locked) {
        mutex_lock(&g_lock);
    }

    virtio_blk_hdr_t *hdr = (virtio_blk_hdr_t *)(uintptr_t)d->req_phys;
    hdr->type = type;
    hdr->reserved = 0;
    hdr->sector = lba;
    volatile uint8_t *status = (volatile uint8_t *)(uintptr_t)(d->req_phys + sizeof(virtio_blk_hdr_t));
    *status = 0xFF;

    vring_desc_t *desc = (vring_desc_t *)(uintptr_t)d->desc_phys;
    desc[0].addr = d->req_phys;
    desc[0].len = sizeof(virtio_blk_hdr_t);
    desc[0].flags = VIRTQ_DESC_F_NEXT;
    desc[0].next = 1;
    desc[1].addr = (uint64_t)(uintptr_t)buffer;
    desc[1].len = (uint32_t)bytes;
    desc[1].flags = (uint16_t)(VIRTQ_DESC_F_NEXT | (type == VIRTIO_BLK_T_IN ? VIRTQ_DESC_F_WRITE : 0));
    desc[1].next = 2;
    desc[2].addr = d->req_phys + sizeof(virtio_blk_hdr_t);
    desc[2].len = 1;
    desc[2].flags = VIRTQ_DESC_F_WRITE;
    desc[2].next = 0;

    vring_avail_t *avail = (vring_avail_t *)(uintptr_t)d->avail_phys;
    avail->ring[avail->idx % d->queue_size] = 0;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    avail->idx = (uint16_t)(avail->idx + 1u);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    vwrite16(d->notify, (uint32_t)d->queue_notify_off * d->notify_multiplier, 0);

    vring_used_t *used = (vring_used_t *)(uintptr_t)d->used_phys;
    const uint64_t deadline = timer_ticks() + VIRTIO_BLK_TIMEOUT_TICKS;
    while (used->idx == d->last_used) {
        if (timer_ticks() > deadline) {
            d->timeouts++;
            d->errors++;
            d->present = false; /* best-effort recovery: reset and disable */
            blk_reset();
            if (locked) {
                mutex_unlock(&g_lock);
            }
            return BLOCK_ETIMEDOUT;
        }
        __asm__ volatile("pause");
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    d->last_used = used->idx;
    const vring_used_elem_t *elem = &used->ring[(d->last_used - 1u) % d->queue_size];

    int result = BLOCK_OK;
    if (*status != 0 || elem->id != 0) {
        result = BLOCK_EIO;
        d->errors++;
    }
    if (d->isr != 0) {
        (void)vread8(d->isr, 0); /* clear the interrupt status */
    }
    d->requests++;
    if (locked) {
        mutex_unlock(&g_lock);
    }
    return result;
}

static int virtio_blk_read(block_device_t *bdev, uint64_t lba, uint32_t count, void *buffer)
{
    return virtio_blk_request(bdev, lba, count, buffer, VIRTIO_BLK_T_IN);
}

static int virtio_blk_write(block_device_t *bdev, uint64_t lba, uint32_t count, void *buffer)
{
    return virtio_blk_request(bdev, lba, count, buffer, VIRTIO_BLK_T_OUT);
}

/* ---------------------------------------------------------------- */
/* Initialization                                                   */
/* ---------------------------------------------------------------- */
bool virtio_blk_init(void)
{
    memset(&g_blk, 0, sizeof(g_blk));
    mutex_init(&g_lock);

    const pci_device_t *pci = pci_find(PCI_VENDOR_VIRTIO, PCI_DEV_VIRTIO_BLK_LEGACY, 0);
    if (!pci) {
        pci = pci_find(PCI_VENDOR_VIRTIO, PCI_DEV_VIRTIO_BLK_MODERN, 0);
    }
    if (!pci) {
        g_blk.error = "no virtio-blk device";
        return false;
    }
    g_blk.pci = pci;
    if (!pci_enable_device(pci)) {
        g_blk.error = "cannot enable PCI device";
        return false;
    }

    /* Locate the virtio capabilities. */
    uint64_t bar_base[6] = { 0 };
    uint8_t cap = pci_cap_first(pci);
    while (cap != 0xFF) {
        if (pci_cap_id(pci, cap) == VIRTIO_PCI_CAP_VNDR) {
            uint8_t cfg_type = pci_config_read8(pci->bus, pci->device, pci->function, (uint8_t)(cap + 3));
            uint8_t bar = pci_config_read8(pci->bus, pci->device, pci->function, (uint8_t)(cap + 4));
            uint32_t offset = pci_config_read32(pci->bus, pci->device, pci->function, (uint8_t)(cap + 8));
            /* Only the common/notify/ISR/device capabilities live in MMIO BARs.
             * Type 5 is the config-access region, which we do not use. */
            if (cfg_type >= VIRTIO_PCI_CAP_COMMON && cfg_type <= VIRTIO_PCI_CAP_DEVICE) {
                if (bar >= 6) {
                    g_blk.error = "virtio capability has an invalid BAR";
                    return false;
                }
                if (bar_base[bar] == 0) {
                    if (!pci_map_bar(pci, bar, &bar_base[bar])) {
                        g_blk.error = "cannot map virtio BAR";
                        return false;
                    }
                }
                switch (cfg_type) {
                case VIRTIO_PCI_CAP_COMMON:
                    g_blk.common = bar_base[bar] + offset;
                    break;
                case VIRTIO_PCI_CAP_NOTIFY:
                    g_blk.notify = bar_base[bar] + offset;
                    g_blk.notify_multiplier = pci_config_read32(pci->bus, pci->device, pci->function,
                                                               (uint8_t)(cap + 16));
                    break;
                case VIRTIO_PCI_CAP_ISR:
                    g_blk.isr = bar_base[bar] + offset;
                    break;
                case VIRTIO_PCI_CAP_DEVICE:
                    g_blk.device = bar_base[bar] + offset;
                    break;
                default:
                    break;
                }
            }
        }
        cap = pci_cap_next(pci, cap);
    }
    if (g_blk.common == 0 || g_blk.notify == 0 || g_blk.device == 0) {
        g_blk.error = "missing virtio PCI capabilities";
        return false;
    }

    blk_reset();
    status_set(VIRTIO_STATUS_ACK);
    status_set(VIRTIO_STATUS_DRIVER);

    const uint64_t features = read_device_features();
    g_blk.features = features;
    if ((features & (1ull << VIRTIO_F_VERSION_1)) == 0) {
        g_blk.error = "legacy-only virtio device (VIRTIO_F_VERSION_1 required)";
        return false;
    }
    write_driver_features(1ull << VIRTIO_F_VERSION_1);
    status_set(VIRTIO_STATUS_FEAT_OK);
    if ((vread8(g_blk.common, VQ_DEVICE_STATUS) & VIRTIO_STATUS_FEAT_OK) == 0) {
        g_blk.error = "feature negotiation rejected";
        return false;
    }

    vwrite16(g_blk.common, VQ_QUEUE_SELECT, 0);
    uint16_t qsize = vread16(g_blk.common, VQ_QUEUE_SIZE);
    if (qsize == 0 || qsize > VIRTIO_BLK_MAX_QUEUE) {
        g_blk.error = "unsupported queue size";
        return false;
    }
    g_blk.queue_size = qsize;

    const uint64_t desc_bytes = (uint64_t)qsize * sizeof(vring_desc_t);
    const uint64_t avail_bytes = 4u + 2ull * qsize + 2u;
    const uint64_t used_bytes = 4u + 8ull * qsize + 2u;
    g_blk.desc_phys = pmm_alloc_pages((size_t)((desc_bytes + PAGE_SIZE - 1u) / PAGE_SIZE));
    g_blk.avail_phys = pmm_alloc_pages((size_t)((avail_bytes + PAGE_SIZE - 1u) / PAGE_SIZE));
    g_blk.used_phys = pmm_alloc_pages((size_t)((used_bytes + PAGE_SIZE - 1u) / PAGE_SIZE));
    g_blk.req_phys = pmm_alloc_pages(1);
    if (!g_blk.desc_phys || !g_blk.avail_phys || !g_blk.used_phys || !g_blk.req_phys) {
        g_blk.error = "out of memory for virtqueue";
        return false;
    }

    vwrite64(g_blk.common, VQ_QUEUE_DESC, g_blk.desc_phys);
    vwrite64(g_blk.common, VQ_QUEUE_DRIVER, g_blk.avail_phys);
    vwrite64(g_blk.common, VQ_QUEUE_DEVICE, g_blk.used_phys);
    vwrite16(g_blk.common, VQ_QUEUE_ENABLE, 1);
    g_blk.queue_notify_off = vread16(g_blk.common, VQ_QUEUE_NOTIFY_OFF);

    g_blk.capacity = vread64(g_blk.device, 0); /* in 512-byte sectors */
    if (g_blk.capacity == 0) {
        g_blk.error = "device reports zero capacity";
        return false;
    }

    status_set(VIRTIO_STATUS_DRIVER_OK);
    if (vread8(g_blk.common, VQ_DEVICE_STATUS) & VIRTIO_STATUS_FAILED) {
        g_blk.error = "device failed after driver setup";
        return false;
    }

    g_blk.block.name[0] = 'v';
    strncpy(g_blk.block.name, "vblk0", BLOCK_NAME_MAX - 1);
    g_blk.block.sector_size = 512;
    g_blk.block.sector_count = g_blk.capacity;
    g_blk.block.read_only = false;
    g_blk.block.read = virtio_blk_read;
    g_blk.block.write = virtio_blk_write;
    g_blk.block.private_data = &g_blk;
    if (block_register(&g_blk.block) != BLOCK_OK) {
        g_blk.error = "block layer rejected the device";
        return false;
    }

    g_blk.present = true;
    return true;
}

bool virtio_blk_present(void) { return g_blk.present; }
uint16_t virtio_blk_queue_size(void) { return g_blk.queue_size; }
uint64_t virtio_blk_features(void) { return g_blk.features; }
uint64_t virtio_blk_capacity_sectors(void) { return g_blk.capacity; }
uint64_t virtio_blk_timeouts(void) { return g_blk.timeouts; }
const char *virtio_blk_error(void) { return g_blk.error ? g_blk.error : "ok"; }
