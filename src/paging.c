#include "paging.h"
#include "memory.h"
#include "efi.h"
#include "string.h"
#include "io.h"

#define LEVELS       4
#define ENTRY_COUNT  512u
#define PAGE_2M_SIZE 0x200000ull
#define PAGE_1G_SIZE 0x40000000ull

#define USER_PML4_FIRST ((PAGING_USER_BASE >> 39) & 0x1FFu)
#define USER_PML4_LAST  (((PAGING_USER_BASE + PAGING_USER_WINDOW - 1u) >> 39) & 0x1FFu)

static uint64_t      *g_root;
static uint64_t       g_root_phys;
static paging_stats_t g_stats;

/* ---------------------------------------------------------------- */
/* Helpers                                                          */
/* ---------------------------------------------------------------- */
static inline uint64_t *as_table(uint64_t entry)
{
    return (uint64_t *)(uintptr_t)(entry & PTE_ADDR_MASK);
}

static inline int index_of(uint64_t va, int level)
{
    /* level 0 = PT, 1 = PD, 2 = PDPT, 3 = PML4 */
    return (int)((va >> (12 + 9 * level)) & 0x1FFu);
}

static inline void tlb_flush_page(uint64_t va)
{
    __asm__ volatile("invlpg (%0)" : : "r"(va) : "memory");
}

static uint64_t *new_table(void)
{
    uint64_t phys = pmm_alloc_pages(1);
    if (phys == 0) {
        return NULL;
    }
    g_stats.tables++;
    return (uint64_t *)(uintptr_t)phys;
}

static bool is_ram_type(uint32_t type)
{
    switch (type) {
    case EfiLoaderCode:
    case EfiLoaderData:
    case EfiBootServicesCode:
    case EfiBootServicesData:
    case EfiRuntimeServicesCode:
    case EfiRuntimeServicesData:
    case EfiConventionalMemory:
    case EfiACPIReclaimMemory:
    case EfiACPIMemoryNVS:
        return true;
    default:
        return false;
    }
}

/* Ensure an upper-level entry points to a table (never a huge page).
 * User mappings need U/S set on every level, so propagate it. */
static bool ensure_table(uint64_t *entry, uint64_t flags)
{
    if (*entry & PTE_PRESENT) {
        if ((*entry & PTE_HUGE) != 0) {
            return false;
        }
        if (flags & PTE_USER) {
            *entry |= PTE_USER;
        }
        return true;
    }
    uint64_t *table = new_table();
    if (!table) {
        return false;
    }
    *entry = (uint64_t)(uintptr_t)table | PTE_PRESENT | PTE_WRITE | (flags & PTE_USER);
    return true;
}

/* Split a 2 MiB PD entry into a page table. */
static bool split_2m(uint64_t *root, uint64_t va)
{
    uint64_t *pml4e = &root[index_of(va, 3)];
    if (!(*pml4e & PTE_PRESENT) || (*pml4e & PTE_HUGE)) {
        return false;
    }
    uint64_t *pdpt = as_table(*pml4e);
    uint64_t *pdpte = &pdpt[index_of(va, 2)];
    if (!(*pdpte & PTE_PRESENT) || (*pdpte & PTE_HUGE)) {
        return false;
    }
    uint64_t *pd = as_table(*pdpte);
    uint64_t *pde = &pd[index_of(va, 1)];
    if (!(*pde & PTE_PRESENT) || !(*pde & PTE_HUGE)) {
        return true; /* already split or absent */
    }

    uint64_t *pt = new_table();
    if (!pt) {
        return false;
    }
    const uint64_t base = *pde & PTE_ADDR_MASK & ~(PAGE_2M_SIZE - 1u);
    const uint64_t flags = *pde & (PTE_WRITE | PTE_USER | PTE_PWT | PTE_PCD |
                                  PTE_GLOBAL | PTE_NX | PTE_ACCESSED | PTE_DIRTY);
    for (uint32_t i = 0; i < ENTRY_COUNT; i++) {
        pt[i] = (base + (uint64_t)i * PAGE_SIZE) | flags | PTE_PRESENT;
    }
    *pde = (uint64_t)(uintptr_t)pt | PTE_PRESENT | PTE_WRITE | (*pde & PTE_USER);
    g_stats.splits++;
    return true;
}

