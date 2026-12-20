#include "memory.h"
#include "efi.h"
#include "io.h"
#include "string.h"
#include <stdbool.h>

#define PMM_STATIC_PAGES (1u << 20)      /* 4 GiB emergency fallback bitmap */
#define PMM_MAX_PHYS     (1ull << 46)    /* 64 TiB sanity cap               */
#define PMM_HINT_NONE    (~0ull)

static void heap_init_caches(void);

static uint64_t  g_static_bitmap[PMM_STATIC_PAGES / 64u];
static uint64_t *g_bitmap;              /* NULL until pmm_init            */
static uint64_t  g_max_pfn;             /* one past the last managed PFN  */
static uint64_t  g_bitmap_pfn;          /* where a dynamic bitmap lives   */
static uint64_t  g_bitmap_pages;
static bool      g_bitmap_dynamic;
static uint64_t  g_hint = PMM_HINT_NONE;

static uint64_t  g_managed_pages;
static uint64_t  g_free_pages;
static uint64_t  g_alloc_pages;
static uint64_t  g_alloc_peak;
static uint64_t  g_alloc_failures;

static uint64_t  g_type_pages[16];
static uint64_t  g_total_bytes;
static uint64_t  g_fw_table_pages;

#define PMM_MAX_TABLE_PAGES 4096
static uint64_t g_fw_tables[PMM_MAX_TABLE_PAGES];

/*
 * The firmware's active page tables may live in Boot Services memory that
 * pmm_init() releases. Collect every table page reachable from CR3 and mark
 * them used so they cannot be recycled before paging_init() switches CR3.
 */
static void collect_fw_tables(uint64_t table, int level, uint64_t *count)
{
    if (table == 0 || *count >= PMM_MAX_TABLE_PAGES) {
        return;
    }
    g_fw_tables[(*count)++] = table >> 12;
    const uint64_t *entries = (const uint64_t *)(uintptr_t)table;
    for (int i = 0; i < 512; i++) {
        uint64_t e = entries[i];
        if (!(e & 1u) || level == 1 || (e & (1ull << 7))) {
            continue;
        }
        collect_fw_tables(e & 0x000FFFFFFFFFF000ull, level - 1, count);
    }
}

static inline bool bit_test(const uint64_t *bm, uint64_t idx)
{
    return (bm[idx >> 6] & (1ULL << (idx & 63))) != 0;
}

static inline void bit_set(uint64_t *bm, uint64_t idx)
{
    bm[idx >> 6] |= (1ULL << (idx & 63));
}

static inline void bit_clear(uint64_t *bm, uint64_t idx)
{
    bm[idx >> 6] &= ~(1ULL << (idx & 63));
}

static void release_region(uint64_t base, uint64_t pages)
{
    if ((base & (PAGE_SIZE - 1u)) != 0) {
        return;
    }
    uint64_t first = base >> 12;
    for (uint64_t i = 0; i < pages; i++) {
        uint64_t pfn = first + i;
        if (pfn == 0 || pfn >= g_max_pfn) {
            continue;
        }
        if (!bit_test(g_bitmap, pfn)) {
            continue; /* already free */
        }
        bit_clear(g_bitmap, pfn);
        g_free_pages++;
        g_managed_pages++;
    }
}

