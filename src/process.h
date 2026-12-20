#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "paging.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PROCESS_MAX      8
#define PROCESS_NAME_MAX 16

typedef enum {
    PROCESS_UNUSED = 0,
    PROCESS_READY,
    PROCESS_RUNNING
} process_state_t;

typedef struct process {
    uint32_t pid;
    char     name[PROCESS_NAME_MAX];
    process_state_t state;
    uint64_t pml4;          /* private address space (kernel mappings shared) */
    uint64_t mapped_pages;  /* private data pages owned                        */
} process_t;

void      process_init(void);
process_t *process_create(const char *name);
process_t *process_kernel(void);
process_t *process_current(void);
const process_t *process_at(uint32_t index);
uint32_t  process_count(void);

/* Allocates a zeroed page and maps it at va (must be inside the user window)
 * with PTE_USER plus the given flags. */
bool process_map_page(process_t *p, uint64_t va, uint64_t flags);

/* Makes p the address space of the calling thread. */
bool process_enter(process_t *p);

/* Destroys the address space and releases every owned page. The caller must
 * not be running inside it (it switches to the kernel space automatically). */
bool process_exit(process_t *p);

void process_stats(uint64_t *created, uint64_t *exited, uint64_t *switches);

#ifdef __cplusplus
}
#endif