/* ---------------------------------------------------------------- */
/* Mapping                                                          */
/* ---------------------------------------------------------------- */
static bool map_2m(uint64_t *root, uint64_t va, uint64_t pa, uint64_t flags)
{
    uint64_t *pml4e = &root[index_of(va, 3)];
    if (!ensure_table(pml4e, flags)) {
        return false;
    }
    uint64_t *pdpt = as_table(*pml4e);
    uint64_t *pdpte = &pdpt[index_of(va, 2)];
    if (!ensure_table(pdpte, flags)) {
        return false;
    }
    uint64_t *pd = as_table(*pdpte);
    uint64_t *pde = &pd[index_of(va, 1)];
    if ((*pde & PTE_PRESENT) && !(*pde & PTE_HUGE)) {
        return false; /* already split: caller falls back to 4 KiB */
    }
    *pde = (pa & PTE_ADDR_MASK) | PTE_HUGE | (flags & ~PTE_ADDR_MASK) | PTE_PRESENT;
    tlb_flush_page(va);
    g_stats.mapped_2m++;
    return true;
}

static bool map_4k(uint64_t *root, uint64_t va, uint64_t pa, uint64_t flags)
{
    uint64_t *pml4e = &root[index_of(va, 3)];
    if (!ensure_table(pml4e, flags)) {
        return false;
    }
    uint64_t *pdpt = as_table(*pml4e);
    uint64_t *pdpte = &pdpt[index_of(va, 2)];
    if (*pdpte & PTE_HUGE) {
        return false;
    }
    if (!ensure_table(pdpte, flags)) {
        return false;
    }
    uint64_t *pd = as_table(*pdpte);
    uint64_t *pde = &pd[index_of(va, 1)];
    if (*pde & PTE_HUGE) {
        if (!split_2m(root, va)) {
            return false;
        }
    }
    if (!ensure_table(pde, flags)) {
        return false;
    }
    uint64_t *pt = as_table(*pde);
    pt[index_of(va, 0)] = (pa & PTE_ADDR_MASK) | (flags & ~PTE_ADDR_MASK) | PTE_PRESENT;
    tlb_flush_page(va);
    g_stats.mapped_4k++;
    return true;
}

static bool map_range(uint64_t *root, uint64_t va, uint64_t pa, uint64_t size, uint64_t flags)
{
    if (root == NULL || size == 0 ||
        (va & (PAGE_SIZE - 1u)) != 0 || (pa & (PAGE_SIZE - 1u)) != 0) {
        g_stats.map_failures++;
        return false;
    }
    size = (size + PAGE_SIZE - 1u) & ~(uint64_t)(PAGE_SIZE - 1u);

    while (size > 0) {
        if (((va | pa) & (PAGE_2M_SIZE - 1u)) == 0 && size >= PAGE_2M_SIZE) {
            if (map_2m(root, va, pa, flags)) {
                va += PAGE_2M_SIZE;
                pa += PAGE_2M_SIZE;
                size -= PAGE_2M_SIZE;
                continue;
            }
        }
        if (!map_4k(root, va, pa, flags)) {
            g_stats.map_failures++;
            return false;
        }
        va += PAGE_SIZE;
        pa += PAGE_SIZE;
        size -= PAGE_SIZE;
    }
    return true;
}

bool paging_map(uint64_t va, uint64_t pa, uint64_t size, uint64_t flags)
{
    return map_range(g_root, va, pa, size, flags);
}

