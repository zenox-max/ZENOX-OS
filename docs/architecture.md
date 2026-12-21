# ZenoxOS Architecture

Status: describes the current implementation (kernel 0.1.0, "Aurora") in the
independent kernel research track. It does not describe the Linux-based
distribution track, which is not part of this repository.

## Tracks

| Track | Kernel | Where |
|---|---|---|
| Independent kernel research | custom ZenoxOS kernel | this repository |
| Practical distribution | Linux kernel foundation | future, separate effort |

Never claim a distribution-track feature (Wine, Waydroid, the desktop shell,
the marketplace) from kernel-track code, and never claim compatibility just
because a directory or a plan exists.

## Current system at a glance

ZenoxOS boots as a UEFI application and then abandons firmware services. It is
a single-address-space, single-CPU, ring-0 kernel: the shell is the only
"userspace" today, running in the same address space. Kernel code is C11 and
C++20 (freestanding subset, see `docs/cpp-freestanding-plan.md`) plus NASM.

```
UEFI firmware (QEMU's edk2/OVMF)
  |  GOP framebuffer, memory map, ACPI RSDP, configuration tables
  v
boot phase            src/boot.c        Boot Services only, ends with ExitBootServices()
  |  boot_info_t
  v
kernel                src/kernel.c      zenox_entry(), init order
  |-- console         src/console.c     framebuffer terminal + COM1 mirror, kprintf
  |-- graphics        src/gfx.c         pixel primitives, RGB/BGR/bitmask packing
  |-- memory          src/memory.c      PMM bitmap allocator + bump heap
  |-- cpu             src/cpu.c         GDT, IDT, 8259 PIC, panic path
  |-- drivers         timer, keyboard, serial, rtc, power
  |-- shell           src/shell.c       line editor, commands, self-tests
```

## Component map

| Component | Files | Responsibility |
|---|---|---|
| Boot | `boot.c`, `efi.h`, `bootinfo.h` | GOP mode selection, memory map, RSDP, handoff |
| Kernel core | `kernel.c`, `kernel.h`, `version.h` | Entry point, init order, identity |
| Console | `console.c/.h`, `font8x16.c/.h` | Text output, ANSI-free terminal, formatting, bars |
| Graphics | `fb.c/.h`, `gfx.c/.h` | Framebuffer manager (pitch, formats, bounds) and drawing primitives |
| Memory | `memory.c/.h` | Physical pages, kernel heap, statistics |
| Paging | `paging.c/.h` | 4-level page tables, mapping, protection, W^X |
| Faults | `fault.c/.h`, `arch/fault.asm` | Recoverable fault probes used by tests |
| ACPI | `acpi.c/.h` | RSDP/XSDT validation, FADT/MADT/HPET parsing |
| APIC | `apic.c/.h` | LAPIC/IOAPIC setup, redirection entries, timer primitives |
| IRQ | `irq.c/.h` | Vector registry, EOI policy, spurious handling, latency |
| SMP | `smp.c/.h` | Processor discovery, per-CPU data, prepared AP stacks |
| Threads | `thread.c/.h`, `arch/thread.asm` | TCBs, guarded stacks, context switch, preemptive scheduler, wait queues and mutexes |
| Processes | `process.c/.h` | PCBs, private address spaces, switching, ownership and cleanup |
| Syscalls | `syscall.c/.h`, `arch/syscall.asm` | ABI, dispatcher, SYSCALL/SYSRET entry and return |
| Console input | `console_input.c/.h` | Blocking/non-blocking console reads for kernel and user processes |
| Input events | `input.c/.h`, `mouse.c/.h`, `pointer.c/.h` | Unified key/pointer event ring, PS/2 mouse driver, pointer overlay |
| Shared memory | `shm.c/.h` | Refcounted shared page objects, capability handles, mapping lifecycle |
| Display output | `display.c/.h` | Exclusive display ownership, validated user presentation |
| Root filesystem | `rootfs.c/.h` | Single owner of the mounted root partition table and device |
| User shell | `user/shell.c` | Ring-3 command shell (`/SHELL.ELF`) |
| User access | `uaccess.c/.h` | User pointer validation and bounded copies |
| ELF / user mode | `elf.c/.h`, `arch/usermode.asm`, `arch/user_elf.asm`, `user/` | ELF64 validation and loading, ring-3 entry, executables loaded from the VFS (M6.1) |
| PCI | `pci.c/.h` | Config space, device enumeration, BAR sizing and mapping |
| Block layer | `block.c/.h` | Device registry, request validation, accounting |
| virtio-blk | `virtio_blk.c/.h` | Virtio PCI transport, virtqueue, DMA read/write requests |
| Partitions | `partition.c/.h` | GPT/MBR parsing, validation, bounded partition devices |
| VFS | `vfs.c/.h` | Inode/dentry/file/superblock/mount objects, path resolution |
| FAT | `fat.c/.h` | Read-only FAT12/16/32 filesystem driver |
| CPU | `cpu.c/.h`, `arch/isr.asm`, `arch/cpu.asm`, `arch/entry.asm` | Descriptor tables, stack, PIC, ISR dispatch, panic |
| Timer | `timer.c/.h` | PIT 100 Hz tick, TSC calibration |
| Keyboard | `keyboard.c/.h` | PS/2 scan code set 1 to ASCII, IRQ1 ring |
| Serial | `serial.c/.h` | COM1 16550, IRQ4 + polled drain, ring |
| RTC | `rtc.c/.h` | CMOS UTC date/time |
| Power | `power.c/.h` | ACPI S5 poweroff, reset |
| Shell | `shell.c/.h` | Editor, history, completion, commands, self-tests |
| C++ runtime | `cpp_runtime.cpp`, `cpp_selftest.cpp/.h` | Global new/delete, pure-virtual panic, guard stubs, C++ self-test |
| Library | `string.c/.h`, `io.h` | Freestanding string/memory and port I/O helpers |

