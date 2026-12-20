#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "process.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ELF_OK = 0,
    ELF_ERR_MAGIC,
    ELF_ERR_CLASS,
    ELF_ERR_DATA,
    ELF_ERR_VERSION,
    ELF_ERR_TYPE,
    ELF_ERR_MACHINE,
    ELF_ERR_HEADER,
    ELF_ERR_PHDR,
    ELF_ERR_SEGMENT,
    ELF_ERR_ALIGN,
    ELF_ERR_OVERLAP,
    ELF_ERR_RANGE,
    ELF_ERR_PERMISSION,
    ELF_ERR_ENTRY,
    ELF_ERR_MEMORY
} elf_error_t;

typedef struct {
    uint64_t entry;
    uint64_t load_base;  /* page rounded */
    uint64_t load_end;
    uint64_t exec_base;  /* first executable segment page */
    uint64_t write_base; /* first writable segment page    */
    uint64_t mem_bytes;
    uint32_t segments;
} elf_info_t;

/* Bounded, read-only validation of a static ELF64 executable. */
elf_error_t elf_validate(const void *image, size_t size, elf_info_t *info);

/* Validates, then maps and copies the PT_LOAD segments into process p.
 * The process space must be empty in the loaded range. On failure every page
 * mapped by this call is unmapped and returned to the PMM. */
elf_error_t elf_load(const void *image, size_t size, process_t *p, elf_info_t *info);

const char *elf_error_name(elf_error_t err);

#ifdef __cplusplus
}
#endif
