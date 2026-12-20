#include "pci.h"
#include "io.h"
#include "memory.h"
#include "paging.h"
#include "string.h"

#define PCI_CONFIG_ADDR 0xCF8
#define PCI_CONFIG_DATA 0xCFC

static pci_device_t g_devices[PCI_MAX_DEVICES];
static uint32_t g_count;

static uint32_t cfg_addr(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off)
{
    return 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
           ((uint32_t)fn << 8) | ((uint32_t)off & 0xFCu);
}

uint32_t pci_config_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off)
{
    outl(PCI_CONFIG_ADDR, cfg_addr(bus, dev, fn, off));
    return inl(PCI_CONFIG_DATA);
}

uint16_t pci_config_read16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off)
{
    uint32_t v = pci_config_read32(bus, dev, fn, off & 0xFCu);
    return (uint16_t)(v >> ((off & 2u) * 8u));
}

uint8_t pci_config_read8(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off)
{
    uint32_t v = pci_config_read32(bus, dev, fn, off & 0xFCu);
    return (uint8_t)(v >> ((off & 3u) * 8u));
}

void pci_config_write32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t value)
{
    outl(PCI_CONFIG_ADDR, cfg_addr(bus, dev, fn, off));
    outl(PCI_CONFIG_DATA, value);
}

void pci_init(void)
{
    g_count = 0;
    memset(g_devices, 0, sizeof(g_devices));

    for (uint32_t bus = 0; bus < 256; bus++) {
        for (uint32_t dev = 0; dev < 32; dev++) {
            for (uint32_t fn = 0; fn < 8; fn++) {
                uint16_t vendor = pci_config_read16((uint8_t)bus, (uint8_t)dev, (uint8_t)fn, 0x00);
                if (vendor == 0xFFFFu) {
                    if (fn == 0) {
                        break;
                    }
                    continue;
                }
                uint8_t header = pci_config_read8((uint8_t)bus, (uint8_t)dev, (uint8_t)fn, 0x0E);
                if (fn > 0 && (header & 0x80u) == 0) {
                    break; /* single-function device */
                }
                if (g_count >= PCI_MAX_DEVICES) {
                    return;
                }

                pci_device_t *d = &g_devices[g_count++];
                d->bus = (uint8_t)bus;
                d->device = (uint8_t)dev;
                d->function = (uint8_t)fn;
                d->vendor = vendor;
                d->dev_id = pci_config_read16(d->bus, d->device, d->function, 0x02);
                d->class_code = pci_config_read8(d->bus, d->device, d->function, 0x0B);
                d->subclass = pci_config_read8(d->bus, d->device, d->function, 0x0A);
                d->prog_if = pci_config_read8(d->bus, d->device, d->function, 0x09);
                d->header_type = header;
                d->irq_line = pci_config_read8(d->bus, d->device, d->function, 0x3C);
                d->irq_pin = pci_config_read8(d->bus, d->device, d->function, 0x3D);

                for (uint8_t bar = 0; bar < 6;) {
                    uint32_t val = pci_config_read32(d->bus, d->device, d->function,
                                                     (uint8_t)(0x10 + bar * 4));
                    if (val == 0) {
                        bar++;
                        continue;
                    }
                    if (val & 1u) { /* I/O space */
                        d->bar_addr[bar] = val & ~0x3u;
                        d->bar_is_io[bar] = true;
                        bar++;
                    } else if (((val >> 1) & 3u) == 2u) { /* 64-bit memory */
                        uint32_t hi = pci_config_read32(d->bus, d->device, d->function,
                                                        (uint8_t)(0x10 + (bar + 1) * 4));
                        d->bar_addr[bar] = (val & ~0xFu) | ((uint64_t)hi << 32);
                        bar = (uint8_t)(bar + 2);
                    } else { /* 32-bit memory */
                        d->bar_addr[bar] = val & ~0xFu;
                        bar++;
                    }
                }
            }
        }
    }
}

uint32_t pci_count(void)
{
    return g_count;
}

const pci_device_t *pci_get(uint32_t index)
{
    return index < g_count ? &g_devices[index] : NULL;
}

