#include "vfs.h"
#include "memory.h"
#include "string.h"

/*
 * Virtual Filesystem core. It owns the object model (inode, dentry, file,
 * superblock, mount), path resolution and the mount table. Filesystem drivers
 * implement vfs_ops_t; no FAT-specific logic lives here.
 */

static const vfs_ops_t *g_fs[VFS_MAX_FS];
static uint32_t g_fs_count;
static vfs_superblock_t g_superblocks[VFS_MAX_MOUNTS];
static vfs_mount_t g_mounts[VFS_MAX_MOUNTS];
static vfs_file_t g_files[VFS_MAX_FILES];

static void dentry_free_list(vfs_dentry_t *d);

void vfs_init(void)
{
    g_fs_count = 0;
    memset(g_fs, 0, sizeof(g_fs));
    memset(g_superblocks, 0, sizeof(g_superblocks));
    memset(g_mounts, 0, sizeof(g_mounts));
    memset(g_files, 0, sizeof(g_files));
}

int vfs_register(const vfs_ops_t *ops)
{
    if (ops == NULL || ops->name == NULL || ops->mount == NULL || ops->lookup == NULL ||
        ops->readdir == NULL || ops->read == NULL || g_fs_count >= VFS_MAX_FS) {
        return VFS_EINVAL;
    }
    for (uint32_t i = 0; i < g_fs_count; i++) {
        if (strcmp(g_fs[i]->name, ops->name) == 0) {
            return VFS_EINVAL;
        }
    }
    g_fs[g_fs_count++] = ops;
    return VFS_OK;
}

static const vfs_ops_t *find_fs(const char *name)
{
    for (uint32_t i = 0; i < g_fs_count; i++) {
        if (strcmp(g_fs[i]->name, name) == 0) {
            return g_fs[i];
        }
    }
    return NULL;
}

static vfs_mount_t *find_mount_for(const char *path, size_t *prefix_len)
{
    vfs_mount_t *best = NULL;
    size_t best_len = 0;
    for (uint32_t i = 0; i < VFS_MAX_MOUNTS; i++) {
        vfs_mount_t *m = &g_mounts[i];
        if (!m->used) {
            continue;
        }
        size_t len = strlen(m->path);
        if (len < best_len) {
            continue;
        }
        bool match;
        if (strcmp(m->path, "/") == 0) {
            match = true;
            len = 0;
        } else {
            match = strncmp(path, m->path, len) == 0 &&
                    (path[len] == '\0' || path[len] == '/');
        }
        if (match) {
            best = m;
            best_len = len;
        }
    }
    if (prefix_len) {
        *prefix_len = best_len;
    }
    return best;
}

static vfs_mount_t *find_mount_exact(const char *path)
{
    for (uint32_t i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (g_mounts[i].used && strcmp(g_mounts[i].path, path) == 0) {
            return &g_mounts[i];
        }
    }
    return NULL;
}

int vfs_mount(block_device_t *dev, const char *path, const char *fs_name)
{
    if (dev == NULL || path == NULL || path[0] != '/' || strlen(path) >= VFS_PATH_MAX - 1) {
        return VFS_EINVAL;
    }
    if (find_mount_exact(path)) {
        return VFS_EBUSY;
    }
    const vfs_ops_t *ops = find_fs(fs_name);
    if (ops == NULL) {
        return VFS_ENOSYS;
    }
    vfs_mount_t *m = NULL;
    vfs_superblock_t *sb = NULL;
    for (uint32_t i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (!g_mounts[i].used && !g_superblocks[i].used) {
            m = &g_mounts[i];
            sb = &g_superblocks[i];
            break;
        }
    }
    if (m == NULL) {
        return VFS_EBUSY;
    }

    memset(sb, 0, sizeof(*sb));
    sb->ops = ops;
    sb->dev = dev;
    int rc = ops->mount(sb, dev);
    if (rc != VFS_OK) {
        return rc;
    }
    if (sb->root == NULL) {
        if (ops->unmount) {
            ops->unmount(sb);
        }
        return VFS_EIO;
    }

    sb->used = true;
    m->sb = sb;
    m->used = true;
    strncpy(m->path, path, VFS_PATH_MAX - 1);

    /* Persistent root dentry for the mount. */
    vfs_dentry_t *root = (vfs_dentry_t *)kzalloc(sizeof(vfs_dentry_t));
    if (root == NULL) {
        if (sb->ops->unmount) {
            sb->ops->unmount(sb);
        }
        sb->used = false;
        return VFS_ENOMEM;
    }
    strncpy(root->name, "/", VFS_NAME_MAX - 1);
    root->inode = sb->root;
    m->root = root;
    return VFS_OK;
}

