#include "elf.h"
#include "memory.h"
#include "paging.h"
#include "string.h"

#define ET_EXEC    2
#define EM_X86_64  0x3E
#define PT_LOAD    1
#define PF_X       1
#define PF_W       2
#define PF_R       4
#define MAX_SEGMENTS 16

typedef struct __attribute__((packed)) {
    uint8_t  ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff;
    uint64_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
} elf64_hdr_t;

typedef struct __attribute__((packed)) {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
} elf64_phdr_t;

typedef struct {
    uint64_t start; /* page rounded */
    uint64_t end;
    uint32_t flags;
} elf_range_t;

static uint64_t page_down(uint64_t v)
{
    return v & ~(uint64_t)(PAGE_SIZE - 1u);
}

static uint64_t page_up(uint64_t v)
{
    return (v + PAGE_SIZE - 1u) & ~(uint64_t)(PAGE_SIZE - 1u);
}

static elf_error_t parse(const void *image, size_t size, elf_info_t *info,
                         elf_range_t *ranges, uint32_t *range_count)
{
    if (image == NULL || size < sizeof(elf64_hdr_t)) {
        return ELF_ERR_HEADER;
    }
    elf64_hdr_t h;
    memcpy(&h, image, sizeof(h));

    if (h.ident[0] != 0x7F || h.ident[1] != 'E' || h.ident[2] != 'L' || h.ident[3] != 'F') {
        return ELF_ERR_MAGIC;
    }
    if (h.ident[4] != 2) { /* ELFCLASS64 */
        return ELF_ERR_CLASS;
    }
    if (h.ident[5] != 1) { /* little endian */
        return ELF_ERR_DATA;
    }
    if (h.ident[6] != 1 || h.version != 1) {
        return ELF_ERR_VERSION;
    }
    if (h.type != ET_EXEC) { /* no PIE, no shared objects */
        return ELF_ERR_TYPE;
    }
    if (h.machine != EM_X86_64) {
        return ELF_ERR_MACHINE;
    }
    if (h.ehsize != sizeof(elf64_hdr_t) || h.phentsize != sizeof(elf64_phdr_t)) {
        return ELF_ERR_HEADER;
    }
    if (h.phnum == 0 || h.phnum > MAX_SEGMENTS) {
        return ELF_ERR_PHDR;
    }
    uint64_t ph_end;
    if (__builtin_mul_overflow((uint64_t)h.phnum, sizeof(elf64_phdr_t), &ph_end) ||
        __builtin_add_overflow(h.phoff, ph_end, &ph_end) || ph_end > size) {
        return ELF_ERR_PHDR;
    }

    uint32_t n = 0;
    bool entry_executable = false;
    uint64_t mem_bytes = 0;
    for (uint32_t i = 0; i < h.phnum; i++) {
        elf64_phdr_t ph;
        memcpy(&ph, (const uint8_t *)image + h.phoff + (uint64_t)i * sizeof(ph), sizeof(ph));
        if (ph.type != PT_LOAD || ph.memsz == 0) {
            continue;
        }
        if (ph.memsz < ph.filesz) {
            return ELF_ERR_SEGMENT;
        }
        uint64_t file_end;
        if (__builtin_add_overflow(ph.offset, ph.filesz, &file_end) || file_end > size) {
            return ELF_ERR_SEGMENT;
        }
        uint64_t v_end;
        if (__builtin_add_overflow(ph.vaddr, ph.memsz, &v_end)) {
            return ELF_ERR_RANGE;
        }
        if (ph.vaddr < PAGING_USER_BASE || v_end > PAGING_USER_BASE + PAGING_USER_WINDOW) {
            return ELF_ERR_RANGE;
        }
        if (ph.align > 1) {
            if ((ph.align & (ph.align - 1u)) != 0) {
                return ELF_ERR_ALIGN;
            }
            if ((ph.vaddr % ph.align) != (ph.offset % ph.align)) {
                return ELF_ERR_ALIGN;
            }
        }
        if ((ph.flags & PF_W) && (ph.flags & PF_X)) {
            return ELF_ERR_PERMISSION; /* never W+X */
        }
        if ((ph.flags & (PF_R | PF_W | PF_X)) == 0) {
            return ELF_ERR_PERMISSION;
        }
        if (h.entry >= ph.vaddr && h.entry < v_end && (ph.flags & PF_X)) {
            entry_executable = true;
        }
        ranges[n].start = page_down(ph.vaddr);
        ranges[n].end = page_up(v_end);
        ranges[n].flags = ph.flags;
        n++;
        mem_bytes += ph.memsz;
    }
    if (n == 0) {
        return ELF_ERR_SEGMENT;
    }
    if (!entry_executable) {
        return ELF_ERR_ENTRY;
    }
    /* Page-rounded segments must not overlap: different permissions on the
     * same page would be ambiguous. */
    for (uint32_t i = 0; i < n; i++) {
        for (uint32_t j = 0; j < i; j++) {
            if (ranges[i].start < ranges[j].end && ranges[j].start < ranges[i].end) {
                return ELF_ERR_OVERLAP;
            }
        }
    }

    if (info) {
        info->entry = h.entry;
        info->segments = n;
        info->mem_bytes = mem_bytes;
        info->exec_base = 0;
        info->write_base = 0;
        for (uint32_t i = 0; i < n; i++) {
            if ((ranges[i].flags & PF_X) && info->exec_base == 0) {
                info->exec_base = ranges[i].start;
            }
            if ((ranges[i].flags & PF_W) && info->write_base == 0) {
                info->write_base = ranges[i].start;
            }
        }
        info->load_base = ranges[0].start;
        info->load_end = ranges[0].end;
        for (uint32_t i = 1; i < n; i++) {
            if (ranges[i].start < info->load_base) info->load_base = ranges[i].start;
            if (ranges[i].end > info->load_end) info->load_end = ranges[i].end;
        }
    }
    *range_count = n;
    return ELF_OK;
}