bool paging_map_in(uint64_t pml4_phys, uint64_t va, uint64_t pa, uint64_t size, uint64_t flags)
{
    return map_range((uint64_t *)(uintptr_t)pml4_phys, va, pa, size, flags);
}

/* ---------------------------------------------------------------- */
/* Unmapping and reclamation                                        */
/* ---------------------------------------------------------------- */
static bool table_empty(const uint64_t *t)
{
    for (uint32_t i = 0; i < ENTRY_COUNT; i++) {
        if (t[i] != 0) {
            return false;
        }
    }
    return true;
}

/* Free page-table pages that became empty after an unmap. */
static void reclaim(uint64_t *root, uint64_t va)
{
    uint64_t *pml4e = &root[index_of(va, 3)];
    if (!(*pml4e & PTE_PRESENT) || (*pml4e & PTE_HUGE)) {
        return;
    }
    uint64_t *pdpt = as_table(*pml4e);
    uint64_t *pdpte = &pdpt[index_of(va, 2)];
    if (!(*pdpte & PTE_PRESENT) || (*pdpte & PTE_HUGE)) {
        return;
    }
    uint64_t *pd = as_table(*pdpte);
    uint64_t *pde = &pd[index_of(va, 1)];
    if (*pde & PTE_PRESENT) {
        if (*pde & PTE_HUGE) {
            return;
        }
        uint64_t *pt = as_table(*pde);
        if (!table_empty(pt)) {
            return;
        }
        pmm_free_pages((uint64_t)(uintptr_t)pt, 1);
        g_stats.tables--;
        *pde = 0;
    }
    if (!table_empty(pd)) {
        return;
    }
    pmm_free_pages((uint64_t)(uintptr_t)pd, 1);
    g_stats.tables--;
    *pdpte = 0;

    if (!table_empty(pdpt)) {
        return;
    }
    pmm_free_pages((uint64_t)(uintptr_t)pdpt, 1);
    g_stats.tables--;
    *pml4e = 0;
}

static bool unmap_2m(uint64_t *root, uint64_t va)
{
    uint64_t *pml4e = &root[index_of(va, 3)];
    if (!(*pml4e & PTE_PRESENT)) {
        return false;
    }
    uint64_t *pdpt = as_table(*pml4e);
    uint64_t *pdpte = &pdpt[index_of(va, 2)];
    if (!(*pdpte & PTE_PRESENT) || (*pdpte & PTE_HUGE)) {
        return false;
    }
    uint64_t *pd = as_table(*pdpte);
    uint64_t *pde = &pd[index_of(va, 1)];
    if (!(*pde & PTE_PRESENT) || !(*pde & PTE_HUGE)) {
        return false;
    }
    *pde = 0;
    tlb_flush_page(va);
    g_stats.unmaps++;
    return true;
}

static bool unmap_4k(uint64_t *root, uint64_t va)
{
    uint64_t *pml4e = &root[index_of(va, 3)];
    if (!(*pml4e & PTE_PRESENT)) {
        return false;
    }
    uint64_t *pdpt = as_table(*pml4e);
    uint64_t *pdpte = &pdpt[index_of(va, 2)];
    if (!(*pdpte & PTE_PRESENT) || (*pdpte & PTE_HUGE)) {
        return false;
    }
    uint64_t *pd = as_table(*pdpte);
    uint64_t *pde = &pd[index_of(va, 1)];
    if (!(*pde & PTE_PRESENT)) {
        return false;
    }
    if (*pde & PTE_HUGE) {
        if (!split_2m(root, va)) {
            return false;
        }
    }
    uint64_t *pt = as_table(*pde);
    uint64_t *pte = &pt[index_of(va, 0)];
    if (!(*pte & PTE_PRESENT)) {
        return false;
    }
    *pte = 0;
    tlb_flush_page(va);
    g_stats.unmaps++;
    reclaim(root, va);
    return true;
}

