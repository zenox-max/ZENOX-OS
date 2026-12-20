#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "bootinfo.h"

#ifdef __cplusplus
extern "C" {
#endif

/* x86-64 4-level page-table entry bits. */
#define PTE_PRESENT   (1ull << 0)
#define PTE_WRITE     (1ull << 1)
#define PTE_USER      (1ull << 2)
#define PTE_PWT       (1ull << 3)
#define PTE_PCD       (1ull << 4)
#define PTE_ACCESSED  (1ull << 5)
#define PTE_DIRTY     (1ull << 6)
#define PTE_HUGE      (1ull << 7)
#define PTE_GLOBAL    (1ull << 8)
#define PTE_NX        (1ull << 63)
#define PTE_ADDR_MASK 0x000FFFFFFFFFF000ull

typedef struct {
    uint64_t pml4_phys;
    uint64_t mapped_4k;
    uint64_t mapped_2m;
    uint64_t tables;      /* page-table pages currently owned */
    uint64_t splits;
    uint64_t unmaps;
    uint64_t map_failures;
} paging_stats_t;

typedef struct {
    uint64_t present;
    uint64_t write;
    uint64_t exec;    /* effective: no NX bit at any level */
    uint64_t huge;
    uint64_t phys;
} page_flags_t;

/* Builds the kernel address space, applies W^X to the kernel image, arms the
 * stack guard page and switches CR3. Must run after pmm_init and cpu_init. */
bool     paging_init(const boot_info_t *boot);

bool     paging_map(uint64_t va, uint64_t pa, uint64_t size, uint64_t flags);
bool     paging_unmap(uint64_t va, uint64_t size);
bool     paging_protect(uint64_t va, uint64_t size, uint64_t flags);
bool     paging_query(uint64_t va, page_flags_t *out);
bool     paging_translate(uint64_t va, uint64_t *pa_out);
uint64_t paging_cr3(void);
void     paging_stats(paging_stats_t *out);

#ifdef __cplusplus
}
#endif