## Execution model

- x86-64 long mode, ring 0 only. No user mode, no syscalls.
- One CPU, preemptive round-robin kernel threads (M4 stages 1-2); interrupt
  handlers preempt threads. See `docs/scheduler.md`.
- Each thread carries an address space (`cr3`); processes own private PML4s
  whose kernel half is shared with the master address space (M4 stage 3). See
  `docs/processes.md`.
- The TSS and IST stacks are loaded at boot; `SYSCALL` enters through LSTAR
  and returns with `SYSRET` (user) or `IRETQ` (kernel). See
  `docs/cpu-privileges.md` and `docs/syscalls.md`.
- Ring 3 is active for user processes: a validated static ELF64 is loaded into
  the process address space and entered through a validated `IRETQ` frame.
  User faults terminate the process; they never panic the kernel. See
  `docs/user-mode.md`.
- GDT: null, 64-bit kernel code `0x08`, kernel data `0x10`, dormant user data
  `0x18` and user code `0x20` for the future.
- Paging: the kernel owns a 4-level address space, identity-mapped, with NX and
  CR0.WP enabled. Kernel text is RX, rodata R/NX, data/bss RW/NX, the stack has
  a guard page and the framebuffer is RW/NX. See `docs/memory-layout.md`.
- Stack: a dedicated 64 KiB kernel stack in `.bss` with a 4 KiB guard page;
  `zenox_entry` switches to it from the firmware stack.

## Interrupt model

- Local APIC + I/O APIC are the primary controller (xAPIC MMIO mode), with the
  8259 PIC as a documented fallback when the CPU or firmware cannot provide a
  usable APIC. When the APIC is active the PIC is fully masked.
- Vectors: 0-31 CPU exceptions, 32-47 legacy PIC IRQs (fallback only), 0x40-0xFD
  dynamically allocated APIC vectors, 0x50 LAPIC timer, 0xFE LAPIC error,
  0xFF spurious. The IDT has 256 gates.
- A vector registry (`src/irq.c`) enforces one owner per vector and carries the
  controller, GSI and delivery counters. EOI policy lives in the dispatcher
  (LAPIC EOI or 8259 EOI).
- The LAPIC timer (periodic, or TSC-deadline one-shot when the CPU supports it)
  drives the 100 Hz tick; the PIT remains the fallback and the calibration
  reference.