static bool mount_has_open_files(vfs_superblock_t *sb)
{
    for (uint32_t i = 0; i < VFS_MAX_FILES; i++) {
        if (g_files[i].used && g_files[i].dentry && g_files[i].dentry->inode &&
            g_files[i].dentry->inode->sb == sb) {
            return true;
        }
    }
    return false;
}

int vfs_unmount(const char *path)
{
    vfs_mount_t *m = find_mount_exact(path);
    if (m == NULL) {
        return VFS_ENOENT;
    }
    if (strcmp(path, "/") == 0) {
        return VFS_EBUSY; /* root mount cannot be unmounted */
    }
    if (mount_has_open_files(m->sb)) {
        return VFS_EBUSY;
    }
    if (m == NULL) {
        return VFS_EBUSY;
    }
    /* Release every cached dentry and inode of the mount first. */
    dentry_free_list(m->root);
    m->root = NULL;
    m->sb->root = NULL;
    if (m->sb->ops->unmount) {
        m->sb->ops->unmount(m->sb);
    }
    m->sb->used = false;
    m->used = false;
    return VFS_OK;
}

uint32_t vfs_mount_count(void)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (g_mounts[i].used) {
            n++;
        }
    }
    return n;
}

uint32_t vfs_open_files(void)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < VFS_MAX_FILES; i++) {
        if (g_files[i].used) {
            n++;
        }
    }
    return n;
}

const vfs_mount_t *vfs_mount_at(uint32_t index)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (!g_mounts[i].used) {
            continue;
        }
        if (n++ == index) {
            return &g_mounts[i];
        }
    }
    return NULL;
}

/* Find a cached child dentry by name. */
static vfs_dentry_t *dentry_find(vfs_dentry_t *dir, const char *name)
{
    for (vfs_dentry_t *d = dir->child; d; d = d->next) {
        if (strcmp(d->name, name) == 0) {
            return d;
        }
    }
    return NULL;
}

static void dentry_link(vfs_dentry_t *dir, vfs_dentry_t *child)
{
    child->parent = dir;
    child->next = NULL;
    if (dir->child_tail) {
        dir->child_tail->next = child;
    } else {
        dir->child = child;
    }
    dir->child_tail = child;
}

static int resolve_from(vfs_dentry_t *start, const char *path, vfs_dentry_t **out)
{
    vfs_dentry_t *cur = start;
    char component[VFS_NAME_MAX];
    const char *p = path;

    while (*p) {
        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        size_t n = 0;
        while (p[n] && p[n] != '/') {
            if (n >= VFS_NAME_MAX - 1) {
                return VFS_EINVAL;
            }
            component[n] = p[n];
            n++;
        }
        component[n] = '\0';
        p += n;

        if (strcmp(component, ".") == 0) {
            continue;
        }
        if (strcmp(component, "..") == 0) {
            if (cur->parent) {
                cur = cur->parent;
            }
            continue;
        }
        if (cur->inode == NULL || (cur->inode->mode & VFS_MODE_DIR) == 0) {
            return VFS_ENOTDIR;
        }

        vfs_dentry_t *child = dentry_find(cur, component);
        if (child == NULL) {
            vfs_inode_t *inode = NULL;
            int rc = cur->inode->sb->ops->lookup(cur->inode->sb, cur->inode, component, &inode);
            if (rc != VFS_OK) {
                return rc;
            }
            child = (vfs_dentry_t *)kzalloc(sizeof(vfs_dentry_t));
            if (child == NULL) {
                return VFS_ENOMEM;
            }
            strncpy(child->name, component, VFS_NAME_MAX - 1);
            child->inode = inode;
            dentry_link(cur, child);
        }
        cur = child;
    }
    *out = cur;
    return VFS_OK;
}

static int vfs_resolve(const char *path, vfs_dentry_t **out)
{
    if (path == NULL || path[0] != '/') {
        return VFS_EINVAL;
    }
    size_t prefix = 0;
    vfs_mount_t *m = find_mount_for(path, &prefix);
    if (m == NULL) {
        return VFS_ENOENT;
    }
    const char *rest = path + prefix;
    return resolve_from(m->root, rest, out);
}