void pmm_init(const zx_memmap_t *mm)
{
    heap_init_caches();

    g_bitmap = NULL;
    g_max_pfn = 0;
    g_bitmap_pfn = 0;
    g_bitmap_pages = 0;
    g_bitmap_dynamic = false;
    g_hint = PMM_HINT_NONE;
    g_managed_pages = 0;
    g_free_pages = 0;
    g_alloc_pages = 0;
    g_alloc_peak = 0;
    g_alloc_failures = 0;
    g_total_bytes = 0;
    memset(g_type_pages, 0, sizeof(g_type_pages));

    if (!mm || !mm->map || mm->desc_size < sizeof(EFI_MEMORY_DESCRIPTOR)) {
        return;
    }

    /* Pass 1: extent of RAM-like memory (MMIO is not managed). */
    uint64_t max_end = 0;
    const uint8_t *p = (const uint8_t *)mm->map;
    for (uint64_t off = 0; off + mm->desc_size <= mm->map_size; off += mm->desc_size) {
        const EFI_MEMORY_DESCRIPTOR *d = (const EFI_MEMORY_DESCRIPTOR *)(p + off);
        uint64_t bytes = d->NumberOfPages * PAGE_SIZE;
        g_total_bytes += bytes;
        if (d->Type < 16) {
            g_type_pages[d->Type] += d->NumberOfPages;
        }
        if (d->Type == EfiMemoryMappedIO || d->Type == EfiMemoryMappedIOPortSpace) {
            continue;
        }
        /* Only RAM-like descriptors define the managed extent. Reserved and
         * Unusable entries can describe enormous address holes. */
        switch (d->Type) {
        case EfiLoaderCode:
        case EfiLoaderData:
        case EfiBootServicesCode:
        case EfiBootServicesData:
        case EfiRuntimeServicesCode:
        case EfiRuntimeServicesData:
        case EfiConventionalMemory:
        case EfiACPIReclaimMemory:
        case EfiACPIMemoryNVS:
            break;
        default:
            continue;
        }
        uint64_t end = d->PhysicalStart + bytes;
        if (end > max_end) {
            max_end = end;
        }
    }
    if (max_end > PMM_MAX_PHYS) {
        max_end = PMM_MAX_PHYS;
    }
    g_max_pfn = (max_end + PAGE_SIZE - 1u) / PAGE_SIZE;
    if (g_max_pfn < 2) {
        return;
    }

    uint64_t bitmap_bytes = ((g_max_pfn + 63u) / 64u) * 8u;
    uint64_t bitmap_pages = (bitmap_bytes + PAGE_SIZE - 1u) / PAGE_SIZE;

    /* Pass 2: host the bitmap in conventional RAM when possible. */
    for (uint64_t off = 0; off + mm->desc_size <= mm->map_size; off += mm->desc_size) {
        const EFI_MEMORY_DESCRIPTOR *d = (const EFI_MEMORY_DESCRIPTOR *)(p + off);
        if (d->Type != EfiConventionalMemory) {
            continue;
        }
        /* Never host the bitmap at physical address 0: it is indistinguishable
         * from a NULL pointer and the low page is not managed anyway. */
        if (d->PhysicalStart == 0 || d->NumberOfPages < bitmap_pages) {
            continue;
        }
        if (d->PhysicalStart + bitmap_pages * PAGE_SIZE <= g_max_pfn * PAGE_SIZE) {
            g_bitmap = (uint64_t *)(uintptr_t)d->PhysicalStart;
            g_bitmap_pfn = d->PhysicalStart >> 12;
            g_bitmap_pages = bitmap_pages;
            g_bitmap_dynamic = true;
            break;
        }
    }
    if (!g_bitmap) {
        /* Emergency fallback: manage only the first 4 GiB. */
        if (g_max_pfn > PMM_STATIC_PAGES) {
            g_max_pfn = PMM_STATIC_PAGES;
        }
        g_bitmap = g_static_bitmap;
        g_bitmap_dynamic = false;
        bitmap_bytes = ((g_max_pfn + 63u) / 64u) * 8u;
        bitmap_pages = 0;
    }

    memset(g_bitmap, 0xFF, bitmap_bytes);

    /* Pass 3: release memory the firmware no longer needs. */
    for (uint64_t off = 0; off + mm->desc_size <= mm->map_size; off += mm->desc_size) {
        const EFI_MEMORY_DESCRIPTOR *d = (const EFI_MEMORY_DESCRIPTOR *)(p + off);
        if (d->Type == EfiConventionalMemory ||
            d->Type == EfiBootServicesCode ||
            d->Type == EfiBootServicesData) {
            release_region(d->PhysicalStart, d->NumberOfPages);
        }
    }

    /* The bitmap itself must never be handed out. */
    for (uint64_t i = 0; i < g_bitmap_pages; i++) {
        uint64_t pfn = g_bitmap_pfn + i;
        if (!bit_test(g_bitmap, pfn)) {
            bit_set(g_bitmap, pfn);
            g_free_pages--;
        }
    }

    /* Keep the firmware's live page tables out of the free pool. */
    uint64_t table_count = 0;
    collect_fw_tables(read_cr3() & 0x000FFFFFFFFFF000ull, 3, &table_count);
    for (uint64_t i = 0; i < table_count; i++) {
        uint64_t pfn = g_fw_tables[i];
        if (pfn < g_max_pfn && !bit_test(g_bitmap, pfn)) {
            bit_set(g_bitmap, pfn);
            g_free_pages--;
            g_fw_table_pages++;
        }
    }

    g_hint = 1;
}

