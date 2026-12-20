# ZenoxOS virtio-blk Driver

Status: M5 Stage 1. Implemented in `src/virtio_blk.c` over the modern
virtio-pci interface. Verified in QEMU 11.2 on q35.

## Verified device and negotiated features

- QEMU device: `virtio-blk-pci`, PCI id `1af4:1001` (transitional), class
  01:00.00, IRQ line 11 / pin A.
- Transport: PCI with the **modern virtio 1.0 MMIO interface**:
  - common configuration in BAR1 (4 KiB),
  - notify, ISR and device configuration through the virtio PCI capabilities,
  - device configuration (capacity) in BAR4 (16 KiB, 64-bit BAR).
  - The type-5 "PCI configuration access" capability is ignored: it points at
    an I/O BAR and is not needed for our own config space.
- Negotiated features: `VIRTIO_F_VERSION_1` only. The device advertises more;
  the driver deliberately does not accept features it does not implement.
- Virtqueue 0, size 256 (as advertised by the device).

A legacy-only device (no modern capabilities) is rejected with an explicit
error; only the modern interface is supported.

## Initialization sequence

1. Find the device by PCI vendor/device id; enable memory decoding and bus
   mastering.
2. Walk the PCI capability list, map the MMIO BARs, and record the common,
   notify, ISR and device configuration addresses (plus the notify multiplier).
3. Reset: write `device_status = 0` and wait for it to read 0.
4. `ACKNOWLEDGE | DRIVER`.
5. Read the 64-bit device features; require `VIRTIO_F_VERSION_1`; write the
   driver feature bits.
6. `FEATURES_OK` and verify the device kept it (rejects unsupported bits).
7. Select queue 0, read `queue_size`, allocate the descriptor/avail/used rings
   from the PMM (zeroed, page-aligned), program `queue_desc/driver/device`,
   `queue_enable = 1`, read `queue_notify_off`.
8. Read capacity (512-byte sectors) from the device configuration.
9. `DRIVER_OK`; fail if the device reports `FAILED`.
10. Register the `block_device_t` as `vblk0`.

## Request path

One request is in flight at a time:

- Descriptor chain: `[header 16 B, read-only] -> [data, read or write] ->
  [status byte, device-write]`.
- The header (`type`, `reserved`, `sector`) and the status byte live in a
  dedicated PMM page; the data buffer is the caller's validated kernel buffer.
- The available ring entry is published with a full memory fence before
  `avail.idx` is incremented, another fence, then the queue is notified by
  writing the queue index to `notify_base + notify_off * multiplier`.
- Completion: poll the used ring (`used.idx`) until it advances, with a 2 s
  timeout, then check the used element id and the status byte (0 = OK,
  1 = I/O error, 2 = unsupported).
- The ISR status register is read to clear the interrupt cause.

No PCI interrupt line is routed to the I/O APIC, so completions are polled.
This is a documented design choice, not an assumption that interrupts work.

## DMA and memory safety

- The kernel is identity-mapped, so physical == virtual for all kernel memory;
  descriptor addresses are kernel addresses.
- Before submission every page of the data buffer must be present, writable
  and non-user in the page tables; addresses in the user window are rejected.
- The LBA range is validated against the device capacity before descriptors
  are built, so the device can never be pointed outside the disk.
- Descriptor count is fixed at three and the buffer length is the exact
  request length.

## Timeout and recovery

If the used ring does not advance within 200 timer ticks (2 s), the driver
counts a timeout, resets the device (`device_status = 0`) and marks it absent;
later requests return `BLOCK_ENODEV`. Full re-initialization after a timeout is
future work - the failure is reported rather than silently retried.

## Disk image and QEMU configuration

`tools/make_disk.py` creates a raw image (default 8 MiB = 16384 sectors):

- the first 8 sectors contain the deterministic pattern
  `byte(lba, off) = (lba * 37 + off) & 0xFF`,
- everything else is zero,
- an existing image is never overwritten without `--force` (explicit
  blank-disk initialization).

QEMU attachment (used by `tools/test_boot.py`, available in `run.ps1`):

```
-drive if=none,id=disk0,file=build/test-disk.img,format=raw
-device virtio-blk-pci,drive=disk0
```

`run.ps1` initializes `build/test-disk.img` only when it is missing (or with
`-FreshDisk`) and otherwise attaches it unchanged; `-NoDisk` boots without it.
The ESP and ISO workflows are unaffected.

## Testing

The `block storage + virtio-blk` self-test verifies:

- device presence, 512-byte sectors and plausible capacity,
- the sector-0 pattern and an 8-sector multi-sector read against the
  deterministic image pattern,
- an 8-sector write followed by read-back and byte comparison,
- the last sector (boundary) write/read,
- rejection of out-of-range LBAs, LBA+count overflow, zero count, oversized
  count and NULL buffers,
- that malformed requests do not modify the target buffer,
- ten repeated write/read cycles.

The boot harness attaches the disk in every matrix configuration and checks
the `block` command output. Results: 22/22 boot checks and 31/31 self-tests in
all six configurations.

## Known limitations

- Modern virtio-pci only; legacy-only devices are rejected.
- One virtqueue, one outstanding request, no indirect descriptors.
- Polled completion; MSI-X/INTx routing is not implemented.
- No feature negotiation for `VIRTIO_BLK_F_FLUSH`, read-only, discard or
  block-size - the driver assumes 512-byte sectors.
- A timeout disables the device instead of re-initializing it.
- No asynchronous or scatter/gather I/O.
