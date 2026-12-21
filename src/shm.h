#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Shared memory objects.
 *
 * A bounded pool of page-aligned physical runs mapped into the user window of
 * authorized processes. Handles are 64-bit capabilities: slot in the low 32
 * bits, generation in the high 32 bits, so a reused slot never revives an old
 * handle. A mapping is owned by exactly one process; the object's physical
 * pages are returned to the PMM when the last mapping is released.
 */
#define SHM_MAX_OBJECTS  8
#define SHM_MAX_MAPPINGS 16
#define SHM_MAX_PAGES    2048u /* 8 MiB per object */
#define SHM_MAX_BYTES    ((uint64_t)SHM_MAX_PAGES * 4096u)

/* Reserved user virtual region (64 TiB + 1 GiB), far from the ELF image, the
 * user stack and the process test pages. */
#define SHM_VA_BASE      0x0000400040000000ull
#define SHM_VA_STRIDE    SHM_MAX_BYTES

#define SHM_OK     0
#define SHM_EINVAL (-1)
#define SHM_ENOMEM (-2)
#define SHM_EBADF  (-3)
#define SHM_EMFILE (-4)

typedef struct {
    uint64_t handle;
    uint64_t address;
    uint64_t size;
    uint64_t refs;
} shm_result_t;

void shm_init(void);
/* Creates and maps an object into (pml4, pid). */
int  shm_create(uint64_t size, uint64_t pml4, uint32_t pid, shm_result_t *out);
/* Maps an existing object (idempotent for an already-mapped process). */
int  shm_map(uint64_t handle, uint64_t pml4, uint32_t pid, shm_result_t *out);
int  shm_unmap(uint64_t handle, uint64_t pml4, uint32_t pid);
int  shm_info(uint64_t handle, shm_result_t *out);
/* Releases every mapping of a process (must run before its address space is
 * destroyed, otherwise the shared pages would be freed with it). */
void shm_release_process(uint32_t pid, uint64_t pml4);

#ifdef __cplusplus
}
#endif