static uint64_t pmm_alloc_pages_locked(size_t count)
{
    if (count == 0 || !g_bitmap) {
        return 0;
    }
    if (count > g_free_pages || count > SIZE_MAX / PAGE_SIZE) {
        g_alloc_failures++;
        return 0;
    }
    if (g_max_pfn < 2) {
        g_alloc_failures++;
        return 0;
    }

    const uint64_t span = g_max_pfn - 1u; /* PFNs 1 .. g_max_pfn-1 */
    uint64_t start = (g_hint == PMM_HINT_NONE || g_hint >= g_max_pfn) ? 1 : g_hint;
    uint64_t run = 0;
    uint64_t run_start = 0;

    for (uint64_t scanned = 0; scanned < span; scanned++) {
        uint64_t pfn = 1 + ((start - 1 + scanned) % span);
        if (bit_test(g_bitmap, pfn)) {
            run = 0;
            continue;
        }
        if (run == 0) {
            run_start = pfn;
        }
        run++;
        if (run == count) {
            for (uint64_t i = 0; i < count; i++) {
                bit_set(g_bitmap, run_start + i);
            }
            g_free_pages -= count;
            g_alloc_pages += count;
            if (g_alloc_pages > g_alloc_peak) {
                g_alloc_peak = g_alloc_pages;
            }
            g_hint = run_start + count;
            if (g_hint >= g_max_pfn) {
                g_hint = 1;
            }
            uint64_t addr = run_start << 12;
            memset((void *)(uintptr_t)addr, 0, count * PAGE_SIZE);
            return addr;
        }
    }
    g_alloc_failures++;
    return 0;
}

uint64_t pmm_alloc_pages(size_t count)
{
    const uint64_t flags = irq_save();
    uint64_t result = pmm_alloc_pages_locked(count);
    irq_restore(flags);
    return result;
}

static void pmm_free_pages_locked(uint64_t addr, size_t count)
{
    if (!g_bitmap || (addr & (PAGE_SIZE - 1u)) != 0 || count == 0) {
        return;
    }
    uint64_t first = addr >> 12;
    for (uint64_t i = 0; i < count; i++) {
        uint64_t pfn = first + i;
        if (pfn == 0 || pfn >= g_max_pfn) {
            continue;
        }
        if (bit_test(g_bitmap, pfn)) {
            bit_clear(g_bitmap, pfn);
            g_free_pages++;
            if (g_alloc_pages > 0) {
                g_alloc_pages--;
            }
        }
    }
    if (g_hint == PMM_HINT_NONE || first < g_hint) {
        g_hint = first;
    }
}

void pmm_free_pages(uint64_t addr, size_t count)
{
    const uint64_t flags = irq_save();
    pmm_free_pages_locked(addr, count);
    irq_restore(flags);
}

/* ================================================================== */
/* Kernel heap: slab caches for small objects, page runs for big ones  */
/* ================================================================== */
#define HEAP_MAGIC  0x5A4E5848u /* "ZNXH" */
#define HEAP_FREED  0xDEADBEEFu

enum {
    ALLOC_SLAB = 0,
    ALLOC_LARGE = 1,
    ALLOC_ALIGNED = 2
};

typedef struct {
    uint32_t magic;
    uint16_t kind;
    uint16_t aux;     /* slab cache index, or log2(alignment) for aligned   */
    uint32_t size;    /* requested payload size                             */
    uint32_t pages;   /* large: page count; aligned: header offset from base */
} alloc_hdr_t;

typedef struct {
    uint32_t payload;
    uint32_t chunk;   /* header + payload, multiple of 16 */
    uint32_t per_slab;
    uint32_t slabs;
    uint32_t live;
    void    *free_list;
} slab_cache_t;

static const uint32_t g_slab_classes[] = {
    16, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024
};
#define SLAB_CLASS_COUNT (sizeof(g_slab_classes) / sizeof(g_slab_classes[0]))

static slab_cache_t g_caches[SLAB_CLASS_COUNT];

static uint64_t g_heap_live_bytes;
static uint64_t g_heap_peak_bytes;
static uint64_t g_heap_live_allocs;
static uint64_t g_heap_total_allocs;
static uint64_t g_heap_total_frees;
static uint64_t g_heap_slab_pages;
static uint64_t g_heap_large_pages;
static uint64_t g_heap_invalid_frees;
static uint64_t g_heap_double_frees;
static uint64_t g_heap_failures;

static void heap_init_caches(void)
{
    for (size_t i = 0; i < SLAB_CLASS_COUNT; i++) {
        slab_cache_t *c = &g_caches[i];
        c->payload = g_slab_classes[i];
        c->chunk = (uint32_t)((c->payload + sizeof(alloc_hdr_t) + 15u) & ~15u);
        c->per_slab = PAGE_SIZE / c->chunk;
        c->slabs = 0;
        c->live = 0;
        c->free_list = NULL;
    }
}

