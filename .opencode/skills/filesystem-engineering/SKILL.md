---
name: filesystem-engineering
description: ZenoxOS storage and filesystem engineering. Covers the block layer, partitioning, FAT on the ESP, the VFS, page cache, journaling, permissions, mount policies and native ZenoxFS research. Use when adding storage support, file APIs, persistence or installer media handling.
---

# ZenoxOS Filesystem Engineering

Storage turns ZenoxOS from a demo into a usable system: configuration,
themes, applications and user data must survive reboots and power loss. Every
byte read from removable media is untrusted.

## Current ZenoxOS implementation (M5 Stage 2)

- `src/block.h`: `block_device_t` with sector size/count and read/write
  callbacks. Requests are validated for count (1..128 sectors), LBA overflow
  and range before reaching a driver.
- `src/partition.c`: GPT/MBR parsing with CRC, range and overlap validation,
  producing bounded child block devices. Extended MBR chains are not parsed.
- `src/vfs.c`: inode/dentry/file/superblock/mount objects, filesystem
  registration, mount/unmount safety, path resolution and read-only file
  operations.
- `src/fat.c`: read-only FAT12/16/32 with BPB validation against the derived
  cluster count, bounded and cycle-checked chains, 8.3 and validated long
  names, and multi-cluster file reads.
- Buffers must be kernel memory; user data is copied into kernel buffers by a
  higher layer, never handed to a block driver.
- FAT writes: create (8.3 only), write/extend with cluster allocation,
  truncate-to-zero with chain release, both FAT copies, FSInfo, ENOSPC with
  rollback. No journal and no flush/barrier - crash consistency is limited and
  documented.
- File descriptors (`src/fd.c`): per-process tables, lowest-free allocation,
  VFS reference counting, close-all at process teardown.
- File syscalls: `open/read/write/close/stat/seek/getdents` with validated user
  buffers (`src/uaccess.c`).
- An init ring-3 process exercises the path; same-image reboot persistence is
  verified by `tools/test_persistence.py`.
- Directories (M5 stage 4.2): `mkdir` with `.`/`..`, cluster-backed
  directories grow by one cluster when full, the FAT12/16 fixed root returns
  ENOSPC, and creation is ordered child-contents -> flush -> parent entry.
- Deletion (M5 stage 4.3): `unlink`/`rmdir` mark the entry deleted, flush,
  release the validated chain, then flush. Open files, mount points and roots
  are refused; LFN entries are not deleted yet (creation is 8.3-only).
- Rename (M5 stage 4.4): metadata-only move/rename, same-directory in-place,
  destination-first flush ordering, `..` update for moved directories, bounded
  ancestry validation, no overwrite (`EEXIST`), open files stay valid.
- Truncation (M5 stage 5): any size, shrink reclaims clusters with
  entry-first ordering, growth zero-fills through the write path.
- Long names: created, deleted and renamed with validated LFN sequences and
  checksums; malformed sequences are rejected.
- Integrity checking is detection-only (`vfs_fsck`): never repair a volume
  silently.
- Verified 23/23 boot checks and 44/44 self-tests across six configurations.

## Engineering responsibilities

- Define the block-device interface and the I/O request path.
- Parse partition tables (MBR/GPT) safely and expose volumes.
- Implement a VFS: mounts, paths, inodes, file descriptors, permissions.
- Provide at least one writable filesystem for the ESP and data volumes
  (FAT initially), read support for common foreign media, and a native journaling
  filesystem design for the long term.
- Maintain the page cache, write-back, flush/barrier semantics and fsync.
- Coordinate the installer: partitioning, formatting, boot files, recovery.
- Enforce mount policies and immutable system partitions.

## When this skill activates

- Adding a storage driver or block device.
- Implementing file APIs, mounts or persistence.
- Working with FAT, ext-family, exFAT, NTFS, ISO9660 or a native filesystem.
- Disk corruption, data loss or power-cut bugs.
- Installer or recovery-environment storage work.