static bool unmap_range(uint64_t *root, uint64_t va, uint64_t size)
{
    if (root == NULL || size == 0 || (va & (PAGE_SIZE - 1u)) != 0) {
        return false;
    }
    size = (size + PAGE_SIZE - 1u) & ~(uint64_t)(PAGE_SIZE - 1u);
    while (size > 0) {
        if ((va & (PAGE_2M_SIZE - 1u)) == 0 && size >= PAGE_2M_SIZE) {
            if (unmap_2m(root, va)) {
                va += PAGE_2M_SIZE;
                size -= PAGE_2M_SIZE;
                continue;
            }
        }
        if (!unmap_4k(root, va)) {
            return false;
        }
        va += PAGE_SIZE;
        size -= PAGE_SIZE;
    }
    return true;
}

bool paging_unmap(uint64_t va, uint64_t size)
{
    return unmap_range(g_root, va, size);
}

bool paging_unmap_in(uint64_t pml4_phys, uint64_t va, uint64_t size)
{
    return unmap_range((uint64_t *)(uintptr_t)pml4_phys, va, size);
}

/* ---------------------------------------------------------------- */
/* Protection                                                       */
/* ---------------------------------------------------------------- */
static bool protect_2m(uint64_t *root, uint64_t va, uint64_t flags)
{
    uint64_t *pml4e = &root[index_of(va, 3)];
    if (!(*pml4e & PTE_PRESENT)) {
        return false;
    }
    uint64_t *pdpt = as_table(*pml4e);
    uint64_t *pdpte = &pdpt[index_of(va, 2)];
    if (!(*pdpte & PTE_PRESENT) || (*pdpte & PTE_HUGE)) {
        return false;
    }
    uint64_t *pd = as_table(*pdpte);
    uint64_t *pde = &pd[index_of(va, 1)];
    if (!(*pde & PTE_PRESENT) || !(*pde & PTE_HUGE)) {
        return false;
    }
    uint64_t addr = *pde & PTE_ADDR_MASK & ~(PAGE_2M_SIZE - 1u);
    *pde = addr | PTE_HUGE | (flags & ~PTE_ADDR_MASK) | PTE_PRESENT;
    tlb_flush_page(va);
    return true;
}

static bool protect_4k(uint64_t *root, uint64_t va, uint64_t flags)
{
    uint64_t *pml4e = &root[index_of(va, 3)];
    if (!(*pml4e & PTE_PRESENT)) {
        return false;
    }
    uint64_t *pdpt = as_table(*pml4e);
    uint64_t *pdpte = &pdpt[index_of(va, 2)];
    if (!(*pdpte & PTE_PRESENT) || (*pdpte & PTE_HUGE)) {
        return false;
    }
    uint64_t *pd = as_table(*pdpte);
    uint64_t *pde = &pd[index_of(va, 1)];
    if (!(*pde & PTE_PRESENT)) {
        return false;
    }
    if (*pde & PTE_HUGE) {
        if (!split_2m(root, va)) {
            return false;
        }
    }
    uint64_t *pt = as_table(*pde);
    uint64_t *pte = &pt[index_of(va, 0)];
    if (!(*pte & PTE_PRESENT)) {
        return false;
    }
    uint64_t addr = *pte & PTE_ADDR_MASK;
    *pte = addr | (flags & ~PTE_ADDR_MASK) | PTE_PRESENT;
    tlb_flush_page(va);
    return true;
}

static bool protect_range(uint64_t *root, uint64_t va, uint64_t size, uint64_t flags)
{
    if (root == NULL || size == 0 || (va & (PAGE_SIZE - 1u)) != 0) {
        return false;
    }
    size = (size + PAGE_SIZE - 1u) & ~(uint64_t)(PAGE_SIZE - 1u);
    while (size > 0) {
        if ((va & (PAGE_2M_SIZE - 1u)) == 0 && size >= PAGE_2M_SIZE) {
            if (protect_2m(root, va, flags)) {
                va += PAGE_2M_SIZE;
                size -= PAGE_2M_SIZE;
                continue;
            }
        }
        if (!protect_4k(root, va, flags)) {
            return false;
        }
        va += PAGE_SIZE;
        size -= PAGE_SIZE;
    }
    return true;
}