- Interrupt gates clear IF on entry; `iretq` restores the interrupted flags.
- Handlers do minimal work: acknowledge, move bytes into ring buffers, return.
- Long work (echo, command execution, rendering) runs in the shell context.
- Page faults are reported with CR2, the decoded error code (present, write,
  instruction fetch, reserved bit, user), the faulting RIP and registers. The
  panic path writes to serial first and only then to the framebuffer, so a
  broken console cannot recurse.
- Explicit fault probes (`fault_probe_read/write/exec`) can recover from #PF
  and #GP; every other fault is fatal. The probes power the protection tests.
- Secondary processors are discovered but parked; only the BSP executes
  kernel code.

Details and the M4 release audit: `docs/interrupts.md`, `docs/acpi.md`,
`docs/smp.md`, `docs/scheduler.md`, `docs/processes.md`, `docs/user-mode.md`,
`docs/stage6-verification.md`.

## I/O model

- Port I/O for the PIC, PIT, PS/2, UART and CMOS.
- MMIO for the GOP framebuffer, the LAPIC/I-O APIC pages and virtio PCI BARs
  (mapped read/write, non-executable, after paging is enabled). Cache
  attributes come from the firmware MTRR/PAT configuration.
- Block storage through virtio-blk (DMA buffers are kernel memory validated
  against the live page tables; completions are polled with a timeout). See
  `docs/storage-architecture.md` and `docs/virtio-blk.md`.
- Filesystems: partition tables (GPT/MBR) produce bounded block devices,
  which the VFS mounts; the FAT driver is read-only. See
  `docs/partition-management.md`, `docs/vfs-architecture.md` and
  `docs/fat-filesystem.md`.
- Polled transmit for serial output, interrupt-driven receive with a polled
  fallback drain.
- No DMA, no PCI enumeration, no storage or network yet.

## Build and boot artifacts

- Compiler: `clang --target=x86_64-unknown-windows-msvc`, freestanding C11 for
  `.c` files and freestanding C++20 for `.cpp` files (no exceptions, RTTI,
  threadsafe statics or hosted C++ library), Microsoft x64 ABI, no red zone, no
  SSE (`-mgeneral-regs-only`), `-Werror`.
- Assembler: NASM `-f win64`.
- Linker: `lld-link /subsystem:efi_application /entry:efi_entry /nodefaultlib`.
- ESP: `build/esp/EFI/BOOT/BOOTX64.EFI`.
- ISO: `build/zenox.iso`, generated by `tools/make_iso.py` (content-sized
  FAT12/16 boot image + El Torito UEFI entry + minimal ISO9660).
- Firmware: QEMU's `edk2-x86_64-code.fd` on `q35`, with a blank writable VARS
  store.

## Design invariants

1. `boot_info_t` only references static buffers or memory described by the
   UEFI map; no Boot Services pointers survive `ExitBootServices`.
2. Interrupts stay disabled until every handler for an unmasked IRQ is ready.
3. `pmm_init` runs before anything allocates.
4. `console_init` runs before any `kprintf`.
5. A missing framebuffer is fatal and reported on serial.
6. IRQ handlers never block, allocate or print.
7. All terminal writes go through `con_putc` so serial and framebuffer stay in
   sync - except the panic path, which writes serial first.
8. No page is ever both writable and executable.
9. The kernel stack guard page is never mapped.
10. Panics are explicit: no silent corruption.
11. Syscall arguments are never trusted: user ranges are validated against the live page tables before every copy.
12. A user return context is validated before SYSRET; an invalid one halts instead of returning.

## Windowing and compositor (future)

The readiness audit, recommended user-space compositor architecture, security
model, resource estimates and implementation sequence are in
`docs/compositor-architecture.md`. Nothing of it is implemented yet.

## Deliberately not here yet

Storage and filesystems, networking, USB, SMP execution (secondary processors
are parked), ACPI AML parsing, GPU acceleration, desktop, compatibility
runtimes, AI services. These are tracked in `PROJECT_STATUS.md` and must not be
presented as implemented.
