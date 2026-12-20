#include "memory.h"
#include "efi.h"
#include "string.h"
#include <stdbool.h>

/*
 * Physical page allocator.
 * One bit per 4 KiB page; the bitmap covers the first 4 GiB of address space,
 * which is plenty for the machines ZENOX targets right now.  We run with the
 * identity map the firmware left behind, so a physical address can be used
 * directly as a pointer.
 */
#define PMM_MAX_PAGES (1u << 20)          /* 4 GiB / 4 KiB */
#define PMM_WORDS     (PMM_MAX_PAGES / 64u)

static uint64_t g_bitmap[PMM_WORDS];      /* 1 = in use, 0 = free */
static uint64_t g_managed_pages;
static uint64_t g_free_pages;
static uint64_t g_alloc_pages;
static uint64_t g_alloc_peak;
static uint64_t g_alloc_failures;

static uint64_t g_type_pages[16];
static uint64_t g_total_bytes;

/* Simple bump allocator for kernel objects (never freed). */
static uint8_t *g_heap_ptr;
static size_t   g_heap_left;
static uint64_t g_heap_bytes;
static uint64_t g_heap_chunk_pages;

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
    uint64_t first = base >> 12;
    for (uint64_t i = 0; i < pages; i++) {
        uint64_t pfn = first + i;
        if (pfn == 0 || pfn >= PMM_MAX_PAGES) {
            continue;
        }
        if (bit_test(g_bitmap, pfn)) {
            bit_clear(g_bitmap, pfn);
            g_free_pages++;
            g_managed_pages++;
        }
    }
}

void pmm_init(const zx_memmap_t *mm)
{
    memset(g_bitmap, 0xFF, sizeof(g_bitmap));
    memset(g_type_pages, 0, sizeof(g_type_pages));
    g_managed_pages = 0;
    g_free_pages = 0;
    g_alloc_pages = 0;
    g_alloc_peak = 0;
    g_alloc_failures = 0;
    g_total_bytes = 0;
    g_heap_ptr = NULL;
    g_heap_left = 0;
    g_heap_bytes = 0;
    g_heap_chunk_pages = 0;

    if (!mm || !mm->map || mm->desc_size < sizeof(EFI_MEMORY_DESCRIPTOR)) {
        return;
    }

    const uint8_t *p = (const uint8_t *)mm->map;
    for (uint64_t off = 0; off + mm->desc_size <= mm->map_size; off += mm->desc_size) {
        const EFI_MEMORY_DESCRIPTOR *d = (const EFI_MEMORY_DESCRIPTOR *)(p + off);
        uint64_t bytes = d->NumberOfPages * PAGE_SIZE;
        g_total_bytes += bytes;
        if (d->Type < 16) {
            g_type_pages[d->Type] += d->NumberOfPages;
        }

        /*
         * After ExitBootServices() the conventional memory and the boot
         * services code/data are ours to use.  Loader memory still holds this
         * kernel, its stack and static buffers; runtime services, ACPI and
         * MMIO regions are left alone.
         */
        if (d->Type == EfiConventionalMemory ||
            d->Type == EfiBootServicesCode ||
            d->Type == EfiBootServicesData) {
            release_region(d->PhysicalStart, d->NumberOfPages);
        }
    }
}

uint64_t pmm_alloc_pages(size_t count)
{
    if (count == 0) {
        return 0;
    }
    uint64_t run = 0;
    uint64_t start = 0;
    for (uint64_t pfn = 1; pfn < PMM_MAX_PAGES; pfn++) {
        if (!bit_test(g_bitmap, pfn)) {
            if (run == 0) {
                start = pfn;
            }
            if (++run == count) {
                for (uint64_t i = 0; i < count; i++) {
                    bit_set(g_bitmap, start + i);
                }
                g_free_pages -= count;
                g_alloc_pages += count;
                if (g_alloc_pages > g_alloc_peak) {
                    g_alloc_peak = g_alloc_pages;
                }
                uint64_t addr = start << 12;
                memset((void *)(uintptr_t)addr, 0, count * PAGE_SIZE);
                return addr;
            }
        } else {
            run = 0;
        }
    }
    g_alloc_failures++;
    return 0;
}

void pmm_free_pages(uint64_t addr, size_t count)
{
    if ((addr & (PAGE_SIZE - 1u)) != 0 || count == 0) {
        return;
    }
    uint64_t first = addr >> 12;
    for (uint64_t i = 0; i < count; i++) {
        uint64_t pfn = first + i;
        if (pfn == 0 || pfn >= PMM_MAX_PAGES) {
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
}

void *kmalloc(size_t size)
{
    if (size == 0) {
        return NULL;
    }
    size = (size + 15u) & ~(size_t)15u;
    if (size > g_heap_left) {
        size_t pages = (size + PAGE_SIZE - 1u) / PAGE_SIZE;
        uint64_t base = pmm_alloc_pages(pages);
        if (base == 0) {
            return NULL;
        }
        g_heap_ptr = (uint8_t *)(uintptr_t)base;
        g_heap_left = pages * PAGE_SIZE;
        g_heap_chunk_pages += pages;
    }
    void *result = g_heap_ptr;
    g_heap_ptr += size;
    g_heap_left -= size;
    g_heap_bytes += size;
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

void pmm_stats(mem_stats_t *out)
{
    out->total_bytes = g_total_bytes;
    out->conventional_bytes = g_type_pages[EfiConventionalMemory] * PAGE_SIZE;
    out->managed_pages = g_managed_pages;
    out->free_pages = g_free_pages;
    out->used_pages = g_managed_pages - g_free_pages;
    out->alloc_pages = g_alloc_pages;
    out->alloc_peak_pages = g_alloc_peak;
    out->heap_bytes = g_heap_bytes;
    out->heap_chunk_pages = g_heap_chunk_pages;
    out->alloc_failures = g_alloc_failures;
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
