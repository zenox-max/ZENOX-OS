# ZenoxOS FAT Filesystem (Read-Only)

Status: M5 Stage 2. Implemented in `src/fat.c`, registered with the VFS as
`"fat"`. Writes are not supported in this stage.

## Supported variants

FAT12, FAT16 and FAT32 are detected from the BPB geometry, not from a label.
exFAT is not supported. Only 512-byte-to-4096-byte sectors matching the block
device's sector size are accepted.

## Boot sector / BPB validation

Before any cluster is touched:

- `bytes_per_sector` is a power of two, 512..4096, and equals the block
  device's sector size;
- `sectors_per_cluster` is a power of two, 1..128, and the cluster is at most
  64 KiB;
- `reserved_sectors >= 1`, `num_fats` 1..4;
- total sectors (16- or 32-bit field) is non-zero and fits in the partition;
- FAT size (16- or 32-bit field) is non-zero;
- `data_offset = reserved + fats*fat_size + root_dir_sectors` is inside the
  volume;
- the derived cluster count is 1..0x0FFFFFF5;
- FAT32 claim (`fat16 == 0 && root_entries == 0`) requires a non-zero 32-bit FAT
  size, `root_cluster` inside the volume, and **at least 65,525 clusters**;
  otherwise the volume must have fewer than 65,525 clusters and is FAT12
  (< 4085) or FAT16;
- the FAT itself is large enough for `cluster_count + 2` entries.

A volume whose BPB claims a type inconsistent with its geometry is rejected.

## Layout math

```
root_dir_sectors = ceil(root_entries * 32 / bytes_per_sector)
data_offset      = reserved + num_fats * fat_size + root_dir_sectors
cluster_count    = (total_sectors - data_offset) / sectors_per_cluster
cluster N sector = data_offset + (N - 2) * sectors_per_cluster
```

All arithmetic is 64-bit; the cluster number is range-checked (2..count+1)
before any sector is computed.

## FAT chain handling

- FAT12 entries are 12-bit (possibly spanning a sector boundary), FAT16 16-bit,
  FAT32 28-bit (`& 0x0FFFFFFF`).
- End-of-chain markers: `>= 0xFF8` / `>= 0xFFF8` / `>= 0x0FFFFFF8`.
- Values 0 (free), 1 (reserved), out-of-range, or bad-cluster markers are
  invalid and abort the operation.
- File chains are checked before reading with Floyd cycle detection and a
  length bound (expected clusters + 64). Directory chains are bounded to 512
  clusters and 8192 entries and validate every link, so cycles terminate in an
  error.

## Directories and names

- The fixed root directory area is used for FAT12/16; FAT32 uses the root
  cluster chain. Subdirectories always use cluster chains.
- Entry parsing stops at the `0x00` terminator, skips deleted (`0xE5`) and
  volume-label entries, and caps the total entries.
- Short 8.3 names are reconstructed with the NT lowercase flags; `.` and `..`
  are skipped; `0x05` is translated back to `0xE5`.
- Long file names: each LFN entry is validated for sequence number, reverse
  order, last-entry flag and the short-name checksum. A malformed sequence or
  a name longer than the VFS limit rejects the directory with an error rather
  than returning a wrong name.
- Lookup is case-insensitive (FAT semantics).
- `readdir` is index-based over visible entries.

## File reads

- Rejects directories and validates the chain first.
- Seeks to the file position by walking `pos / cluster_size` clusters.
- Copies sector by sector, bounded by the file size from the directory entry,
  so a corrupt size or chain cannot read past the recorded length.
- Empty files return zero bytes immediately.

## Mount behavior

`fat_mount` is called by the VFS with a block device (typically a partition
view). It reads sector 0, validates the BPB, allocates `fat_fs_t`, and creates
the root inode (cluster 0 for FAT12/16, `root_cluster` for FAT32). Any
validation failure returns `VFS_EIO` and frees the private data. `unmount`
frees it.

## Error behavior

All malformed metadata paths return `VFS_EIO` after validation has determined
the structure is inconsistent; they never return partial or guessed data.
A failed lookup returns `VFS_ENOENT`.

## Testing

`VFS + FAT12/16/32` self-test mounts one volume of each type and verifies:
8.3 names, long names, nested directories, empty files, multi-cluster files
with a deterministic pattern, directory listings, missing files, and
rejection or read failure for a cyclic chain, an out-of-range cluster and a
malformed BPB. Verified in all six boot configurations.

## Write support (M5 stage 3)

Implemented for FAT12/16/32:

- **create** - only 8.3 names; finds a free directory slot, writes a zero-size
  entry (the free-slot search does not extend directories yet).
- **write / extend** - allocates clusters on demand, links them to the chain,
  copies data sector by sector and updates the directory entry size only after
  the data is on disk. Writes must start at or before EOF (no sparse writes).
- **truncate** - only to zero: frees the chain, clears the first cluster and the
  size in the directory entry.
- **cluster allocation/release** - both FAT copies are updated, the allocation
  hint advances, and the FAT32 FSInfo free count / next-free hint are updated
  when the FSInfo sector validates.
- **ENOSPC** - returned when no free cluster remains; clusters allocated by the
  failing write are released again and the old chain is restored.
- **error reporting** - a failed directory-entry update is reported as an I/O
  error, never as success.

Not supported: long-name creation, directory creation/extension, unlink,
rename, arbitrary truncate, sparse files, file timestamps.

### Write ordering and flush (M5 stage 4.1)

When the block device supports flush, every mutating operation is ordered:

| Operation | Order |
|---|---|
| create | directory entry written -> flush |
| write / extend | FAT chain and data written -> **flush** -> directory entry (cluster/size) -> flush |
| truncate | directory entry cleared -> **flush** -> chain released -> flush |