## Required technical knowledge

- Block devices, sectors, LBA, queueing, elevator/scheduler tradeoffs, flush.
- MBR/GPT, protective MBR, alignment, partition types.
- FAT12/16/32: boot sector, BPB, FAT chains, directory entries, long names,
  FSInfo, two FAT copies, cluster math, 8.3 vs LFN, sector size.
- exFAT, ext2/ext4, NTFS basics for interoperability.
- ISO9660 + Rock Ridge/Joliet and UDF for installation media.
- VFS abstractions: superblock, inode, dentry, file, mount namespace.
- Caching and durability: page cache, write-back, barriers, journaling,
  copy-on-write, checksums, fsync, atomic rename.
- Permissions, ACLs, ownership, capabilities, case sensitivity, timestamps.
- Encryption at rest and integrity (dm-crypt/LUKS principles).

## Recommended workflow

1. Write a block-layer test device backed by a RAM disk before touching hardware.
2. Implement read-only mounting and path traversal first.
3. Add write support with crash-consistency tests from day one.
4. Fuzz the parser with corrupted images (truncated, absurd lengths, loops).
5. Cross-check FAT images with host tools (mtools) for interoperability.
6. Integrate with the installer only after the recovery path exists.

## Implementation standards

- Never trust on-disk lengths, counts, cluster chains or offsets without bounds
  checks against the actual device size.
- Detect and break loops in cluster/block chains.
- Handle short reads, media removal and I/O errors at every layer.
- Write data before metadata, flush at defined barriers, and document what is
  guaranteed after a crash.
- Keep foreign filesystems mounted read-only unless fully validated.
- Do not hold locks while performing blocking I/O beyond what is documented.
- Use 64-bit offsets; do not assume files fit in 32 bits.
- Expose errors to user space rather than panicking on bad media.

## Testing and verification

- Create, write, read back, rename, truncate and delete files on a fresh image.
- Large file (multi-GiB sparse), many small files, deep directories.
- Fill the volume: ENOSPC handling must not corrupt metadata.
- Power-cut simulation: kill QEMU during writes, remount, run fsck, verify.
- Corrupted-image fuzzing for every parser.
- Cross-verify FAT with host tools; verify ISO contents with a host reader.
- Performance: sequential and random read/write on SSD-like and spinning-like
  QEMU devices.

## Common engineering mistakes

- Trusting the BPB or superblock and reading out of bounds.
- Infinite loop on a self-referencing FAT chain.
- Updating only one FAT copy or forgetting the FSInfo sector.
- Assuming 512-byte sectors.
- Recursive path lookup overflowing the kernel stack.
- Caching data without respecting media removal.
- Writing to the ESP while the firmware may still read it.
- No flush before poweroff, losing acknowledged writes.
- Off-by-one in cluster allocation or directory entry math.
- Mounting untrusted media read-write by default.

## Security and performance considerations

- Removable media is adversarial: use careful parsers, fuzz them, and prefer
  read-only mounts.
- Enforce permissions and prevent path traversal/symlink escapes.
- Protect system files with read-only or verified mounts and signed updates.
- Cache aggressively but evict under pressure; keep metadata small.
- Use read-ahead and write coalescing; measure with realistic workloads.

## Integration with other ZenoxOS components

- `device-driver-development` - block devices.
- `memory-management` - page cache, buffers.
- `process-scheduling` - async I/O and blocking.
- `os-security-engineering` - untrusted media, encryption, permissions.
- `app-compatibility-engineering` - runtime needs (squashfs, bind mounts).
- `low-resource-optimization` - cache sizing and storage footprint.

## Documentation requirements

- On-disk format specification for any ZenoxOS-native filesystem.
- VFS API reference and mount options.
- Supported filesystem matrix with verified status (read/write/limits).
- Crash-consistency guarantees and recovery procedure.