static void slab_push(slab_cache_t *c, alloc_hdr_t *h)
{
    *(void **)(h + 1) = c->free_list; /* link lives in the payload area */
    c->free_list = h;
}

static alloc_hdr_t *slab_pop(slab_cache_t *c)
{
    alloc_hdr_t *h = (alloc_hdr_t *)c->free_list;
    c->free_list = *(void **)(h + 1);
    return h;
}

static void heap_account_alloc(size_t size)
{
    g_heap_live_bytes += size;
    if (g_heap_live_bytes > g_heap_peak_bytes) {
        g_heap_peak_bytes = g_heap_live_bytes;
    }
    g_heap_live_allocs++;
    g_heap_total_allocs++;
}

static void *kmalloc_locked(size_t size)
{
    if (size == 0 || size > (1u << 30)) {
        return NULL;
    }

    for (size_t i = 0; i < SLAB_CLASS_COUNT; i++) {
        slab_cache_t *c = &g_caches[i];
        if (size > c->payload) {
            continue;
        }
        if (!c->free_list) {
            uint64_t page = pmm_alloc_pages(1);
            if (page == 0) {
                g_heap_failures++;
                return NULL;
            }
            c->slabs++;
            g_heap_slab_pages++;
            for (uint32_t k = 0; k < c->per_slab; k++) {
                slab_push(c, (alloc_hdr_t *)(uintptr_t)(page + (uint64_t)k * c->chunk));
            }
        }
        alloc_hdr_t *h = slab_pop(c);
        h->magic = HEAP_MAGIC;
        h->kind = ALLOC_SLAB;
        h->aux = (uint16_t)i;
        h->size = (uint32_t)size;
        h->pages = 0;
        c->live++;
        heap_account_alloc(size);
        return (void *)(h + 1);
    }

    /* Large allocation: one run of pages with a header at the base. */
    uint64_t total = (uint64_t)size + sizeof(alloc_hdr_t);
    uint64_t pages = (total + PAGE_SIZE - 1u) / PAGE_SIZE;
    if (pages == 0 || pages > 0xFFFFFFFFu) {
        g_heap_failures++;
        return NULL;
    }
    uint64_t base = pmm_alloc_pages((size_t)pages);
    if (base == 0) {
        g_heap_failures++;
        return NULL;
    }
    alloc_hdr_t *h = (alloc_hdr_t *)(uintptr_t)base;
    h->magic = HEAP_MAGIC;
    h->kind = ALLOC_LARGE;
    h->aux = 0;
    h->size = (uint32_t)size;
    h->pages = (uint32_t)pages;
    g_heap_large_pages += pages;
    heap_account_alloc(size);
    return (void *)(h + 1);
}

void *kmalloc(size_t size)
{
    const uint64_t flags = irq_save();
    void *result = kmalloc_locked(size);
    irq_restore(flags);
    return result;
}

void *kzalloc(size_t size)
{
    void *p = kmalloc(size);
    if (p) {
        memset(p, 0, size);
    }
    return p;
}

static void *kmalloc_aligned_locked(size_t size, size_t align)
{
    if (size == 0 || align == 0 || (align & (align - 1u)) != 0) {
        return NULL;
    }
    if (align <= 16) {
        return kmalloc(size);
    }
    if (align > (1u << 30) || size > (1u << 30)) {
        g_heap_failures++;
        return NULL;
    }

    uint64_t pages = ((uint64_t)size + align + sizeof(alloc_hdr_t) + PAGE_SIZE - 1u) / PAGE_SIZE;
    uint64_t base = pmm_alloc_pages((size_t)pages);
    if (base == 0) {
        g_heap_failures++;
        return NULL;
    }
    uint64_t payload = (base + sizeof(alloc_hdr_t) + align - 1u) & ~((uint64_t)align - 1u);
    alloc_hdr_t *h = (alloc_hdr_t *)(uintptr_t)(payload - sizeof(alloc_hdr_t));
    h->magic = HEAP_MAGIC;
    h->kind = ALLOC_ALIGNED;
    h->aux = 0;
    for (uint32_t a = align; a > 1u; a >>= 1) {
        h->aux++;
    }
    h->size = (uint32_t)size;
    h->pages = (uint32_t)((uintptr_t)h - base);
    g_heap_large_pages += pages;
    heap_account_alloc(size);
    return (void *)(uintptr_t)payload;
}

