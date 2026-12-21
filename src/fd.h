#pragma once
#include <stdint.h>
#include "vfs.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Per-process descriptor table.
 *
 * Entries 0-2 start as console descriptors (stdin/stdout/stderr); 3..FD_MAX-1
 * are allocated on demand. Every entry owns exactly one reference to its
 * object (a VFS file or a pipe endpoint); duplication adds a reference and
 * closing drops it. Process teardown releases everything.
 */
#define FD_MAX   16
#define FD_FIRST 3

#define FD_KIND_FREE    0
#define FD_KIND_CONSOLE 1
#define FD_KIND_FILE    2
#define FD_KIND_PIPE_R  3
#define FD_KIND_PIPE_W  4

typedef struct {
    uint32_t kind;
    uint32_t refs;
    void    *object; /* vfs_file_t * or pipe_t * */
} fd_entry_t;

typedef struct {
    fd_entry_t entries[FD_MAX];
    uint32_t   open_count; /* descriptors >= FD_FIRST in use */
} fd_table_t;

void        fd_table_init(fd_table_t *t);
int         fd_alloc(fd_table_t *t, vfs_file_t *file);
int         fd_alloc_kind(fd_table_t *t, uint32_t kind, void *object);
vfs_file_t *fd_get(fd_table_t *t, uint32_t fd);
fd_entry_t *fd_entry(fd_table_t *t, uint32_t fd);
int         fd_close(fd_table_t *t, uint32_t fd);
void        fd_close_all(fd_table_t *t);
uint32_t    fd_open_count(fd_table_t *t);
int         fd_dup2(fd_table_t *t, uint32_t oldfd, uint32_t newfd);
int         fd_copy_from(fd_table_t *dst, uint32_t dfd, fd_table_t *src, uint32_t sfd);

#ifdef __cplusplus
}
#endif