int vfs_stat(const char *path, vfs_stat_t *out)
{
    if (out == NULL) {
        return VFS_EINVAL;
    }
    vfs_dentry_t *d = NULL;
    int rc = vfs_resolve(path, &d);
    if (rc != VFS_OK) {
        return rc;
    }
    out->mode = d->inode->mode;
    out->size = d->inode->size;
    out->ino = d->inode->ino;
    return VFS_OK;
}

int vfs_open_flags(const char *path, uint32_t flags, vfs_file_t **out)
{
    if (out == NULL || path == NULL) {
        return VFS_EINVAL;
    }
    const uint32_t access = flags & 3u;
    if (access == 3u || (flags & ~(3u | VFS_O_CREAT | VFS_O_TRUNC)) != 0) {
        return VFS_EINVAL;
    }

    vfs_dentry_t *d = NULL;
    int rc = vfs_resolve(path, &d);
    if (rc == VFS_ENOENT && (flags & VFS_O_CREAT)) {
        rc = vfs_create(path, VFS_MODE_FILE);
        if (rc != VFS_OK) {
            return rc;
        }
        rc = vfs_resolve(path, &d);
    }
    if (rc != VFS_OK) {
        return rc;
    }

    const bool is_dir = (d->inode->mode & VFS_MODE_DIR) != 0;
    if (is_dir && (access != VFS_O_RDONLY || (flags & (VFS_O_CREAT | VFS_O_TRUNC)))) {
        return VFS_EINVAL;
    }
    if (!is_dir && (flags & VFS_O_TRUNC)) {
        if (d->inode->sb->ops->truncate == NULL) {
            return VFS_ENOSYS;
        }
        rc = d->inode->sb->ops->truncate(d->inode->sb, d->inode, 0);
        if (rc != VFS_OK) {
            return rc;
        }
    }

    for (uint32_t i = 0; i < VFS_MAX_FILES; i++) {
        if (!g_files[i].used) {
            g_files[i].used = true;
            g_files[i].dentry = d;
            g_files[i].pos = 0;
            g_files[i].flags = flags;
            g_files[i].refs = 1;
            *out = &g_files[i];
            return VFS_OK;
        }
    }
    return VFS_EMFILE;
}

int vfs_open(const char *path, vfs_file_t **out)
{
    return vfs_open_flags(path, VFS_O_RDONLY, out);
}

static const char *last_slash(const char *s)
{
    const char *last = NULL;
    for (; *s; s++) {
        if (*s == '/') {
            last = s;
        }
    }
    return last;
}

int vfs_create(const char *path, uint32_t mode)
{
    if (path == NULL || path[0] != '/') {
        return VFS_EINVAL;
    }
    vfs_dentry_t *existing = NULL;
    int erc = vfs_resolve(path, &existing);
    if (erc == VFS_OK) {
        return VFS_EEXIST;
    }
    if (erc != VFS_ENOENT) {
        return erc;
    }
    const char *slash = last_slash(path);
    if (slash == NULL || slash[1] == '\0' || strlen(slash + 1) >= VFS_NAME_MAX) {
        return VFS_EINVAL;
    }
    char parent[VFS_PATH_MAX];
    const size_t plen = (size_t)(slash - path);
    if (plen == 0) {
        strcpy(parent, "/");
    } else {
        if (plen >= VFS_PATH_MAX) {
            return VFS_EINVAL;
        }
        memcpy(parent, path, plen);
        parent[plen] = '\0';
    }

    vfs_dentry_t *dir = NULL;
    int rc = vfs_resolve(parent, &dir);
    if (rc != VFS_OK) {
        return rc;
    }
    if ((dir->inode->mode & VFS_MODE_DIR) == 0) {
        return VFS_ENOTDIR;
    }
    if (dir->inode->sb->ops->create == NULL) {
        return VFS_ENOSYS;
    }
    vfs_inode_t *inode = NULL;
    rc = dir->inode->sb->ops->create(dir->inode->sb, dir->inode, slash + 1, mode, &inode);
    if (rc != VFS_OK) {
        return rc;
    }
    vfs_dentry_t *d = (vfs_dentry_t *)kzalloc(sizeof(vfs_dentry_t));
    if (d == NULL) {
        return VFS_ENOMEM;
    }
    strncpy(d->name, slash + 1, VFS_NAME_MAX - 1);
    d->inode = inode;
    dentry_link(dir, d);
    return VFS_OK;
}