bool paging_protect(uint64_t va, uint64_t size, uint64_t flags)
{
    return protect_range(g_root, va, size, flags);
}

bool paging_protect_in(uint64_t pml4_phys, uint64_t va, uint64_t size, uint64_t flags)
{
    return protect_range((uint64_t *)(uintptr_t)pml4_phys, va, size, flags);
}

/* ---------------------------------------------------------------- */
/* Queries                                                          */
/* ---------------------------------------------------------------- */
static bool query_root(uint64_t *root, uint64_t va, page_flags_t *out)
{
    memset(out, 0, sizeof(*out));
    if (root == NULL) {
        return false;
    }

    uint64_t entries[LEVELS];
    uint64_t *table = root;
    int level = 3;
    for (;;) {
        uint64_t entry = table[index_of(va, level)];
        entries[level] = entry;
        if (!(entry & PTE_PRESENT)) {
            return false;
        }
        if (level > 0 && (entry & PTE_HUGE)) {
            uint64_t page_size = level == 1 ? PAGE_2M_SIZE : PAGE_1G_SIZE;
            out->present = 1;
            out->huge = 1;
            out->phys = (entry & PTE_ADDR_MASK & ~(page_size - 1u)) + (va & (page_size - 1u));
            uint64_t acc = entries[3] & entries[2] & entries[1];
            out->write = (acc & PTE_WRITE) != 0;
            out->user = (acc & PTE_USER) != 0;
            out->exec = ((entries[3] | entries[2] | entries[1]) & PTE_NX) == 0;
            return true;
        }
        if (level == 0) {
            out->present = 1;
            out->huge = 0;
            out->phys = (entry & PTE_ADDR_MASK) + (va & 0xFFFu);
            uint64_t acc = entries[3] & entries[2] & entries[1] & entries[0];
            out->write = (acc & PTE_WRITE) != 0;
            out->user = (acc & PTE_USER) != 0;
            out->exec = ((entries[3] | entries[2] | entries[1] | entries[0]) & PTE_NX) == 0;
            return true;
        }
        table = as_table(entry);
        level--;
    }
}

bool paging_query(uint64_t va, page_flags_t *out)
{
    return query_root(g_root, va, out);
}

bool paging_query_in(uint64_t pml4_phys, uint64_t va, page_flags_t *out)
{
    return query_root((uint64_t *)(uintptr_t)pml4_phys, va, out);
}

bool paging_translate(uint64_t va, uint64_t *pa_out)
{
    page_flags_t f;
    if (!paging_query(va, &f) || !f.present) {
        return false;
    }
    *pa_out = f.phys;
    return true;
}

uint64_t paging_cr3(void)
{
    return g_root_phys;
}

uint64_t paging_kernel_root(void)
{
    return g_root_phys;
}

void paging_stats(paging_stats_t *out)
{
    *out = g_stats;
}

/* ---------------------------------------------------------------- */
/* Address spaces                                                   */
/* ---------------------------------------------------------------- */
bool paging_create_address_space(uint64_t *pml4_phys_out)
{
    if (g_root == NULL) {
        return false;
    }
    uint64_t phys = pmm_alloc_pages(1);
    if (phys == 0) {
        return false;
    }
    uint64_t *pml4 = (uint64_t *)(uintptr_t)phys;
    for (uint32_t i = 0; i < ENTRY_COUNT; i++) {
        pml4[i] = (i >= USER_PML4_FIRST && i <= USER_PML4_LAST) ? 0 : g_root[i];
    }
    *pml4_phys_out = phys;
    return true;
}

