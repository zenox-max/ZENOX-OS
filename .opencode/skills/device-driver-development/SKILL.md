---
name: device-driver-development
description: ZenoxOS hardware driver engineering for x86-64 PCs. Covers PCI/PCIe enumeration, MMIO and port I/O, DMA and IOMMU, MSI/MIS-X, USB, storage, audio, input and power management, with QEMU-based verification. Use when adding hardware support, debugging a device, or deciding whether firmware or a native driver owns a device.
---

# ZenoxOS Device Driver Development

Drivers are where ZenoxOS meets real hardware - and where most crashes and
security bugs live. Each driver must be small, timeout-bounded, IRQ-safe and
honest about what hardware it actually supports.

## Current implementation (M5 Stage 1, verified)

- PCI (`src/pci.c`): legacy 0xCF8/0xCFC config space, full bus/device/function
  enumeration, BAR decoding and sizing (I/O, 32-bit and 64-bit memory), MMIO
  BAR mapping through the kernel page tables, capability-list walking.
- virtio-blk (`src/virtio_blk.c`): modern virtio-pci MMIO transport, VIRTIO 1.0
  feature negotiation, split virtqueue, synchronous 3-descriptor requests, DMA
  buffer validation (kernel, mapped, writable, non-user), 2 s timeout with
  device reset, polled completions (PCI IRQ routing is not implemented).
- Block layer (`src/block.c`): device registry, request validation and
  separate device-error / rejected-request accounting.
- Durability: `VIRTIO_BLK_F_FLUSH` is negotiated only when offered, and a
  flush is only reported as supported after negotiation. A flush is a barrier,
  never a transaction.
- Verified 22/22 boot checks and 36/36 self-tests across the six-configuration
  matrix. Details: `docs/storage-architecture.md`, `docs/virtio-blk.md`.

## Current implementation (M7.2.2: PS/2 mouse)

- `mouse.c` owns the i8042 auxiliary port: bounded controller waits (TSC
  deadline), configuration-byte update (IRQ12 on, AUX clock on, keyboard IRQ1
  and translation kept), `0xF6`/`0xF4` with ACK/resend handling.
- A byte has exactly one owner: the keyboard handler leaves AUX bytes for
  IRQ12, the mouse handler leaves keyboard bytes for IRQ1.
- Packet decoding is a pure, unit-tested state machine; overflow and sign
  bits are handled, malformed packets resynchronize.
- Failure is never fatal: the mouse disables itself and boot continues.

## Engineering responsibilities

- Enumerate devices: PCI/PCIe configuration space, ACPI-described platform
  devices, USB topology.
- Own a device from probe to remove: reset, initialize, IRQ setup, DMA setup,
  operation, suspend/resume, shutdown.
- Provide clean subsystem interfaces (block, network, display, input, audio).
- Never leak device resources: BARs, IRQs, DMA buffers, MMIO mappings.
- Report hardware capabilities truthfully and degrade gracefully.
- Coordinate with firmware: UEFI's GOP/SNP/storage drivers disappear after
  `ExitBootServices`; the kernel must not keep using protocol pointers.

## When this skill activates

- Adding a new driver or a new device ID.
- Storage, network, display, input, USB, audio or power-management work.
- Interrupt storms, DMA corruption, timeouts or device hangs.
- QEMU device selection in `run.ps1` or `tools/test_boot.py`.

## Required technical knowledge

- PCI configuration space (legacy 0xCF8/0xCFC and ECAM), BAR types, 64-bit
  BARs, bus mastering, command register bits.
- MMIO: `volatile` accesses, access widths, memory barriers (`mfence`, `lfence`,
  `sfence`), posted writes and read-back flushes.
- DMA: bus addresses vs CPU addresses, coherent vs streaming, descriptor rings,
  alignment, bounce buffers, IOMMU.
- Interrupts: INTx, MSI, MSI-X, affinity, masking, shared lines.
- Device classes: AHCI/NVMe, xHCI, HDA, virtio (net/blk/gpu/input), e1000e,
  PS/2, UART 16550, RTC, PIT/HPET, ACPI power management.
- Defensive driver design: every register read from hardware is untrusted.

## Recommended workflow

1. Find a QEMU device that exercises the code path and add it to a test config.
2. Write the probe path with explicit failure cleanup before writing the I/O path.
3. Poll first with timeouts; add interrupts once the polled path works.
4. Add DMA only after the register interface is understood.
5. Verify with device counters, serial logs and a real workload.
6. Test hotplug/removal when the bus supports it.
7. Document supported hardware IDs and limitations.

## Implementation standards

- Every hardware wait loop has a timeout and a diagnostic message.
- No busy-waiting in IRQ handlers; acknowledge the device and defer.
- Use `volatile` MMIO accessors with the correct width; never assume the
  compiler will not merge accesses.
- Add memory barriers where the device or DMA ring requires ordering.
- Check every error/status bit you depend on; clear sticky bits explicitly.
- On probe failure, undo everything acquired so far in reverse order.
- Use IRQ-safe locking for state shared with the handler.
- Do not assume BARs are valid before enabling memory/IO decoding.
- Never derive a kernel pointer from a device-supplied address without IOMMU
  or explicit validation.

## Testing and verification

- QEMU matrix: virtio-blk, virtio-net, AHCI, NVMe, USB keyboard, e1000e, HDA,
  virtio-gpu as applicable.
- I/O stress: large writes, many small requests, queue fill, unplug during I/O.
- Interrupt accounting via QEMU monitor and driver counters.
- DMA integrity: pattern writes/reads over many buffers.
- Error injection: invalid descriptors, short reads, timeouts.
- Reboot/poweroff after device use to verify shutdown paths.
- `python tools\test_boot.py` must stay green; add device-specific checks.

## Common engineering mistakes

- Using a Boot Services protocol pointer after exit.
- Missing memory barrier before ringing a DMA doorbell.
- Wrong MMIO access width or reading a write-only register.
- Ignoring a device's 64-bit DMA limitation and handing it a high address.
- Forgetting to disable bus mastering/interrupts on remove.
- Returning from probe with a registered IRQ but no working handler.
- Assuming the device is initialized the way the firmware left it.
- Infinite wait loops on hardware that never responds.
- Sharing a lock between IRQ and process context without disabling IRQs.

## Security and performance considerations

- Devices are an attack surface: validate every descriptor length, DMA
  address and status field. Use the IOMMU when available.
- Do not map device memory as cacheable normal RAM.
- Prefer MSI/MSI-X over shared INTx where supported.
- Batch work, use interrupt coalescing and avoid per-packet allocations.
- Measure throughput and CPU cost before optimizing; document numbers.

## Integration with other ZenoxOS components

- `kernel-development` - driver model and init order.
- `interrupt-management` - IRQ ownership, MSI, EOI.
- `memory-management` - MMIO mapping, DMA buffers, page tables.
- `filesystem-engineering` - block layer consumers.
- `graphics-display-engineering` - display and GPU.
- `network-stack-development` - NIC to protocol stack.
- `os-security-engineering` - driver attack surface.
- `qemu-kernel-testing` - device matrix and automation.

## Documentation requirements

- Supported hardware table with verified/unverified status.
- Register-level notes for non-obvious sequences.
- Interrupt and DMA model, locking rules and timeout policy.
- Known erratums and workarounds, each with a test.
