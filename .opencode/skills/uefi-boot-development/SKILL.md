---
name: uefi-boot-development
description: UEFI firmware and boot chain engineering for ZenoxOS on x86-64. Covers PE32+ EFI images, GOP framebuffer handover, memory-map capture, ACPI RSDP discovery, ExitBootServices, Secure Boot and boot media. Use when working on src/boot.c, src/efi.h, src/bootinfo.h, ESP layout, OVMF behavior or firmware-specific boot failures.
---

# ZenoxOS UEFI Boot Development

ZenoxOS boots as a UEFI application and then abandons firmware services. This
skill owns everything between the firmware handing control to `efi_entry()`
and `zenox_entry()` receiving a validated `boot_info_t`.

Project context: ZenoxOS has two tracks - a practical Linux-kernel-based
distribution and this independent kernel research track. This skill applies to
the kernel research track (the freestanding UEFI kernel in this repository).

## Engineering responsibilities

- Own the EFI entry point, protocol discovery and the boot-services window.
- Select a usable GOP mode and describe the framebuffer exactly (format,
  stride, dimensions, base, size).
- Capture the final memory map with a consistent map key and hand it over.
- Locate the ACPI RSDP through the configuration table.
- Call `ExitBootServices()` correctly, retrying if the map key goes stale.
- Report fatal boot errors through `ConOut` before exit and through serial or
  framebuffer afterwards.
- Keep the PE32+ image loadable by OVMF, real UEFI firmware and future
  chainloaders; keep it signable for Secure Boot.
- Define and document the boot media layout (FAT ESP, `EFI/BOOT/BOOTX64.EFI`,
  ISO/El Torito, PXE in the future).

## When this skill activates

- Changes to `src/boot.c`, `src/efi.h` or `src/bootinfo.h`.
- Firmware, GOP, memory-map or `ExitBootServices` failures.
- PE/COFF linking problems, EFI subsystem or entry-point errors.
- Secure Boot, signing, NVRAM boot entries or boot-order debugging.
- Changes to `build.ps1` that affect the EFI image or ESP layout.

## Required technical knowledge

- UEFI 2.x specification: Boot Services, Runtime Services, protocols,
  configuration tables, event and TPL rules.
- PE32+ EFI application layout: subsystem `EFI_APPLICATION` (10), entry point,
  relocations, `ImageBase`, section alignment.
- UEFI calling convention (`EFIAPI`, Microsoft x64 ABI): RCX/RDX/R8/R9,
  callee-saved RBX/RBP/RDI/RSI/RSP/R12-R15, 16-byte stack alignment.
- Graphics Output Protocol: `QueryMode`, `SetMode`, `Mode->Info`,
  `FrameBufferBase`, `FrameBufferSize`, pixel formats RGB/BGR/bitmask.
- Memory map semantics: descriptor stride, `MapKey`, why the key changes after
  any allocation, why the map must be re-read immediately before exit.
- `ExitBootServices()` contract: no Boot Services calls afterwards; only
  Runtime Services with their own restrictions; the firmware's identity
  mapping of RAM remains usable.
- OVMF behavior in QEMU, FAT ESP discovery, and the difference between
  `-bios`, pflash CODE and writable VARS.

## Recommended workflow

1. Read the relevant UEFI spec section before changing protocol usage.
2. Reproduce in QEMU + OVMF first; note the exact OVMF build (CODE/VARS blobs).
3. Add serial or `ConOut` breadcrumbs when the failure point is unclear.
4. Keep Boot Services pointers inside the boot phase only; copy anything the
   kernel needs into static `.bss` or loader-owned memory.
5. Build, boot headless, capture serial and a screenshot, and record the result.
6. If hardware-specific, document the firmware version and smoking gun.

## Implementation standards

- Check every `EFI_STATUS` with `EFI_ERROR()`; never ignore a failing
  `SetMode`, `LocateProtocol`, `GetMemoryMap` or `ExitBootServices`.
- Store the handoff structure in static storage. It must never reference pool
  memory that dies with Boot Services.
- Disable the watchdog (`SetWatchdogTimer(0, 0, 0, NULL)`) early.
- Validate GOP data: stride >= width, non-zero base and size, supported pixel
  format, plausible dimensions.
- Re-read the memory map inside the exit retry loop; never reuse a stale key.
- Keep the EFI phase free of C++ exceptions, RTTI and global constructors that
  are not explicitly initialized.
- Do not install protocols or leave events registered that the kernel does not
  need.
- Never call `ConOut`, `Stall` or any Boot Service after a successful exit.

## Testing and verification

- `.\build.ps1` and `python tools\test_boot.py` for the headless boot path.
- Boot with Secure Boot off and, once signing exists, on.
- Try multiple GOP modes and at least one non-RGB pixel format if available.
- Verify with 2 GB RAM (project minimum) and with a small memory size to find
  map edge cases.
- Check the PE with `llvm-readobj --file-headers`: machine AMD64, subsystem
  `EFI_APPLICATION`, entry point matching `efi_entry`.
- Inspect `build/zenox.map` when a symbol is unexpectedly missing.
- Record OVMF CODE/VARS provenance and hashes in docs if firmware behavior
  changes.

## Common engineering mistakes

- Using Boot Services (including `ConOut`, `Stall`, pool allocation) after
  `ExitBootServices`.
- Caching `EFI_GRAPHICS_OUTPUT_PROTOCOL *` or `ConOut` in `boot_info_t`.
- Assuming `PixelsPerScanLine == HorizontalResolution`.
- Assuming the GOP pixel format is always BGR.
- Forgetting that `GetMemoryMap` itself may change the map key.
- Assuming all memory is below 4 GiB or contiguous.
- Ignoring the `EFI_MEMORY_DESCRIPTOR` stride and casting the map directly.
- Relying on the UEFI shell or a specific boot entry instead of removable-media
  default `EFI/BOOT/BOOTX64.EFI`.
- Treating an OVMF hang as a kernel bug without checking whether the app was
  ever loaded (screenshot the firmware console, inspect the FAT image).

## Security and performance considerations

- Enable Secure Boot compatibility from the start: reproducible image layout,
  a documented signing step and no self-modifying boot code.
- Treat all firmware data as untrusted input: validate descriptors, GOP fields
  and configuration tables.
- Keep the EFI phase minimal and single-threaded; no networking in the
  bootloader unless a future feature explicitly requires it.
- Zero boot buffers that may contain firmware secrets before handing control on.
- Prefer 1280x720-class modes for speed on software rendering; document why.

## Integration with other ZenoxOS components

- `os-architecture` - boot phase boundary and handoff contract.
- `kernel-development` - `zenox_entry()` and `boot_info_t` consumers.
- `x86-64-assembly` - EFI ABI entry, stack alignment and `__chkstk`.
- `os-build-toolchain` - PE/COFF target, lld-link flags, ESP generation.
- `qemu-kernel-testing` - OVMF pflash setup and boot harness.
- `os-security-engineering` - Secure Boot, signing and firmware trust.

## Documentation requirements

- Document the boot flow, the handoff structure field by field, and which
  fields may be NULL.
- Record firmware versions and quirks actually observed, never assumed.
- Keep the boot media layout and signing procedure in `docs/`.
- When behavior changes, update the boot test assertions in the same change.
