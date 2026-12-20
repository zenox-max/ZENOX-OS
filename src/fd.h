#pragma once
#include <stdint.h>
#include "vfs.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Per-process file descriptor table.
 * FDs 0-2 are reserved for the standard streams (only 1 = console is backed
 * today); files are allocated from FD_FIRST and every entry owns exactly one
 * reference to a VFS file. Closing drops the reference; process teardown
 * closes everything.
 */
#define FD_MAX   16
#define FD_FIRST 3

typedef struct {
    vfs_file_t *file;
    uint32_t    refs;
    uint8_t     used;
} fd_entry_t;

typedef struct {
    fd_entry_t entries[FD_MAX];
    uint32_t   open_count;
} fd_table_t;

void        fd_table_init(fd_table_t *t);
int         fd_alloc(fd_table_t *t, vfs_file_t *file);
vfs_file_t *fd_get(fd_table_t *t, uint32_t fd);
int         fd_close(fd_table_t *t, uint32_t fd);
void        fd_close_all(fd_table_t *t);
uint32_t    fd_open_count(fd_table_t *t);

#ifdef __cplusplus
}
#endif
