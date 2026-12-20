# ZenoxOS VFS Architecture

Status: M5 Stage 2. Core in `src/vfs.c/.h`, first filesystem in `src/fat.c`.

## Purpose

The VFS is the kernel object model for files and the contract between
filesystem drivers and the rest of the system. It contains no FAT-specific
logic.

## Objects

| Object | Role |
|---|---|
| `vfs_superblock_t` | One mounted filesystem instance: ops, private data, device, root inode |
| `vfs_inode_t` | A file or directory: inode number, mode, size, links, FS-private node, dentry cache |
| `vfs_dentry_t` | A name in a directory linked to an inode, with parent/children |
| `vfs_file_t` | An open file: dentry, position, flags |
| `vfs_mount_t` | A mount point path, its superblock and root dentry |

Static pools: up to 4 mounts/superblocks, 8 open files, 4 registered
filesystems. Dentries and inodes are allocated from the kernel heap.

## Filesystem interface (`vfs_ops_t`)

```c
typedef struct vfs_ops {
    const char *name;
    int  (*mount)(vfs_superblock_t *sb, block_device_t *dev);
    void (*unmount)(vfs_superblock_t *sb);
    int  (*lookup)(vfs_superblock_t *sb, vfs_inode_t *dir,
                   const char *name, vfs_inode_t **out);
    int  (*readdir)(vfs_superblock_t *sb, vfs_inode_t *dir, uint32_t index,
                    char *name, size_t name_len, uint32_t *mode, uint64_t *ino);
    int  (*read)(vfs_superblock_t *sb, vfs_inode_t *inode, uint64_t pos,
                 void *buf, size_t len, size_t *done);
    void (*put_inode)(vfs_superblock_t *sb, vfs_inode_t *inode);
} vfs_ops_t;
```

`mount` initializes private data and the root inode. `lookup` resolves one
name inside a directory. `readdir` is index-based and stateless. `read` is a
positional read. `put_inode` releases an inode created by `lookup`.

Registration: `vfs_register(ops)` - the name must be unique. Drivers never
call each other; everything goes through the VFS.

## Mounting

- `vfs_mount(dev, path, fs_name)`: requires an absolute path, an unused mount
  slot, a registered filesystem and a successful `mount` callback.
- The root mount is `/`. Other mounts are looked up by the longest matching
  path prefix (`/mnt/...` resolves inside the `/mnt` mount).
- `vfs_unmount(path)`: refuses `/` (root), refuses while any open file refers
  to that superblock, then calls the filesystem's `unmount` and frees the
  mount's root dentry.
- Mounts are matched by path prefix; crossing into a nested mount from a
  parent directory's dentry is not implemented (a documented limitation).

## Path resolution

`vfs_resolve(path, &dentry)`:

- Requires an absolute path (a non-NULL string starting with `/`).
- Selects the longest matching mount.
- Splits on `/`, skips empty components and `.`, handles `..` (never above
  the mount root), and for every other component:
  - checks the dentry cache of the current directory,
  - otherwise calls the filesystem's `lookup` and caches the resulting
    dentry,
  - requires the current object to be a directory.
- Returns `VFS_ENOENT`, `VFS_ENOTDIR`, `VFS_EINVAL` or a filesystem error.

## Operations

- `vfs_stat(path, &stat)`: metadata of a file or directory.
- `vfs_open(path, &file)`: directories are rejected; up to 8 open files.
- `vfs_read`, `vfs_seek`, `vfs_close`.
- `vfs_readdir(path, index, ...)`: directory traversal by index.
- `vfs_truncate(path, size)`: any size; the filesystem decides whether growth is
  supported.
- `vfs_fsck(path, &report)`: integrity report (`files`, `dirs`, clusters,
  orphans, cross-links, invalid entries, bad clusters, FAT mismatches,
  `clean`). Detection only - the VFS never repairs a volume.
