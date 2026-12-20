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

/* User address window: 1 TiB at 64 TiB, above the 64 TiB PMM sanity cap, in
 * PML4 entries 128-129 of the lower canonical half. Kernel mappings stay
 * identity-mapped below it. */
#define PAGING_USER_BASE   0x0000400000000000ull
#define PAGING_USER_WINDOW (1ull << 40)

typedef struct {
    uint64_t pml4_phys;
    uint64_t mapped_4k;
    uint64_t mapped_2m;
    uint64_t tables;      /* kernel page-table pages */
    uint64_t splits;
    uint64_t unmaps;
    uint64_t map_failures;
} paging_stats_t;

typedef struct {
    uint64_t present;
    uint64_t write;
    uint64_t user;   /* effective U/S: set at every level */
    uint64_t exec;   /* effective: no NX bit at any level */
    uint64_t huge;
    uint64_t phys;
} page_flags_t;

/* Builds the kernel address space, applies W^X to the kernel image, arms the
 * stack guard page and switches CR3. Must run after pmm_init and cpu_init. */
bool     paging_init(const boot_info_t *boot);

/* Operations on the kernel master address space. */
bool     paging_map(uint64_t va, uint64_t pa, uint64_t size, uint64_t flags);
bool     paging_unmap(uint64_t va, uint64_t size);
bool     paging_protect(uint64_t va, uint64_t size, uint64_t flags);
bool     paging_query(uint64_t va, page_flags_t *out);
bool     paging_translate(uint64_t va, uint64_t *pa_out);
uint64_t paging_cr3(void);
uint64_t paging_kernel_root(void);
void     paging_stats(paging_stats_t *out);

/* Operations on an arbitrary address space (a PML4 physical address). */
bool     paging_map_in(uint64_t pml4_phys, uint64_t va, uint64_t pa, uint64_t size, uint64_t flags);
bool     paging_unmap_in(uint64_t pml4_phys, uint64_t va, uint64_t size);
bool     paging_protect_in(uint64_t pml4_phys, uint64_t va, uint64_t size, uint64_t flags);
bool     paging_query_in(uint64_t pml4_phys, uint64_t va, page_flags_t *out);

/* Creates an address space that shares the kernel mappings and has an empty
 * user window. Destroys every mapping and table inside the user window, then
 * the PML4 itself; returns the number of pages returned to the PMM. The
 * address space must not be active. */
bool     paging_create_address_space(uint64_t *pml4_phys_out);
uint64_t paging_destroy_address_space(uint64_t pml4_phys);

#ifdef __cplusplus
}
#endif