int vfs_mkdir(const char *path, uint32_t mode)
{
    if (path == NULL || path[0] != '/') {
        return VFS_EINVAL;
    }
    vfs_dentry_t *existing = NULL;
    int rc = vfs_resolve(path, &existing);
    if (rc == VFS_OK) {
        return VFS_EEXIST;
    }
    if (rc != VFS_ENOENT) {
        return rc;
    }
    const char *slash = last_slash(path);
    if (slash == NULL || slash[1] == '\0' || strlen(slash + 1) >= VFS_NAME_MAX) {
        return VFS_EINVAL;
    }
    char parent[VFS_PATH_MAX];
    const size_t plen = (size_t)(slash - path);
    if (plen == 0) {
        strcpy(parent, "/");
    } else {
        if (plen >= VFS_PATH_MAX) {
            return VFS_EINVAL;
        }
        memcpy(parent, path, plen);
        parent[plen] = '\0';
    }
    vfs_dentry_t *dir = NULL;
    rc = vfs_resolve(parent, &dir);
    if (rc != VFS_OK) {
        return rc;
    }
    if ((dir->inode->mode & VFS_MODE_DIR) == 0) {
        return VFS_ENOTDIR;
    }
    if (dir->inode->sb->ops->mkdir == NULL) {
        return VFS_ENOSYS;
    }
    vfs_inode_t *inode = NULL;
    rc = dir->inode->sb->ops->mkdir(dir->inode->sb, dir->inode, slash + 1, mode, &inode);
    if (rc != VFS_OK) {
        return rc;
    }
    vfs_dentry_t *d = (vfs_dentry_t *)kzalloc(sizeof(vfs_dentry_t));
    if (d == NULL) {
        return VFS_ENOMEM;
    }
    strncpy(d->name, slash + 1, VFS_NAME_MAX - 1);
    d->inode = inode;
    dentry_link(dir, d);
    return VFS_OK;
}

static bool dentry_has_open(vfs_dentry_t *d)
{
    for (uint32_t i = 0; i < VFS_MAX_FILES; i++) {
        if (g_files[i].used && g_files[i].dentry == d) {
            return true;
        }
    }
    for (vfs_dentry_t *c = d->child; c; c = c->next) {
        if (dentry_has_open(c)) {
            return true;
        }
    }
    return false;
}

/* Remove d from its parent's child list (d itself is not freed here). */
static void dentry_detach(vfs_dentry_t *d)
{
    vfs_dentry_t *prev = NULL;
    for (vfs_dentry_t *c = d->parent->child; c; prev = c, c = c->next) {
        if (c == d) {
            if (prev) {
                prev->next = d->next;
            } else {
                d->parent->child = d->next;
            }
            if (d->parent->child_tail == d) {
                d->parent->child_tail = prev;
            }
            break;
        }
    }
    d->next = NULL;
    d->parent = NULL;
}

/* Frees a detached dentry list and every cached child, releasing the inodes. */
static void dentry_free_list(vfs_dentry_t *d)
{
    while (d) {
        vfs_dentry_t *next = d->next;
        if (d->child) {
            dentry_free_list(d->child);
        }
        if (d->inode && d->inode->sb && d->inode->sb->ops->put_inode) {
            d->inode->sb->ops->put_inode(d->inode->sb, d->inode);
        }
        d->inode = NULL;
        kfree(d);
        d = next;
    }
}

int vfs_unlink(const char *path)
{
    if (path == NULL || path[0] != '/') {
        return VFS_EINVAL;
    }
    vfs_dentry_t *d = NULL;
    int rc = vfs_resolve(path, &d);
    if (rc != VFS_OK) {
        return rc;
    }
    if (d->parent == NULL) {
        return VFS_EBUSY; /* mount root */
    }
    if (d->inode->mode & VFS_MODE_DIR) {
        return VFS_EINVAL; /* use rmdir */
    }
    if (dentry_has_open(d)) {
        return VFS_EBUSY; /* open files keep their clusters */
    }
    if (d->inode->sb->ops->unlink == NULL) {
        return VFS_ENOSYS;
    }
    rc = d->inode->sb->ops->unlink(d->inode->sb, d->inode);
    if (rc != VFS_OK) {
        return rc;
    }
    dentry_detach(d);
    dentry_free_list(d);
    return VFS_OK;
}

