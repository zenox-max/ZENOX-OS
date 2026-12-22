# ZenoxOS

ZenoxOS (the product name shown in the boot UI is **ZENOX OS**) is a
lightweight, highly customizable hybrid PC operating system for x86-64.

This repository currently contains the **independent kernel research track**:
a freestanding, UEFI-booted kernel written in C11, C++20 and NASM with its own
boot path, console, memory manager, interrupt controller, drivers and shell.
The practical Linux-kernel-based distribution track (desktop shell,
compatibility runtimes, customization marketplace) is a separate, later effort
and is not in this repository yet.

## Current status

Verified on this machine (QEMU + OVMF, q35):

- Boots from a FAT ESP directory **and** from a generated UEFI ISO.
- Boot integration test: **78/78 checks passed** at 256 MiB, 2048 MiB and
  5120 MiB, from the ESP and the ISO, with SMP topology and `-cpu max` variants.
- Kernel self-tests: **58/58 passed** (including ring-3 user processes,
  preemption, stress/soak, ACPI, APIC, paging, protection, virtio-blk,
  GPT/MBR partitions, VFS and FAT12/16/32 read/write, shared memory and display
  output, terminal/console backend, and rendering benchmarks).
- 4-level paging with W^X kernel protection, NX, and guarded kernel stacks.
- ACPI table discovery (FADT/MADT/HPET), LAPIC + IOAPIC interrupt routing with
  a documented 8259 PIC fallback, an APIC timer tick, preemptive kernel
  threads with sleep/wait queues/mutexes, private process address spaces, and
  ring-3 user processes loaded from a static ELF64.
- Block storage: PCI enumeration, a virtio-blk driver, GPT/MBR partition
  parsing, a VFS, FAT12/16/32 read/write, per-process file descriptors, file
  syscalls, and a ring-3 init process with verified same-image reboot
  persistence.
- Interactive shell with line editing, history, tab completion and 23 commands:
  `help about clear cpu date echo logo mem memmap acpi irq cpus threads procs block pci init run rename poweroff reboot selftest uptime`.
- Block storage: PCI enumeration and a virtio-blk driver over the modern
  virtio-pci MMIO interface, with a generic validated block layer.
- Not yet present: networking, desktop.

See [PROJECT_STATUS.md](PROJECT_STATUS.md) for the detailed, evidence-based
status.

## Screenshots

Desktop shell, M7.3.5.1 (QEMU + OVMF, 1280x720 framebuffer):

| Desktop | Launcher |
| --- | --- |
| ![Desktop](artifacts/M7.3.5.1/screenshots/01-desktop-initial.png) | ![Launcher](artifacts/M7.3.5.1/screenshots/02-launcher-open.png) |

| Window focused | Window unfocused |
| --- | --- |
| ![Window focused](artifacts/M7.3.5.1/screenshots/04-window-focused.png) | ![Window unfocused](artifacts/M7.3.5.1/screenshots/05-window-unfocused.png) |

More captures per milestone under [artifacts/](artifacts/).

## Requirements

- Windows with PowerShell (the build and run scripts are PowerShell).
- LLVM/Clang with `lld-link` (tested with Clang 23.1.7).
- NASM (tested with 3.02).
- QEMU for x86_64 (tested with 11.2.0). OVMF's x86_64 code image ships with QEMU.
- Python 3 (for the boot test, ISO generator and skills validator).

## Build

```powershell
.\build.ps1
```

Produces:

- `build\esp\EFI\BOOT\BOOTX64.EFI` - the kernel as a PE32+ EFI application.
- `build\zenox.iso` - a UEFI-bootable ISO9660 image with an El Torito FAT image.

## Run

```powershell
.\run.ps1                 # interactive QEMU, 2 GB RAM, serial on stdio
.\run.ps1 -Iso            # boot the ISO through the CD-ROM
.\run.ps1 -MemoryMB 512    # smaller guest
.\run.ps1 -Headless -Serial file:C:/tmp/serial.log
```