- Hardening (M5 stage 5): duplicate `vfs_create` returns `EEXIST`, unmount
  releases the whole cached dentry/inode tree, and a failed root-dentry
  allocation rolls the mount back.
- `vfs_mkdir(path, mode)`: creates a directory through the parent's `mkdir`
  operation. Existing paths return `VFS_EEXIST`, file parents `VFS_ENOTDIR`,
  relative paths `VFS_EINVAL` and missing parents `VFS_ENOENT`.
- `vfs_rename(src, dst)`: renames or moves a file or directory within one
  filesystem. A missing source or destination parent returns `VFS_ENOENT`, an
  existing destination `VFS_EEXIST`, a different mount `VFS_EXDEV`, a directory
  moved into itself or a descendant `VFS_EINVAL`, and roots or mount points
  `VFS_EBUSY`. The dentry object is relocated rather than recreated, so open
  descriptors keep referring to the same file. Moving a directory that (or
  whose subtree) has open files is refused with `VFS_EBUSY`.
- `vfs_unlink(path)` / `vfs_rmdir(path)`: remove a file or an empty directory.
  The root mount returns `VFS_EBUSY`, a file/directory mismatch `VFS_EINVAL`,
  a mount point `VFS_EBUSY`, and a non-empty directory `VFS_ENOTEMPTY`.
  Deletion of an inode referenced by an open file (or by any dentry in the
  target subtree) is refused with `VFS_EBUSY` - there is no deferred
  reclamation yet. On success the dentry subtree is detached and its inodes
  released.

Error codes: `VFS_OK`, `VFS_ENOENT`, `VFS_ENOTDIR`, `VFS_EMFILE`,
`VFS_EINVAL`, `VFS_EIO`, `VFS_ENOMEM`, `VFS_EBUSY`, `VFS_ENOTEMPTY`,
`VFS_ENOSYS`.

## Concurrency and lifetime

- The VFS is not internally locked; in M5 it is used from the shell thread
  only. The block layer (and the virtio driver's mutex) serialize device
  access, and preemption cannot corrupt the VFS because no other thread
  touches it. A VFS lock is required before user processes use it
  concurrently.
- Inodes/dentries are cached for the lifetime of a mount (never reclaimed
  except the mount root on unmount). Documented memory limitation.
- Superblocks are reused from a static pool; `unmount` frees filesystem
  private data.

## Testing

`VFS + FAT12/16/32` self-test: registration errors, three mounts, root and
file metadata, case-insensitive lookup, invalid/missing paths, directory
listing, opening/unmount blocking, unmount of root, malformed image
rejection. Verified in all six boot configurations.

## Write operations (M5 stage 3)

`vfs_ops_t` gained `write`, `create` and `truncate`. `vfs_open_flags()` accepts
read-only / write-only / read-write plus create and truncate; `vfs_create()`
creates through the parent directory. Files are reference counted
(`vfs_file_t.refs`) and file objects are allocated from a pool of 32.

The per-process descriptor layer (`src/fd.h`) maps small integers to VFS file
objects: lowest-free allocation, reuse after close, ownership validation,
`EMFILE` on exhaustion, and close-all during process destruction. The VFS is
still not internally locked; descriptors and file operations are used from one
thread per address space.

### Durability

`vfs_write`, `vfs_create` and truncation delegate durability to the
filesystem: FAT issues device flushes around its metadata updates where the
backend supports them. The VFS itself makes no durability promise beyond "the
operation completed" and does not hide flush errors - a failed flush fails the
operation with `VFS_EIO`.

## Known limitations

- Read-only operations only; no create, unlink, rename, mkdir, write.
- No permissions, ownership, symlinks, hardlinks or timestamps exposed.
- No page cache, no asynchronous I/O.
- Dentries/inodes are not reclaimed until unmount of the root dentry.
- Path-prefix mount matching instead of dentry-level mount crossing.
- No VFS-wide lock yet (single-threaded use).