elf_error_t elf_validate(const void *image, size_t size, elf_info_t *info)
{
    elf_range_t ranges[MAX_SEGMENTS];
    uint32_t n = 0;
    return parse(image, size, info, ranges, &n);
}

static uint64_t seg_page_flags(uint32_t ph_flags)
{
    if (ph_flags & PF_W) {
        return PTE_WRITE | PTE_NX;
    }
    if (ph_flags & PF_X) {
        return 0; /* RX */
    }
    return PTE_NX; /* R */
}

elf_error_t elf_load(const void *image, size_t size, process_t *p, elf_info_t *info)
{
    elf_range_t ranges[MAX_SEGMENTS];
    uint32_t n = 0;
    elf_info_t local;
    elf_error_t err = parse(image, size, &local, ranges, &n);
    if (err != ELF_OK) {
        return err;
    }
    if (p == NULL || p->pml4 == 0) {
        return ELF_ERR_MEMORY;
    }

    elf64_hdr_t h;
    memcpy(&h, image, sizeof(h));
    uint64_t mapped_from = ~0ull;
    uint64_t mapped_to = 0;

    for (uint32_t i = 0; i < h.phnum; i++) {
        elf64_phdr_t ph;
        memcpy(&ph, (const uint8_t *)image + h.phoff + (uint64_t)i * sizeof(ph), sizeof(ph));
        if (ph.type != PT_LOAD || ph.memsz == 0) {
            continue;
        }
        const uint64_t first = page_down(ph.vaddr);
        const uint64_t last = page_up(ph.vaddr + ph.memsz);
        const uint64_t flags = seg_page_flags(ph.flags);

        for (uint64_t page = first; page < last; page += PAGE_SIZE) {
            page_flags_t f;
            if (paging_query_in(p->pml4, page, &f)) {
                err = ELF_ERR_OVERLAP; /* target range must be empty */
                goto rollback;
            }
            if (!process_map_page(p, page, flags)) {
                err = ELF_ERR_MEMORY;
                goto rollback;
            }
            if (page < mapped_from) mapped_from = page;
            if (page + PAGE_SIZE > mapped_to) mapped_to = page + PAGE_SIZE;
        }

        /* Copy the file-backed part through the identity map. */
        for (uint64_t off = 0; off < ph.filesz;) {
            const uint64_t va = ph.vaddr + off;
            const uint64_t page = page_down(va);
            const uint64_t page_off = va - page;
            uint64_t chunk = PAGE_SIZE - page_off;
            if (chunk > ph.filesz - off) chunk = ph.filesz - off;
            page_flags_t f;
            if (!paging_query_in(p->pml4, page, &f)) {
                err = ELF_ERR_MEMORY;
                goto rollback;
            }
            memcpy((void *)(uintptr_t)(f.phys + page_off),
                   (const uint8_t *)image + ph.offset + off, (size_t)chunk);
            off += chunk;
        }
        /* Zero the BSS tail explicitly (pages are fresh, but never rely on it). */
        for (uint64_t off = ph.filesz; off < ph.memsz;) {
            const uint64_t va = ph.vaddr + off;
            const uint64_t page = page_down(va);
            const uint64_t page_off = va - page;
            uint64_t chunk = PAGE_SIZE - page_off;
            if (chunk > ph.memsz - off) chunk = ph.memsz - off;
            page_flags_t f;
            if (!paging_query_in(p->pml4, page, &f)) {
                err = ELF_ERR_MEMORY;
                goto rollback;
            }
            memset((void *)(uintptr_t)(f.phys + page_off), 0, (size_t)chunk);
            off += chunk;
        }
    }

    if (info) {
        *info = local;
    }
    return ELF_OK;

rollback:
    for (uint64_t page = mapped_from; page < mapped_to; page += PAGE_SIZE) {
        page_flags_t f;
        if (paging_query_in(p->pml4, page, &f)) {
            pmm_free_pages(f.phys & PTE_ADDR_MASK, 1);
            paging_unmap_in(p->pml4, page, PAGE_SIZE);
        }
    }
    p->mapped_pages = 0;
    return err;
}

const char *elf_error_name(elf_error_t err)
{
    switch (err) {
    case ELF_OK:             return "ok";
    case ELF_ERR_MAGIC:      return "bad ELF magic";
    case ELF_ERR_CLASS:      return "not ELF64";
    case ELF_ERR_DATA:       return "not little-endian";
    case ELF_ERR_VERSION:    return "unsupported ELF version";
    case ELF_ERR_TYPE:       return "not a static executable";
    case ELF_ERR_MACHINE:    return "not x86-64";
    case ELF_ERR_HEADER:     return "malformed ELF header";
    case ELF_ERR_PHDR:       return "invalid program-header table";
    case ELF_ERR_SEGMENT:    return "invalid segment";
    case ELF_ERR_ALIGN:      return "invalid segment alignment";
    case ELF_ERR_OVERLAP:    return "overlapping segments";
    case ELF_ERR_RANGE:      return "segment outside the user window";
    case ELF_ERR_PERMISSION: return "invalid segment permissions";
    case ELF_ERR_ENTRY:      return "entry point not executable";
    case ELF_ERR_MEMORY:     return "out of memory";
    default:                return "unknown";
    }
}