OVMF firmware comes from the QEMU installation (the writable NVRAM store is
created blank in `build\`). Use `-FreshVars` to reset it.

## Test

```powershell
python tools\test_boot.py             # full boot integration test (ESP)
python tools\test_boot.py --iso       # same test, booting the ISO
python tools\test_boot.py --memory 2048
python tools\validate_skills.py       # OpenCode skills library
```

The harness boots headless, drives the shell over a TCP serial chardev and the
PS/2 keyboard through the QEMU monitor, runs every shell command, executes the
self-tests, captures a framebuffer screenshot and powers the machine off via
ACPI. Artifacts: `build\serial.log`, `build\screen.png`.

## Layout

```
src/                 kernel sources (C11 + NASM)
  arch/              interrupt stubs and CPU helpers
  boot.c, efi.h      UEFI boot phase
  kernel.c           kernel entry and init order
  console/gfx/font   framebuffer text console
  memory             physical page allocator + kernel heap
  cpu                GDT, IDT, 8259 PIC, panic handler
  timer/keyboard/serial/rtc/power   drivers
  shell              interactive shell and self-tests
tools/               test harness, ISO generator, skills validator
docs/                architecture and engineering documentation
.opencode/skills/    project-specific OpenCode skills
build/               generated artifacts (git-ignored)
build.ps1, run.ps1   build and run entry points
```

## Documentation

- [docs/architecture.md](docs/architecture.md) - system architecture and invariants.
- [docs/compositor-protocol.md](docs/compositor-protocol.md) - the implemented single-surface compositor protocol.
- [docs/compositor-architecture.md](docs/compositor-architecture.md) - windowing/compositor readiness audit and proposed architecture (not implemented).
- [docs/graphics.md](docs/graphics.md) - framebuffer manager, renderer, console layers and benchmarks.
- [docs/boot-sequence.md](docs/boot-sequence.md) - firmware to shell, step by step.
- [docs/memory-layout.md](docs/memory-layout.md) - memory model and measured usage.
- [docs/acpi.md](docs/acpi.md) - ACPI discovery, validation and parsed tables.
- [docs/interrupts.md](docs/interrupts.md) - vectors, APIC/IOAPIC, EOI and fallback.
- [docs/scheduler.md](docs/scheduler.md) - threads, scheduling, preemption, wait queues.
- [docs/processes.md](docs/processes.md) - process control blocks and address spaces.
- [docs/process-lifecycle.md](docs/process-lifecycle.md) - process states, wait, zombies and reaping.
- [docs/arguments-environment.md](docs/arguments-environment.md) - argc/argv/envp stack ABI.
- [docs/cpu-privileges.md](docs/cpu-privileges.md) - GDT/TSS/IST and SYSCALL/SYSRET mechanics.
- [docs/syscalls.md](docs/syscalls.md) - syscall ABI, dispatcher and user-pointer validation.
- [docs/user-mode.md](docs/user-mode.md) - ELF loading, ring-3 transition and process lifecycle.
- [docs/user-runtime.md](docs/user-runtime.md) - user-space runtime and library (zxlib).
- [docs/user-shell.md](docs/user-shell.md) - ring-3 command shell.
- [docs/input.md](docs/input.md) - keyboard/mouse drivers, event ring and pointer overlay.
- [docs/stage6-verification.md](docs/stage6-verification.md) - M4 verification, stress/soak evidence and release audit.
- [docs/storage-architecture.md](docs/storage-architecture.md) - block layer API and driver model.
- [docs/release-readiness.md](docs/release-readiness.md) - M6.7 validation, measurements and release assessment.
- [docs/virtio-blk.md](docs/virtio-blk.md) - virtio-blk transport, DMA safety and disk workflow.
- [docs/partition-management.md](docs/partition-management.md) - GPT/MBR parsing and bounded partition devices.
- [docs/vfs-architecture.md](docs/vfs-architecture.md) - VFS object model, mounts and path resolution.
- [docs/ipc-pipes.md](docs/ipc-pipes.md) - anonymous pipes, descriptor kinds and shell pipelines.
- [docs/shared-memory-display.md](docs/shared-memory-display.md) - shared memory and user display output ABI.
- [docs/fat-filesystem.md](docs/fat-filesystem.md) - read-only FAT12/16/32 driver.
- [docs/smp.md](docs/smp.md) - processor discovery and parked-AP policy.
- [docs/cpp-freestanding-plan.md](docs/cpp-freestanding-plan.md) - decisions for the C++ foundation.
- [docs/skills-library.md](docs/skills-library.md) - the project's OpenCode skills.
- [PROJECT_STATUS.md](PROJECT_STATUS.md) - verified status, known bugs and next steps.