int vfs_rmdir(const char *path)
{
    if (path == NULL || path[0] != '/') {
        return VFS_EINVAL;
    }
    vfs_dentry_t *d = NULL;
    int rc = vfs_resolve(path, &d);
    if (rc != VFS_OK) {
        return rc;
    }
    if (d->parent == NULL) {
        return VFS_EBUSY; /* root can never be removed */
    }
    if ((d->inode->mode & VFS_MODE_DIR) == 0) {
        return VFS_EINVAL; /* not a directory */
    }
    if (find_mount_exact(path)) {
        return VFS_EBUSY; /* mount point */
    }
    if (dentry_has_open(d)) {
        return VFS_EBUSY;
    }
    if (d->inode->sb->ops->rmdir == NULL) {
        return VFS_ENOSYS;
    }
    rc = d->inode->sb->ops->rmdir(d->inode->sb, d->inode);
    if (rc != VFS_OK) {
        return rc; /* ENOTEMPTY arrives from the filesystem */
    }
    dentry_detach(d);
    dentry_free_list(d);
    return VFS_OK;
}

/* Moves an existing dentry to a new parent and name. The dentry object is
 * preserved on purpose: open descriptors keep pointing at the same file. */
static void dentry_relink(vfs_dentry_t *d, vfs_dentry_t *new_parent, const char *new_name)
{
    dentry_detach(d);
    strncpy(d->name, new_name, VFS_NAME_MAX - 1);
    d->name[VFS_NAME_MAX - 1] = '\0';
    dentry_link(new_parent, d);
}

int vfs_rename(const char *src_path, const char *dst_path)
{
    if (src_path == NULL || dst_path == NULL || src_path[0] != '/' || dst_path[0] != '/') {
        return VFS_EINVAL;
    }
    vfs_dentry_t *sd = NULL;
    int rc = vfs_resolve(src_path, &sd);
    if (rc != VFS_OK) {
        return rc;
    }
    if (sd->parent == NULL) {
        return VFS_EBUSY; /* mount root */
    }
    if (find_mount_exact(src_path) || find_mount_exact(dst_path)) {
        return VFS_EBUSY; /* mount points cannot be renamed */
    }

    const char *slash = last_slash(dst_path);
    if (slash == NULL || slash[1] == '\0' || strlen(slash + 1) >= VFS_NAME_MAX) {
        return VFS_EINVAL;
    }
    char parent[VFS_PATH_MAX];
    const size_t plen = (size_t)(slash - dst_path);
    if (plen == 0) {
        strcpy(parent, "/");
    } else {
        if (plen >= VFS_PATH_MAX) {
            return VFS_EINVAL;
        }
        memcpy(parent, dst_path, plen);
        parent[plen] = '\0';
    }

    vfs_dentry_t *dd = NULL;
    rc = vfs_resolve(parent, &dd);
    if (rc != VFS_OK) {
        return rc;
    }
    if ((dd->inode->mode & VFS_MODE_DIR) == 0) {
        return VFS_ENOTDIR;
    }
    if (dd->inode->sb != sd->inode->sb) {
        return VFS_EXDEV; /* cross-filesystem rename is not supported */
    }

    vfs_dentry_t *existing = NULL;
    rc = vfs_resolve(dst_path, &existing);
    if (rc == VFS_OK) {
        return VFS_EEXIST; /* never overwrite or merge */
    }
    if (rc != VFS_ENOENT) {
        return rc;
    }

    if (sd->inode->mode & VFS_MODE_DIR) {
        for (vfs_dentry_t *p = dd; p; p = p->parent) {
            if (p == sd) {
                return VFS_EINVAL; /* into itself or a descendant */
            }
        }
        if (dentry_has_open(sd)) {
            return VFS_EBUSY; /* open directory (or child) cannot move */
        }
    }

    if (sd->inode->sb->ops->rename == NULL) {
        return VFS_ENOSYS;
    }
    rc = sd->inode->sb->ops->rename(sd->inode->sb, sd->parent->inode, sd->inode,
                                   dd->inode, slash + 1);
    if (rc != VFS_OK) {
        return rc;
    }
    dentry_relink(sd, dd, slash + 1);
    return VFS_OK;
}

int vfs_truncate(const char *path, uint64_t size)
{
    vfs_dentry_t *d = NULL;
    int rc = vfs_resolve(path, &d);
    if (rc != VFS_OK) {
        return rc;
    }
    if (d->inode->mode & VFS_MODE_DIR) {
        return VFS_EINVAL;
    }
    if (d->inode->sb->ops->truncate == NULL) {
        return VFS_ENOSYS;
    }
    return d->inode->sb->ops->truncate(d->inode->sb, d->inode, size);
}