void *kmalloc_aligned(size_t size, size_t align)
{
    const uint64_t flags = irq_save();
    void *result = kmalloc_aligned_locked(size, align);
    irq_restore(flags);
    return result;
}

static void kfree_locked(void *ptr)
{
    if (!ptr) {
        return;
    }
    alloc_hdr_t *h = (alloc_hdr_t *)ptr - 1;
    if (h->magic == HEAP_FREED) {
        g_heap_double_frees++;
        return;
    }
    if (h->magic != HEAP_MAGIC || h->kind > ALLOC_ALIGNED) {
        g_heap_invalid_frees++;
        return;
    }

    g_heap_total_frees++;
    if (g_heap_live_allocs > 0) {
        g_heap_live_allocs--;
    }
    if (g_heap_live_bytes >= h->size) {
        g_heap_live_bytes -= h->size;
    }

    switch (h->kind) {
    case ALLOC_SLAB: {
        slab_cache_t *c = &g_caches[h->aux];
        h->magic = HEAP_FREED;
        if (c->live > 0) {
            c->live--;
        }
        slab_push(c, h);
        break;
    }
    case ALLOC_LARGE:
        h->magic = HEAP_FREED;
        if (g_heap_large_pages >= h->pages) {
            g_heap_large_pages -= h->pages;
        }
        pmm_free_pages((uint64_t)(uintptr_t)h, h->pages);
        break;
    case ALLOC_ALIGNED: {
        uint64_t offset = h->pages;
        uint64_t align = 1ull << h->aux;
        uint64_t pages = ((uint64_t)h->size + align + sizeof(alloc_hdr_t) + PAGE_SIZE - 1u) / PAGE_SIZE;
        uint64_t base = (uint64_t)(uintptr_t)h - offset;
        h->magic = HEAP_FREED;
        if (g_heap_large_pages >= pages) {
            g_heap_large_pages -= pages;
        }
        pmm_free_pages(base, (size_t)pages);
        break;
    }
    default:
        g_heap_invalid_frees++;
        break;
    }
}

void kfree(void *ptr)
{
    const uint64_t flags = irq_save();
    kfree_locked(ptr);
    irq_restore(flags);
}

/* ================================================================== */
/* Statistics                                                          */
/* ================================================================== */
void pmm_stats(mem_stats_t *out)
{
    memset(out, 0, sizeof(*out));
    out->total_bytes = g_total_bytes;
    out->conventional_bytes = g_type_pages[EfiConventionalMemory] * PAGE_SIZE;
    out->managed_pages = g_managed_pages;
    out->free_pages = g_free_pages;
    out->used_pages = g_managed_pages - g_free_pages;
    out->alloc_pages = g_alloc_pages;
    out->alloc_peak_pages = g_alloc_peak;
    out->alloc_failures = g_alloc_failures;
    out->max_phys_bytes = g_max_pfn * PAGE_SIZE;
    out->bitmap_bytes = g_bitmap ? ((g_max_pfn + 63u) / 64u) * 8u : 0;
    out->bitmap_pages = g_bitmap_pages;
    out->fw_table_pages = g_fw_table_pages;
    out->bitmap_dynamic = g_bitmap_dynamic ? 1 : 0;

    out->heap_live_bytes = g_heap_live_bytes;
    out->heap_peak_bytes = g_heap_peak_bytes;
    out->heap_live_allocs = g_heap_live_allocs;
    out->heap_total_allocs = g_heap_total_allocs;
    out->heap_total_frees = g_heap_total_frees;
    out->heap_slab_pages = g_heap_slab_pages;
    out->heap_large_pages = g_heap_large_pages;
    out->heap_invalid_frees = g_heap_invalid_frees;
    out->heap_double_frees = g_heap_double_frees;
    out->heap_failures = g_heap_failures;
}

void pmm_type_pages(uint64_t pages[16])
{
    for (int i = 0; i < 16; i++) {
        pages[i] = g_type_pages[i];
    }
}

const char *pmm_type_name(uint32_t type)
{
    static const char *const names[16] = {
        "Reserved", "LoaderCode", "LoaderData", "BootServicesCode",
        "BootServicesData", "RuntimeServicesCode", "RuntimeServicesData",
        "Conventional", "Unusable", "ACPIReclaim", "ACPINVS", "MMIO",
        "MMIOPort", "PalCode", "Persistent", "Unaccepted"
    };
    return type < 16 ? names[type] : "Unknown";
}
