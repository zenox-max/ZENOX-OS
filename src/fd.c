#include "fd.h"
#include "string.h"

void fd_table_init(fd_table_t *t)
{
    memset(t, 0, sizeof(*t));
}

int fd_alloc(fd_table_t *t, vfs_file_t *file)
{
    if (t == NULL || file == NULL || !file->used) {
        return VFS_EINVAL;
    }
    for (uint32_t i = FD_FIRST; i < FD_MAX; i++) {
        if (!t->entries[i].used) {
            t->entries[i].used = 1;
            t->entries[i].file = file;
            t->entries[i].refs = 1;
            vfs_file_ref(file);
            t->open_count++;
            return (int)i;
        }
    }
    return VFS_EMFILE;
}

vfs_file_t *fd_get(fd_table_t *t, uint32_t fd)
{
    if (t == NULL || fd < FD_FIRST || fd >= FD_MAX || !t->entries[fd].used) {
        return NULL;
    }
    return t->entries[fd].file;
}

int fd_close(fd_table_t *t, uint32_t fd)
{
    if (t == NULL || fd < FD_FIRST || fd >= FD_MAX) {
        return VFS_EINVAL;
    }
    fd_entry_t *e = &t->entries[fd];
    if (!e->used || e->file == NULL) {
        return VFS_EINVAL; /* invalid or already closed */
    }
    vfs_close(e->file);
    e->file = NULL;
    e->refs = 0;
    e->used = 0;
    if (t->open_count > 0) {
        t->open_count--;
    }
    return VFS_OK;
}

void fd_close_all(fd_table_t *t)
{
    if (t == NULL) {
        return;
    }
    for (uint32_t i = FD_FIRST; i < FD_MAX; i++) {
        if (t->entries[i].used) {
            (void)fd_close(t, i);
        }
    }
}

uint32_t fd_open_count(fd_table_t *t)
{
    return t ? t->open_count : 0;
}