int vfs_fsck(const char *path, vfs_fsck_t *out)
{
    if (out == NULL) {
        return VFS_EINVAL;
    }
    vfs_dentry_t *d = NULL;
    int rc = vfs_resolve(path, &d);
    if (rc != VFS_OK) {
        return rc;
    }
    if (d->inode->sb->ops->fsck == NULL) {
        return VFS_ENOSYS;
    }
    return d->inode->sb->ops->fsck(d->inode->sb, out);
}

int vfs_read(vfs_file_t *file, void *buf, size_t len, size_t *done)
{
    if (file == NULL || !file->used || buf == NULL || done == NULL) {
        return VFS_EINVAL;
    }
    vfs_inode_t *inode = file->dentry->inode;
    if ((file->flags & 3u) == VFS_O_WRONLY) {
        return VFS_EINVAL;
    }
    int rc = inode->sb->ops->read(inode->sb, inode, file->pos, buf, len, done);
    if (rc == VFS_OK) {
        file->pos += *done;
    }
    return rc;
}

int vfs_write(vfs_file_t *file, const void *buf, size_t len, size_t *done)
{
    if (file == NULL || !file->used || buf == NULL || done == NULL) {
        return VFS_EINVAL;
    }
    vfs_inode_t *inode = file->dentry->inode;
    if ((inode->mode & VFS_MODE_DIR) != 0 || (file->flags & 3u) == VFS_O_RDONLY ||
        inode->sb->ops->write == NULL) {
        return VFS_EINVAL;
    }
    int rc = inode->sb->ops->write(inode->sb, inode, file->pos, buf, len, done);
    if (rc == VFS_OK) {
        file->pos += *done;
    }
    return rc;
}

int vfs_seek(vfs_file_t *file, uint64_t pos)
{
    if (file == NULL || !file->used) {
        return VFS_EINVAL;
    }
    if (pos > file->dentry->inode->size) {
        return VFS_EINVAL;
    }
    file->pos = pos;
    return VFS_OK;
}

void vfs_close(vfs_file_t *file)
{
    if (file == NULL) {
        return;
    }
    if (file->refs > 0) {
        file->refs--;
    }
    if (file->refs == 0) {
        file->used = false;
        file->dentry = NULL;
    }
}

void vfs_file_ref(vfs_file_t *file)
{
    if (file != NULL) {
        file->refs++;
    }
}

int vfs_readdir_file(vfs_file_t *file, uint32_t index, char *name, size_t name_len,
                     uint32_t *mode, uint64_t *ino)
{
    if (file == NULL || !file->used || file->dentry == NULL) {
        return VFS_EINVAL;
    }
    vfs_inode_t *inode = file->dentry->inode;
    if ((inode->mode & VFS_MODE_DIR) == 0) {
        return VFS_ENOTDIR;
    }
    return inode->sb->ops->readdir(inode->sb, inode, index, name, name_len, mode, ino);
}

int vfs_readdir(const char *path, uint32_t index, char *name, size_t name_len,
                uint32_t *mode, uint64_t *ino)
{
    vfs_dentry_t *d = NULL;
    int rc = vfs_resolve(path, &d);
    if (rc != VFS_OK) {
        return rc;
    }
    if ((d->inode->mode & VFS_MODE_DIR) == 0) {
        return VFS_ENOTDIR;
    }
    return d->inode->sb->ops->readdir(d->inode->sb, d->inode, index, name, name_len, mode, ino);
}

const char *vfs_error_name(int err)
{
    switch (err) {
    case VFS_OK:        return "ok";
    case VFS_ENOENT:    return "not found";
    case VFS_ENOTDIR:   return "not a directory";
    case VFS_EMFILE:    return "too many open files";
    case VFS_EINVAL:    return "invalid";
    case VFS_EIO:       return "I/O error";
    case VFS_ENOMEM:    return "out of memory";
    case VFS_EBUSY:     return "busy";
    case VFS_ENOTEMPTY: return "not empty";
    case VFS_ENOSYS:    return "not supported";
    case VFS_EEXIST:    return "already exists";
    case VFS_EFAULT:    return "bad address";
    case VFS_ENOSPC:    return "no space";
    case VFS_EXDEV:     return "cross-device";
    case VFS_ENOEXEC:   return "not an executable";
    case VFS_ECHILD:    return "no such child";
    default:            return "unknown";
    }
}
