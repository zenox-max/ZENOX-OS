#pragma once
#include <stdint.h>
#include <stddef.h>
#include "bootinfo.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PAGE_SIZE 4096u

typedef struct {
    /* Physical page allocator */
    uint64_t total_bytes;        /* every descriptor in the firmware map      */
    uint64_t conventional_bytes; /* EfiConventionalMemory only                */
    uint64_t managed_pages;      /* usable pages tracked by the bitmap        */
    uint64_t free_pages;
    uint64_t used_pages;         /* managed - free                            */
    uint64_t alloc_pages;        /* currently allocated through pmm_alloc_*   */
    uint64_t alloc_peak_pages;
    uint64_t alloc_failures;
    uint64_t max_phys_bytes;      /* highest managed physical address          */
    uint64_t bitmap_bytes;
    uint64_t bitmap_pages;
    uint64_t fw_table_pages;     /* firmware page tables kept out of the pool */
    uint8_t  bitmap_dynamic;     /* 1 = allocated in RAM, 0 = static fallback  */

    /* Kernel heap */
    uint64_t heap_live_bytes;
    uint64_t heap_peak_bytes;
    uint64_t heap_live_allocs;
    uint64_t heap_total_allocs;
    uint64_t heap_total_frees;
    uint64_t heap_slab_pages;
    uint64_t heap_large_pages;
    uint64_t heap_invalid_frees;
    uint64_t heap_double_frees;
    uint64_t heap_failures;
} mem_stats_t;

void      pmm_init(const zx_memmap_t *mm);
uint64_t  pmm_alloc_pages(size_t count);           /* returns physical base or 0 */
void      pmm_free_pages(uint64_t addr, size_t count);

void     *kmalloc(size_t size);
void     *kzalloc(size_t size);
void     *kmalloc_aligned(size_t size, size_t align);
void      kfree(void *ptr);

void      pmm_stats(mem_stats_t *out);
void      pmm_type_pages(uint64_t pages[16]);
const char *pmm_type_name(uint32_t type);

#ifdef __cplusplus
}
#endif
