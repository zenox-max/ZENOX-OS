# ZenoxOS Project Status

Last updated: 2026-12-20

## Tracks

- **Independent kernel research track** - the custom UEFI-booted x86-64 kernel
  in this repository. Active.
- **Practical distribution track** - a Linux-kernel-based ZenoxOS with the
  desktop, compatibility layers and customization ecosystem. Not started; not
  part of this repository.

## Milestone 0 (foundation) - COMPLETE

- [x] Repository audit and implementation plan (`docs/architecture.md`).
- [x] Git repository initialized, baseline commit created, `.gitignore` added.
- [x] Boot hang root-caused and fixed (see below).
- [x] Repeatable booting in QEMU/OVMF from the ESP directory.
- [x] Boot diagnostics: image base/size/firmware in the serial boot banner,
      detailed panic dumps, serial mirror of all console output.
- [x] ISO generation (`tools/make_iso.py`, no external tools) and ISO boot.
- [x] Architecture, boot-sequence and memory-layout documentation.
- [x] C++ freestanding decisions prepared (`docs/cpp-freestanding-plan.md`).

## Build status

- `.\build.ps1` - **passing**. Produces
  `build/esp/EFI/BOOT/BOOTX64.EFI` (44,032 bytes, PE32+, subsystem EFI
  application, entry `efi_entry`) and `build/zenox.iso` (8,486,912 bytes).
- Toolchain: Clang 23.1.7, NASM 3.02, lld-link 23.1.7, QEMU 11.2.0, Python 3.15.

## Test results (verified)

| Test | Result |
|---|---|
| `python tools\test_boot.py` (ESP, 256 MiB) | **16/16 checks passed** |
| `python tools\test_boot.py --iso` | **16/16 checks passed** |
| `python tools\test_boot.py --memory 2048` | **16/16 checks passed** |
| Kernel `selftest` | **9/9 suites passed** |
| `python tools\validate_skills.py` | 20 skills valid |

The boot test covers: shell prompt, boot log, all shell commands, RTC,
self-tests, PS/2 keyboard injection, framebuffer screenshot (1280x720) and ACPI
poweroff.

## Bugs found and fixed in M0

1. **OVMF hang on the default `pc` machine** - the 4 MiB pflash layout does not
   work on i440fx. Fixed by pinning `-machine q35`.
2. **Triple fault in `gdt_flush`** - data segment registers were loaded with the
   code selector `0x08`, causing `#GP(8)` before the IDT existed. Fixed in
   `src/arch/cpu.asm`.
3. **Serial input loss on bursts** - edge-triggered IRQ4 plus a 16550 FIFO; the
   Windows stdio chardev also drops bytes. Fixed with an IIR-driven drain, a
   polling fallback, ELCR level configuration, and a TCP serial chardev in the
   test harness.
4. **Test assertion bugs** - the RTC regex and the keyboard prompt assumption
   were corrected.

## Known bugs / limitations

- No paging, no user mode, no scheduler, no storage, no networking, no SMP.
- PMM is limited to the first 4 GiB of physical memory.
- The kernel heap is a bump allocator with no free.
- Serial bulk paste is still limited by the RX ring (128 events); not required
  for M0.
- The `tools/ovmf` firmware blobs are no longer used (QEMU's firmware is used
  instead) and can be removed after review.

## Next milestone (M1) - proposed, not started

C++ freestanding foundation, per `docs/cpp-freestanding-plan.md`:

1. Add C++ flags to `build.ps1` for `.cpp` files.
2. Implement the minimal runtime (`operator new/delete`, `__cxa_pure_virtual`,
   guard stubs or a policy that forbids them).
3. Convert one well-tested module as a pilot.
4. Extend `selftest` with a C++-specific test (vtable, template, allocation).
5. Keep both boot tests green and record the image-size delta.

M2 and later: paging/protection, APIC/SMP, processes and syscalls, storage and
VFS, networking, desktop bridge.

## Dependencies

- LLVM/Clang + lld-link, NASM, QEMU (with its OVMF code image), Python 3, Git.

## Language policy

Existing kernel code is C11 + NASM. The project directive specifies C++ and
Assembly for the first milestone. The migration policy (C++ for new components,
existing C preserved) is documented in `docs/cpp-freestanding-plan.md` and
awaits approval before M1 work begins.
