#pragma once
#include <stdint.h>
#include <stddef.h>
#include "bootinfo.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PAGE_SIZE 4096u

typedef struct {
    uint64_t total_bytes;        /* every descriptor in the firmware map      */
    uint64_t conventional_bytes; /* EfiConventionalMemory only                */
    uint64_t managed_pages;      /* usable pages tracked by the bitmap        */
    uint64_t free_pages;
    uint64_t used_pages;         /* managed - free                            */
    uint64_t alloc_pages;        /* currently allocated through pmm_alloc_*   */
    uint64_t alloc_peak_pages;
    uint64_t heap_bytes;         /* bytes handed out by kmalloc               */
    uint64_t heap_chunk_pages;   /* pages acquired by the heap from the PMM   */
    uint64_t alloc_failures;
} mem_stats_t;

void      pmm_init(const zx_memmap_t *mm);
uint64_t  pmm_alloc_pages(size_t count);           /* returns physical base or 0 */
void      pmm_free_pages(uint64_t addr, size_t count);

void     *kmalloc(size_t size);
void     *kzalloc(size_t size);

void      pmm_stats(mem_stats_t *out);
void      pmm_type_pages(uint64_t pages[16]);
const char *pmm_type_name(uint32_t type);

#ifdef __cplusplus
}
#endif
