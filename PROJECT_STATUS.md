# ZenoxOS Project Status

Last updated: 2026-12-20

## Tracks

- **Independent kernel research track** - the custom UEFI-booted x86-64 kernel
  in this repository (`src/`, `build.ps1`, `run.ps1`).
- **Practical distribution track** - a Linux-kernel-based ZenoxOS with the
  desktop, compatibility layers and customization ecosystem. Not present in
  this repository yet.

## Current milestone

Kernel research milestone 1: a minimal, genuine ZenoxOS bootable system
(x86-64, UEFI, reproducible build, boot identity, safe error handling).

## Build status

- `.\build.ps1` - **passing**. Produces
  `build/esp/EFI/BOOT/BOOTX64.EFI` (PE32+, subsystem EFI application, entry
  `efi_entry`) with Clang 23.1.7, NASM 3.02 and lld-link.
- Toolchain installed on this machine: LLVM 23.1.7, NASM 3.02, QEMU 11.2.0.

## Test status

- `python tools\test_boot.py` - **FAILING**. QEMU + OVMF starts and the
  firmware executes, but the ZenoxOS shell prompt never appears on the serial
  console; the serial log is empty. The EFI application's load/handoff path is
  under investigation. No boot success is claimed until this passes.
- `python tools\validate_skills.py` - **passing** (20 skills).

## Completed

- UEFI boot phase: GOP mode selection, memory-map capture, ACPI RSDP lookup,
  `ExitBootServices` retry loop and `boot_info_t` handoff.
- Kernel core: framebuffer console, PMM bitmap allocator + bump heap,
  GDT/IDT/8259 PIC, PIT timer, PS/2 keyboard, 16550 serial, CMOS RTC,
  ACPI power off/reset.
- Interactive shell with line editing, history, tab completion and commands
  `help about clear cpu date echo logo mem poweroff reboot selftest uptime`.
- Kernel self-test suite (strings, framebuffer, PMM, heap, IDT, timer, RTC,
  CPUID/TSC, I/O controllers).
- Skills Library: 20 skills in `.opencode/skills/` (2 preserved, 18 added),
  documented in `docs/skills-library.md`.

## In progress

- Diagnosing why OVMF does not reach the ZenoxOS shell (boot hang).

## Pending

- Fix the boot path and get `tools/test_boot.py` to `ALL CHECKS PASSED`.
- Capture a framebuffer screenshot and verify keyboard input end to end.
- Paging, user mode, scheduler, storage, network, desktop (long term).
- ISO generation and installer media.
- C++ adoption decision for new kernel components (requires authorization;
  existing code is C11).

## Known bugs

- Boot hang described above: QEMU/OVMF runs, no ZenoxOS serial output.

## Dependencies

- LLVM/Clang + lld-link, NASM, QEMU, OVMF CODE/VARS blobs in `tools/ovmf/`.
- Python 3 for the test and validation scripts.

## Language policy

The existing kernel is C11 + NASM. The project directive specifies C++ and
Assembly for the first milestone; no language migration was performed during
the Skills Library task. New code follows the language of the files it touches
unless the maintainer authorizes a migration.