const pci_device_t *pci_find(uint16_t vendor, uint16_t dev_id, uint32_t start_index)
{
    for (uint32_t i = start_index; i < g_count; i++) {
        if (g_devices[i].vendor == vendor && g_devices[i].dev_id == dev_id) {
            return &g_devices[i];
        }
    }
    return NULL;
}

bool pci_enable_device(const pci_device_t *dev)
{
    if (!dev) {
        return false;
    }
    uint32_t cmd = pci_config_read32(dev->bus, dev->device, dev->function, 0x04);
    cmd |= (1u << 1) | (1u << 2); /* memory space + bus master */
    pci_config_write32(dev->bus, dev->device, dev->function, 0x04, cmd);
    return true;
}

uint64_t pci_bar_size(const pci_device_t *dev, uint8_t bar)
{
    if (!dev || bar >= 6) {
        return 0;
    }
    uint8_t off = (uint8_t)(0x10 + bar * 4);
    uint32_t saved_lo = pci_config_read32(dev->bus, dev->device, dev->function, off);
    if (saved_lo == 0) {
        return 0;
    }
    pci_config_write32(dev->bus, dev->device, dev->function, off, 0xFFFFFFFFu);
    uint32_t mask_lo = pci_config_read32(dev->bus, dev->device, dev->function, off);
    pci_config_write32(dev->bus, dev->device, dev->function, off, saved_lo);

    uint64_t mask;
    if (saved_lo & 1u) {
        mask = mask_lo & ~0x3u;
        return (uint32_t)(~mask + 1u); /* I/O space is 32-bit */
    }
    if (((saved_lo >> 1) & 3u) == 2u) {
        uint32_t saved_hi = pci_config_read32(dev->bus, dev->device, dev->function, (uint8_t)(off + 4));
        pci_config_write32(dev->bus, dev->device, dev->function, (uint8_t)(off + 4), 0xFFFFFFFFu);
        uint32_t mask_hi = pci_config_read32(dev->bus, dev->device, dev->function, (uint8_t)(off + 4));
        pci_config_write32(dev->bus, dev->device, dev->function, (uint8_t)(off + 4), saved_hi);
        mask = ((uint64_t)mask_hi << 32) | (mask_lo & ~0xFu);
        return mask == 0 ? 0 : ~mask + 1u;
    }
    mask = mask_lo & ~0xFu;
    return (uint32_t)(~mask + 1u); /* 32-bit memory BAR */
}

bool pci_map_bar(const pci_device_t *dev, uint8_t bar, uint64_t *base_out)
{
    if (!dev || bar >= 6 || dev->bar_addr[bar] == 0 || dev->bar_is_io[bar]) {
        return false;
    }
    uint64_t size = pci_bar_size(dev, bar);
    if (size == 0) {
        return false;
    }
    uint64_t map_size = (size + PAGE_SIZE - 1u) & ~(uint64_t)(PAGE_SIZE - 1u);
    if (!paging_map(dev->bar_addr[bar], dev->bar_addr[bar], map_size, PTE_WRITE | PTE_NX)) {
        return false;
    }
    *base_out = dev->bar_addr[bar];
    return true;
}

uint8_t pci_cap_first(const pci_device_t *dev)
{
    if (!dev) {
        return 0xFF;
    }
    uint16_t status = pci_config_read16(dev->bus, dev->device, dev->function, 0x06);
    if (!(status & (1u << 4))) {
        return 0xFF; /* no capability list */
    }
    uint8_t cap = pci_config_read8(dev->bus, dev->device, dev->function, 0x34) & 0xFCu;
    return cap >= 0x40 ? cap : 0xFF;
}

uint8_t pci_cap_next(const pci_device_t *dev, uint8_t cap)
{
    if (!dev || cap == 0xFF) {
        return 0xFF;
    }
    uint8_t next = pci_config_read8(dev->bus, dev->device, dev->function, (uint8_t)(cap + 1)) & 0xFCu;
    return next >= 0x40 ? next : 0xFF;
}

uint8_t pci_cap_id(const pci_device_t *dev, uint8_t cap)
{
    if (!dev || cap == 0xFF) {
        return 0xFF;
    }
    return pci_config_read8(dev->bus, dev->device, dev->function, cap);
}