The directory entry is therefore never durable before the data or FAT entries
it references, and released clusters are never freed while an entry can still
point at them.

If the backend cannot flush (`BLOCK_ENOTSUP`), the operation still succeeds but
the guarantee is weaker: the writes are submitted in this order, yet the host
or device may persist them out of order. `block` reports per-device flush
support, and the `init` persistence test relies on a clean shutdown.

### Directories (M5 stage 4.2)

- `mkdir` allocates and zeroes one cluster, writes `.` (self) and `..`
  (parent; cluster 0 when the parent is the FAT12/16 fixed root), then writes
  the parent entry. Order: child contents -> flush -> parent entry -> flush.
- Cluster-backed directories grow on demand: when no free slot exists, one
  cluster is zeroed, flushed, linked into the chain, and flushed again.
- The FAT12/16 fixed root directory cannot grow; a full root returns
  `ENOSPC`. FAT32's root is a normal chain and does grow.
- Creation accepts 8.3 names only. Duplicate names are rejected
  (case-insensitive).
- A failed creation releases the new directory cluster. A directory extension
  performed before a later failure stays linked (an empty cluster); this is
  documented, not silently reclaimed.

### Deletion (M5 stage 4.3)

`unlink` / `rmdir` order: validate the target and its cluster chain, mark the
32-byte entry deleted (0xE5), flush, release the chain, flush again. A cluster
is never released while an entry can still reference it.

- Chains are validated first (bounded walk, Floyd cycle detection); a corrupted
  chain is refused with an I/O error and nothing is released.
- Root directories have no entry and are refused (`EBUSY`).
- `rmdir` iterates the directory first and returns `ENOTEMPTY` if any real
  entry exists; it also requires a valid, acyclic chain.
- Entries preceded by long-name entries are refused (`ENOSYS`): their LFN
  entries would otherwise be left orphaned. Creation is 8.3-only, so files
  created by ZenoxOS can always be deleted.
- A flush failure after the entry was written leaves the entry deleted but the
  chain allocated (a leak). This partial-failure behavior is documented; there
  is no transactional deletion.

### Rename (M5 stage 4.4)

`rename` moves or renames a file or directory by editing directory metadata
only - the cluster chain, size, attributes and timestamps are carried over
from the source entry; no data is copied.

- **Same directory**: the 11-byte name in the existing entry is rewritten in
  place (no duplicate entry) and flushed.
- **Different directory**: a destination entry is written and flushed, a moved
  directory's `..` entry is updated to the new parent (cluster 0 for the
  FAT12/16 fixed root, the root cluster for FAT32) and flushed, then the source
  entry is marked deleted and flushed.
- **Ancestry**: before moving a directory the driver walks the destination
  parent's `..` chain (bounded by the cluster count) and refuses a move into
  itself or a descendant; a broken or cyclic chain is treated as unsafe.
- **No overwrite**: an existing destination name returns `EEXIST`; directories
  are never merged.
- Long-name entries are not renamed (`ENOSYS`), consistent with deletion.

### Crash consistency

There is no journal, and a flush is a barrier, not a transaction. An
interruption can still leave allocated-but-unreferenced clusters (a leak) or a
partially updated directory entry. The ordering above removes the worst case
(an entry pointing at unwritten data). Power-loss recovery is not guaranteed
and is not claimed.

### Persistence methodology

`tools/test_persistence.py` prepares one GPT disk image, boots ZenoxOS twice
against the exact same file and runs the init process each time: the first boot
creates `/PERSIST.TXT` with a deterministic payload and powers off cleanly; the
second boot reopens and compares it byte for byte. Success requires both a
clean shutdown and an exact payload match. This proves ordinary persistence
across a clean reboot, not crash consistency.

### Truncation to any size (M5 stage 5)

- Shrink to 0 releases the chain (entry cleared, flushed, then the chain).
- Shrink inside the chain keeps `ceil(size/cluster)` clusters, terminates the
  kept tail with EOC, updates the directory size, flushes, then releases the
  tail and flushes again.
- Grow extends through the normal write path with zeroed data (reusing its
  allocation, rollback and ordering).
- Retained data is untouched; invalid targets are rejected.

### Long names on the write path (M5 stage 5)

- Creation, deletion and rename now handle LFN entries (lookup already did).
- Short names are generated (uppercase 8.3, `~N` suffix when needed, collision
  checked against existing entries); LFN entries carry the original name with
  validated sequence numbers, last-entry flag and short-name checksum.
- An LFN is used when the name does not fit 8.3 or contains lowercase.
- Non-ASCII names are rejected (`EINVAL`).
- Deletion marks the whole LFN run and the short entry deleted; rename writes
  the new entry (LFN + short) first, then deletes the old run.
- Malformed LFN sequences on disk are rejected with an I/O error, never
  misread.

### Integrity checker (M5 stage 5)

`vfs_fsck` reports free/used clusters, orphan clusters (allocated but
unreachable), cross-linked chains, invalid entries, bad clusters and differing
FAT copies. It is **detection only** and never repairs; the self-test verifies
that the volume is unmodified afterwards.

## Known limitations

- Read-only: no writes, no file creation, no FSInfo updates.
- No exFAT, no FAT64, no mirroring awareness (both FAT copies are assumed
  identical).
- Cluster size up to 64 KiB, no defragmentation, no bad-cluster remapping.
- Timestamps, attributes (hidden/system/read-only) and permissions are not
  exposed through the VFS yet.
- One-sector FAT cache; large directories are re-walked per index.
- No caching of file contents.
