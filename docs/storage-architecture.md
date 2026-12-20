# ZenoxOS Storage Architecture

Status: M5 Stage 1. The block layer (`src/block.c/.h`) and one hardware driver
(virtio-blk, `docs/virtio-blk.md`) exist. There is no partition table, no VFS,
no filesystem and no file syscall yet - by design for this stage.

## Layering

```
user / kernel consumers
        |
   block layer          src/block.c   validation, accounting, device registry
        |
   block driver         src/virtio_blk.c   virtio PCI + virtqueue + DMA
        |
   PCI transport        src/pci.c       config space, BAR sizing/mapping
        |
   hardware / QEMU virtio-blk device
```

Above the block layer (M5 Stage 2):

```
   partition layer      src/partition.c  GPT/MBR -> bounded child devices
        |
   VFS core             src/vfs.c        inode/dentry/file/superblock/mount
        |
   FAT driver           src/fat.c        FAT12/16/32 (read + limited write)
        |
   descriptor layer     src/fd.c         per-process descriptor table
        |
   file syscalls        src/syscall.c    open/read/write/close/stat/seek/getdents
```

See `docs/partition-management.md`, `docs/vfs-architecture.md` and
`docs/fat-filesystem.md`.

Drivers are hardware-specific and register a `block_device_t`; the block layer
never knows about virtqueues, PCI or MMIO. A future AHCI or NVMe driver
registers the same structure without changing the layer above.

## Block device interface

```c
typedef int (*block_rw_fn)(block_device_t *dev, uint64_t lba,
                           uint32_t count, void *buffer);

typedef struct block_device {
    uint32_t    id;            /* assigned by block_register       */
    char        name[16];      /* e.g. "vblk0"                     */
    uint32_t    sector_size;   /* power of two, >= 512             */
    uint64_t    sector_count;
    bool        read_only;
    block_rw_fn read;
    block_rw_fn write;
    void       *private_data;
} block_device_t;
```

Operations: `block_register`, `block_get`, `block_count`, `block_read`,
`block_write`, `block_submit`, `block_validate`, `block_error_name`.

A `block_request_t` carries device, LBA, sector count, buffer, direction and
status for callers that want a request object.

## Validation (always before the driver)

A request is rejected with `BLOCK_EINVAL` unless:

- the device exists and the buffer is non-NULL,
- `1 <= count <= BLOCK_MAX_SECTORS` (128, i.e. 64 KiB per request),
- `lba + count` does not overflow and is within `sector_count`.

Writes to a read-only device return `BLOCK_EROFS`. Validation happens in the
block layer *and* the driver re-checks the LBA range before building DMA
descriptors (defence in depth).

## Flush and durability (M5 stage 4.1)

- `block_supports_flush(dev)` is true only when the backend negotiated the
  capability **and** installed a flush callback. It is never inferred.
- `block_flush(dev)` returns `BLOCK_OK` only after the backend completed a
  real flush; `BLOCK_ENOTSUP` when the device cannot flush; otherwise the
  backend error (`BLOCK_EIO`, `BLOCK_ETIMEDOUT`, `BLOCK_ENODEV`).
- Each device tracks `flush_count` and `last_was_flush`; `block_flushes()`
  aggregates them for diagnostics (`block` command).
- A flush is an ordering barrier for data already submitted to the device. It
  is **not** a transaction: it cannot make a multi-sector metadata update
  atomic.

virtio-blk negotiates `VIRTIO_BLK_F_FLUSH` only when the device offers it, and
then serves flushes as `VIRTIO_BLK_T_FLUSH` requests (header + status, no data
descriptor) with the same timeout, used-ring and EOI handling as I/O requests.
A device that does not offer the feature is reported as non-flushable, and the
filesystem falls back to its documented weaker guarantee.

## Error model

| Code | Meaning |
|---|---|
| `BLOCK_OK` | success |
| `BLOCK_EINVAL` | invalid device, range, length or buffer |
| `BLOCK_EIO` | device reported an error |
| `BLOCK_ETIMEDOUT` | request did not complete in time |
| `BLOCK_ENODEV` | no such device / device disabled |
| `BLOCK_EROFS` | write to a read-only device |

## Accounting and diagnostics

The layer counts successful requests, transferred bytes, device errors and
rejected requests separately (`block_requests`, `block_bytes`, `block_errors`,
`block_rejected`). The `block` shell command prints the registered devices,
the virtio-blk state and these counters; `pci` lists PCI devices and BARs.

## Filesystems above the block layer

Partitions, the VFS and FAT sit above this layer; see
`docs/partition-management.md`, `docs/vfs-architecture.md` and
`docs/fat-filesystem.md`. Drivers never see file or directory structures.
FAT currently supports create, write, extend, truncate to any size, mkdir,
unlink, rmdir and rename (with long-name entries on the write path), plus an
integrity checker, with flush-ordering where the device supports it.

## Concurrency model

- The block layer assumes requests are serialized by the caller; it is not
  IRQ-safe. The virtio driver takes a sleeping mutex when the scheduler is
  running, so concurrent callers cannot corrupt the virtqueue.
- Single CPU only; secondary processors are parked. No SMP safety is claimed.

## Buffer rules

- Buffers are kernel memory, identity-mapped (`virt == phys`). The virtio
  driver verifies that every page of the range is present, writable and
  supervisor (`user == 0`) before handing the address to the device.
- User memory must be copied into a kernel buffer by a higher layer first
  (`copy_from_user`), never passed to a block driver.
- The device is told the exact byte length, so it cannot write outside the
  validated range.

## Adding another driver

1. Implement `read`/`write` callbacks with the same signature.
2. Fill a static `block_device_t` (name, sector size/count, callbacks).
3. Call `block_register()` during subsystem init.
4. Keep DMA, interrupts and hardware quirks inside the driver.

## Known limitations

- No request queue, async I/O, scatter/gather or caching yet.
- No flush/barrier support (needed before a journaling filesystem).
- One request in flight per device.
- No hotplug; devices are discovered once at boot.
