#include "fd.h"
#include "pipe.h"
#include "string.h"

void fd_table_init(fd_table_t *t)
{
    memset(t, 0, sizeof(*t));
    for (uint32_t i = 0; i < FD_FIRST; i++) {
        t->entries[i].kind = FD_KIND_CONSOLE;
        t->entries[i].refs = 1;
    }
}

static void fd_entry_add_ref(fd_entry_t *e)
{
    switch (e->kind) {
    case FD_KIND_FILE:
        vfs_file_ref((vfs_file_t *)e->object);
        break;
    case FD_KIND_PIPE_R:
        pipe_ref_read((pipe_t *)e->object);
        break;
    case FD_KIND_PIPE_W:
        pipe_ref_write((pipe_t *)e->object);
        break;
    default:
        break;
    }
}

/* Releases the object reference of an entry and clears it. */
static void fd_release(fd_entry_t *e)
{
    switch (e->kind) {
    case FD_KIND_FILE:
        vfs_close((vfs_file_t *)e->object);
        break;
    case FD_KIND_PIPE_R:
        pipe_close_read((pipe_t *)e->object);
        break;
    case FD_KIND_PIPE_W:
        pipe_close_write((pipe_t *)e->object);
        break;
    default:
        break;
    }
    memset(e, 0, sizeof(*e));
}

int fd_alloc_kind(fd_table_t *t, uint32_t kind, void *object)
{
    if (t == NULL || kind == FD_KIND_FREE) {
        return VFS_EINVAL;
    }
    for (uint32_t i = FD_FIRST; i < FD_MAX; i++) {
        if (t->entries[i].kind == FD_KIND_FREE) {
            t->entries[i].kind = kind;
            t->entries[i].object = object;
            t->entries[i].refs = 1;
            t->open_count++;
            return (int)i;
        }
    }
    return VFS_EMFILE;
}

int fd_alloc(fd_table_t *t, vfs_file_t *file)
{
    if (file == NULL || !file->used) {
        return VFS_EINVAL;
    }
    int fd = fd_alloc_kind(t, FD_KIND_FILE, file);
    if (fd >= 0) {
        vfs_file_ref(file); /* the descriptor owns its own reference */
    }
    return fd;
}

fd_entry_t *fd_entry(fd_table_t *t, uint32_t fd)
{
    if (t == NULL || fd >= FD_MAX) {
        return NULL;
    }
    return &t->entries[fd];
}

vfs_file_t *fd_get(fd_table_t *t, uint32_t fd)
{
    fd_entry_t *e = fd_entry(t, fd);
    if (e == NULL || e->kind != FD_KIND_FILE) {
        return NULL;
    }
    return (vfs_file_t *)e->object;
}

int fd_close(fd_table_t *t, uint32_t fd)
{
    fd_entry_t *e = fd_entry(t, fd);
    if (e == NULL || e->kind == FD_KIND_FREE) {
        return VFS_EINVAL;
    }
    fd_release(e);
    if (fd >= FD_FIRST && t->open_count > 0) {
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
        if (t->entries[i].kind != FD_KIND_FREE) {
            (void)fd_close(t, i);
        }
    }
    /* Release any pipe/file installed on 0-2, then restore the console. */
    for (uint32_t i = 0; i < FD_FIRST; i++) {
        if (t->entries[i].kind != FD_KIND_FREE && t->entries[i].kind != FD_KIND_CONSOLE) {
            fd_release(&t->entries[i]);
        }
        t->entries[i].kind = FD_KIND_CONSOLE;
        t->entries[i].object = NULL;
        t->entries[i].refs = 1;
    }
}

uint32_t fd_open_count(fd_table_t *t)
{
    return t ? t->open_count : 0;
}

int fd_dup2(fd_table_t *t, uint32_t oldfd, uint32_t newfd)
{
    if (t == NULL || oldfd >= FD_MAX || newfd >= FD_MAX) {
        return VFS_EINVAL;
    }
    fd_entry_t *src = &t->entries[oldfd];
    if (src->kind == FD_KIND_FREE) {
        return VFS_EINVAL;
    }
    if (oldfd == newfd) {
        return (int)newfd;
    }
    fd_entry_t *dst = &t->entries[newfd];
    if (dst->kind != FD_KIND_FREE) {
        fd_release(dst);
        if (newfd >= FD_FIRST && t->open_count > 0) {
            t->open_count--;
        }
    }
    *dst = *src;
    dst->refs = 1;
    fd_entry_add_ref(dst);
    if (newfd >= FD_FIRST) {
        t->open_count++;
    }
    return (int)newfd;
}

int fd_copy_from(fd_table_t *dst_t, uint32_t dfd, fd_table_t *src_t, uint32_t sfd)
{
    if (dst_t == NULL || src_t == NULL || dfd >= FD_MAX || sfd >= FD_MAX) {
        return VFS_EINVAL;
    }
    fd_entry_t *src = &src_t->entries[sfd];
    if (src->kind == FD_KIND_FREE) {
        return VFS_EINVAL;
    }
    fd_entry_t *dst = &dst_t->entries[dfd];
    if (dst->kind != FD_KIND_FREE) {
        fd_release(dst);
        if (dfd >= FD_FIRST && dst_t->open_count > 0) {
            dst_t->open_count--;
        }
    }
    *dst = *src;
    dst->refs = 1;
    fd_entry_add_ref(dst);
    if (dfd >= FD_FIRST) {
        dst_t->open_count++;
    }
    return 0;
}