uint64_t paging_destroy_address_space(uint64_t pml4_phys)
{
    if (pml4_phys == 0 || pml4_phys == g_root_phys) {
        return 0;
    }
    uint64_t freed = 0;
    uint64_t *pml4 = (uint64_t *)(uintptr_t)pml4_phys;

    for (uint32_t i = USER_PML4_FIRST; i <= USER_PML4_LAST; i++) {
        if (!(pml4[i] & PTE_PRESENT)) {
            continue;
        }
        uint64_t *pdpt = as_table(pml4[i]);
        for (uint32_t j = 0; j < ENTRY_COUNT; j++) {
            if (!(pdpt[j] & PTE_PRESENT)) {
                continue;
            }
            if (pdpt[j] & PTE_HUGE) {
                pmm_free_pages(pdpt[j] & PTE_ADDR_MASK, PAGE_1G_SIZE / PAGE_SIZE);
                freed += PAGE_1G_SIZE / PAGE_SIZE;
                continue;
            }
            uint64_t *pd = as_table(pdpt[j]);
            for (uint32_t k = 0; k < ENTRY_COUNT; k++) {
                if (!(pd[k] & PTE_PRESENT)) {
                    continue;
                }
                if (pd[k] & PTE_HUGE) {
                    pmm_free_pages(pd[k] & PTE_ADDR_MASK, PAGE_2M_SIZE / PAGE_SIZE);
                    freed += PAGE_2M_SIZE / PAGE_SIZE;
                    continue;
                }
                uint64_t *pt = as_table(pd[k]);
                for (uint32_t l = 0; l < ENTRY_COUNT; l++) {
                    if (pt[l] & PTE_PRESENT) {
                        pmm_free_pages(pt[l] & PTE_ADDR_MASK, 1);
                        freed++;
                    }
                }
                pmm_free_pages((uint64_t)(uintptr_t)pt, 1);
                freed++;
            }
            pmm_free_pages((uint64_t)(uintptr_t)pd, 1);
            freed++;
        }
        pmm_free_pages((uint64_t)(uintptr_t)pdpt, 1);
        freed++;
    }
    pmm_free_pages(pml4_phys, 1);
    freed++;
    return freed;
}

/* ---------------------------------------------------------------- */
/* Initialization                                                   */
/* ---------------------------------------------------------------- */
typedef struct {
    uint32_t rva;
    uint32_t size;
    uint32_t characteristics;
} pe_section_t;

#define PE_SCN_MEM_EXECUTE 0x20000000u
#define PE_SCN_MEM_WRITE   0x80000000u

static int pe_sections(uint64_t image_base, pe_section_t *out, int max, uint32_t *image_size)
{
    const uint8_t *img = (const uint8_t *)(uintptr_t)image_base;
    uint16_t mz;
    memcpy(&mz, img, sizeof(mz));
    if (mz != 0x5A4D) {
        return 0;
    }
    uint32_t lfanew;
    memcpy(&lfanew, img + 0x3C, sizeof(lfanew));
    const uint8_t *nt = img + lfanew;
    uint32_t sig;
    memcpy(&sig, nt, sizeof(sig));
    if (sig != 0x00004550u) {
        return 0;
    }
    uint16_t count;
    uint16_t optional_size;
    memcpy(&count, nt + 6, sizeof(count));
    memcpy(&optional_size, nt + 20, sizeof(optional_size));
    const uint8_t *opt = nt + 24;
    uint16_t magic;
    memcpy(&magic, opt, sizeof(magic));
    if (magic != 0x20B) {
        return 0;
    }
    if (image_size) {
        memcpy(image_size, opt + 56, sizeof(*image_size));
    }
    const uint8_t *sec = opt + optional_size;
    int n = 0;
    for (int i = 0; i < count && n < max; i++, sec += 40) {
        memcpy(&out[n].size, sec + 8, 4);
        memcpy(&out[n].rva, sec + 12, 4);
        memcpy(&out[n].characteristics, sec + 36, 4);
        n++;
    }
    return n;
}

