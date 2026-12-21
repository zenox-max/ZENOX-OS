#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "block.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VFS_MAX_MOUNTS   4
#define VFS_MAX_FILES    32
#define VFS_MAX_FS       4
#define VFS_NAME_MAX     64
#define VFS_PATH_MAX     256

#define VFS_OK          0
#define VFS_ENOENT     (-1)
#define VFS_ENOTDIR    (-2)
#define VFS_EMFILE     (-3)
#define VFS_EINVAL     (-4)
#define VFS_EIO        (-5)
#define VFS_ENOMEM     (-6)
#define VFS_EBUSY      (-7)
#define VFS_ENOTEMPTY  (-8)
#define VFS_ENOSYS     (-9)
#define VFS_ENOSPC     (-10)
#define VFS_EFAULT     (-11)
#define VFS_EEXIST     (-12)
#define VFS_EXDEV      (-13)
#define VFS_ENOEXEC    (-14)
#define VFS_ECHILD     (-15)

#define VFS_MODE_DIR  0x4000u
#define VFS_MODE_FILE 0x8000u

struct vfs_superblock;
struct vfs_dentry;

typedef struct vfs_inode {
    uint64_t ino;
    uint32_t mode;
    uint64_t size;
    uint32_t links;
    void    *fs_data;                 /* filesystem-private node */
    struct vfs_superblock *sb;
    struct vfs_dentry *children;       /* dentry cache */
} vfs_inode_t;

typedef struct vfs_dentry {
    char name[VFS_NAME_MAX];
    vfs_inode_t *inode;
    struct vfs_dentry *parent;
    struct vfs_dentry *next;          /* siblings */
    struct vfs_dentry *child;
    struct vfs_dentry *child_tail;
} vfs_dentry_t;

typedef struct vfs_file {
    vfs_dentry_t *dentry;
    uint64_t pos;
    uint32_t flags;
    uint32_t refs;
    bool     used;
} vfs_file_t;

/* Integrity report. Detection only: the checker never modifies the volume. */
typedef struct {
    uint64_t files;
    uint64_t dirs;
    uint64_t used_clusters;
    uint64_t free_clusters;
    uint64_t orphan_clusters;
    uint64_t cross_linked;
    uint64_t invalid_entries;
    uint64_t bad_clusters;
    uint64_t fat_mismatches;
    bool     clean;
} vfs_fsck_t;

typedef struct vfs_ops {
    const char *name;
    int  (*mount)(struct vfs_superblock *sb, block_device_t *dev);
    void (*unmount)(struct vfs_superblock *sb);
    int  (*lookup)(struct vfs_superblock *sb, vfs_inode_t *dir, const char *name,
                   vfs_inode_t **out);
    int  (*readdir)(struct vfs_superblock *sb, vfs_inode_t *dir, uint32_t index,
                    char *name, size_t name_len, uint32_t *mode, uint64_t *ino);
    int  (*read)(struct vfs_superblock *sb, vfs_inode_t *inode, uint64_t pos,
                 void *buf, size_t len, size_t *done);
    int  (*write)(struct vfs_superblock *sb, vfs_inode_t *inode, uint64_t pos,
                  const void *buf, size_t len, size_t *done);
    int  (*create)(struct vfs_superblock *sb, vfs_inode_t *dir, const char *name,
                   uint32_t mode, vfs_inode_t **out);
    int  (*mkdir)(struct vfs_superblock *sb, vfs_inode_t *dir, const char *name,
                  uint32_t mode, vfs_inode_t **out);
    int  (*truncate)(struct vfs_superblock *sb, vfs_inode_t *inode, uint64_t size);
    int  (*unlink)(struct vfs_superblock *sb, vfs_inode_t *inode);
    int  (*rmdir)(struct vfs_superblock *sb, vfs_inode_t *inode);
    int  (*rename)(struct vfs_superblock *sb, vfs_inode_t *src_dir, vfs_inode_t *src,
                   vfs_inode_t *dst_dir, const char *dst_name);
    int  (*fsck)(struct vfs_superblock *sb, vfs_fsck_t *out);
    void (*put_inode)(struct vfs_superblock *sb, vfs_inode_t *inode);
} vfs_ops_t;

#define VFS_O_RDONLY 0u
#define VFS_O_WRONLY 1u
#define VFS_O_RDWR   2u
#define VFS_O_CREAT  0x40u
#define VFS_O_TRUNC  0x200u

typedef struct vfs_superblock {
    uint32_t fs_id;
    const vfs_ops_t *ops;
    void *fs_data;
    block_device_t *dev;
    vfs_inode_t *root;
    bool used;
} vfs_superblock_t;

typedef struct vfs_mount {
    char path[VFS_PATH_MAX];
    vfs_superblock_t *sb;
    struct vfs_dentry *root;
    bool used;
} vfs_mount_t;

typedef struct {
    uint32_t mode;
    uint64_t size;
    uint64_t ino;
} vfs_stat_t;


void vfs_init(void);
int  vfs_register(const vfs_ops_t *ops);
int  vfs_mount(block_device_t *dev, const char *path, const char *fs_name);
int  vfs_unmount(const char *path);
uint32_t vfs_mount_count(void);
uint32_t vfs_open_files(void);
const vfs_mount_t *vfs_mount_at(uint32_t index);

int  vfs_stat(const char *path, vfs_stat_t *out);
int  vfs_open(const char *path, vfs_file_t **out);
int  vfs_open_flags(const char *path, uint32_t flags, vfs_file_t **out);
int  vfs_create(const char *path, uint32_t mode);
int  vfs_mkdir(const char *path, uint32_t mode);
int  vfs_unlink(const char *path);
int  vfs_rmdir(const char *path);
int  vfs_rename(const char *src_path, const char *dst_path);
int  vfs_truncate(const char *path, uint64_t size);
int  vfs_fsck(const char *path, vfs_fsck_t *out);
int  vfs_read(vfs_file_t *file, void *buf, size_t len, size_t *done);
int  vfs_write(vfs_file_t *file, const void *buf, size_t len, size_t *done);
int  vfs_seek(vfs_file_t *file, uint64_t pos);
void vfs_close(vfs_file_t *file);
void vfs_file_ref(vfs_file_t *file);
int  vfs_readdir(const char *path, uint32_t index, char *name, size_t name_len,
                 uint32_t *mode, uint64_t *ino);
int  vfs_readdir_file(vfs_file_t *file, uint32_t index, char *name, size_t name_len,
                      uint32_t *mode, uint64_t *ino);
const char *vfs_error_name(int err);

#ifdef __cplusplus
}
#endif