static uint64_t round_up_page(uint64_t v)
{
    return (v + PAGE_SIZE - 1u) & ~(uint64_t)(PAGE_SIZE - 1u);
}

bool paging_init(const boot_info_t *boot)
{
    memset(&g_stats, 0, sizeof(g_stats));

    /* NX support and write-protect for kernel pages. */
    const uint32_t msr_efer = 0xC0000080u;
    uint64_t efer = rdmsr(msr_efer);
    wrmsr(msr_efer, efer | (1ull << 11)); /* EFER.NXE */
    write_cr0(read_cr0() | (1ull << 16)); /* CR0.WP  */

    g_root_phys = pmm_alloc_pages(1);
    if (g_root_phys == 0) {
        return false;
    }
    g_root = (uint64_t *)(uintptr_t)g_root_phys;
    g_stats.tables = 1;
    g_stats.pml4_phys = g_root_phys;

    /* 1. Identity-map every RAM descriptor (read/write, no execute). */
    const uint8_t *p = (const uint8_t *)boot->memmap.map;
    for (uint64_t off = 0; off + boot->memmap.desc_size <= boot->memmap.map_size;
         off += boot->memmap.desc_size) {
        const EFI_MEMORY_DESCRIPTOR *d = (const EFI_MEMORY_DESCRIPTOR *)(p + off);
        if (!is_ram_type(d->Type) || d->NumberOfPages == 0) {
            continue;
        }
        uint64_t size = d->NumberOfPages * PAGE_SIZE;
        if (!paging_map(d->PhysicalStart, d->PhysicalStart, size, PTE_WRITE | PTE_NX)) {
            return false;
        }
    }

    /* 2. Map the linear framebuffer (MMIO, never executable). */
    if (boot->fb.valid && boot->fb.base != 0) {
        uint64_t size = boot->fb.size;
        if (size == 0) {
            size = (uint64_t)boot->fb.stride * boot->fb.height * 4u;
        }
        if (!paging_map(boot->fb.base, boot->fb.base, round_up_page(size), PTE_WRITE | PTE_NX)) {
            return false;
        }
    }

    /* 3. Enforce W^X on the kernel image, page by page. */
    pe_section_t sections[16];
    uint32_t image_size = 0;
    int nsec = pe_sections(boot->image_base, sections, 16, &image_size);
    if (nsec <= 0 || image_size == 0) {
        return false;
    }

    const uint64_t image_end = boot->image_base + image_size;
    for (uint64_t page = boot->image_base; page < image_end; page += PAGE_SIZE) {
        bool writable = false;
        bool executable = false;
        for (int i = 0; i < nsec; i++) {
            uint64_t start = boot->image_base + sections[i].rva;
            uint64_t end = start + sections[i].size;
            if (page + PAGE_SIZE > start && page < end) {
                if (sections[i].characteristics & PE_SCN_MEM_WRITE) {
                    writable = true;
                }
                if (sections[i].characteristics & PE_SCN_MEM_EXECUTE) {
                    executable = true;
                }
            }
        }
        if (writable && executable) {
            writable = false; /* W^X: executable wins, drop write */
        }
        uint64_t flags = PTE_NX;
        if (writable) {
            flags = PTE_WRITE | PTE_NX; /* W^X: writable is never executable */
        } else if (executable) {
            flags = 0;
        }
        if (!paging_protect(page, PAGE_SIZE, flags)) {
            return false;
        }
    }

    /* 4. Arm the kernel stack guard page. */
    extern uint8_t kernel_stack_guard[];
    if (!paging_unmap((uint64_t)(uintptr_t)kernel_stack_guard, PAGE_SIZE)) {
        return false;
    }

    /* 5. Switch to the new address space (also flushes the TLB). */
    write_cr3(g_root_phys);
    return true;
}
