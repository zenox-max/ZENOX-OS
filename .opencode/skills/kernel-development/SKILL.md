---
name: kernel-development
description: C11 kernel engineering for ZenoxOS (x86_64, UEFI-booted, freestanding). Use when adding or changing kernel subsystems, initialization order, kprintf output, syscalls, or anything under src/ that runs after ExitBootServices().
---

# ZenoxOS Kernel Development

Kernel code is freestanding C11, with new components allowed to use
freestanding C++20 since M1 (see `docs/cpp-freestanding-plan.md`). It is
compiled with `clang --target=x86_64-unknown-windows-msvc` and linked by
`lld-link` as a PE32+ EFI application. There is no libc, no hosted C++ runtime,
and no virtual memory: physical addresses are used directly as pointers.

## Ground rules

- **Windows x64 ABI everywhere.** UEFI calls use `EFIAPI` (`__attribute__((ms_abi))`).
  Preserve RBX, RBP, RDI, RSI, RSP, R12-R15; arguments are RCX, RDX, R8, R9.
- **Build flags are not negotiable** (`build.ps1`): C uses `-ffreestanding -fno-stack-protector
  -mno-red-zone -mgeneral-regs-only -fno-builtin -fno-unwind-tables -O2 -std=c11 -Wall -Wextra -Werror`;
  C++ adds `-std=c++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -nostdinc++`.
  No SSE/AVX, no floating point, no red zone, warnings are errors.
- **Only static storage survives firmware handover.** After `ExitBootServices()` any
  pointer obtained from Boot Services (except what `boot.c` copied into static buffers)
  is invalid. `boot_info_t` must only reference static `.bss` or memory described by the map.
- **No `malloc`/`free`.** Use `kmalloc`/`kzalloc` (bump allocator, never freed) or
  `pmm_alloc_pages`/`pmm_free_pages`. See the `memory-management` skill.
- **No paging yet.** Identity map left by firmware. Do not assume addresses above
  4 GiB are allocatable (PMM bitmap covers first 4 GiB only).
- **Single CPU, ring 0 only.** No SMP, no user mode yet (GDT has dormant user selectors
  0x18/0x20 for future use).

## Boot handoff chain

```
UEFI firmware
  -> efi_entry()            src/boot.c     Boot Services + GOP + memory map + RSDP
  -> ExitBootServices()
  -> zenox_entry(&g_boot)   src/kernel.c   never returns to firmware
       cpu_cli()
       serial_early_init()
       gfx_init(&fb)        halts on failure
       console_init()
       pmm_init(&memmap)
       banner + [  ok  ] lines
       cpu_init()           GDT, IDT (256 gates), PIC remap (all IRQs masked)
       acpi_init()          RSDP/XSDT validation, FADT/MADT/HPET
       paging_init()        address space, W^X image, guard page, load CR3
       apic_init()          LAPIC/IOAPIC bring-up (8259 masked on success)
       smp_init()           MADT processors, per-CPU data, parked APs
       irq_init()           vector registry
       timer_init()         APIC timer (TSC-deadline if supported) or PIT
       keyboard/serial      drivers, then irq_attach_isa + unmask
       cpu_sti()
       shell_run()
```

Initialization contract:
1. Interrupts stay disabled until every handler for an unmasked IRQ is installed.
2. `pmm_init` runs before anything that allocates.
3. `console_init` runs before any `kprintf`.
4. `gfx_init` must succeed or the kernel halts; there is no fallback console.

## Source map

| File | Responsibility |
|---|---|
| `src/boot.c` | UEFI phase: GOP mode selection, memory map capture, ACPI RSDP, `ExitBootServices` retry loop |
| `src/bootinfo.h` | `boot_info_t`, `zx_framebuffer_t`, `zx_memmap_t`, `zenox_entry` |
| `src/kernel.c` | `zenox_entry`, init ordering, boot banner |
| `src/cpu.c/.h` | GDT, IDT, 8259 PIC, `isr_dispatch`, panic `exception_handler` |
| `src/arch/entry.asm` | Kernel entry trampoline, 64 KiB kernel stack + 4 KiB guard |
| `src/memory.c/.h` | Physical page bitmap allocator + slab/page kernel heap (`kmalloc`/`kfree`) |
| `src/paging.c/.h` | 4-level page tables, identity map, W^X protection, guard page |
| `src/fault.c/.h` | Recoverable #PF/#GP probes used by the protection tests |
| `src/acpi.c/.h` | RSDP/XSDT validation, FADT/MADT/HPET parsing |
| `src/apic.c/.h` | LAPIC/IOAPIC setup, redirection entries, timer primitives |
| `src/irq.c/.h` | Vector registry, EOI policy, spurious handling, latency |
| `src/smp.c/.h` | Processor discovery, per-CPU data, prepared AP stacks |
| `src/thread.c/.h` | Kernel threads, preemptive scheduler, sleep, wait queues, mutexes |
| `src/process.c/.h` | Process control blocks, private address spaces, switching and cleanup |
| `src/syscall.c/.h` | Syscall ABI, dispatcher, registration, initial calls |
| `src/uaccess.c/.h` | User pointer validation and bounded copies |
| `src/arch/syscall.asm` | SYSCALL entry/return and the register-preservation test helper |
| `src/elf.c/.h` | ELF64 validation, segment loading and rollback |
| `src/arch/usermode.asm` | Validated IRETQ transition to ring 3 |
| `src/arch/user_elf.asm` | Embeds the built user program into the kernel image |
| `user/hello.c`, `user/user.ld` | Minimal static ELF64 user program and its layout |
| `src/arch/thread.asm` | Context switch and new-thread bootstrap |
| `src/arch/fault.asm` | Probe context save/restore, guarded read/write/exec |
| `src/console.c/.h` | framebuffer terminal + COM1 mirror, `kprintf`/`ksnprintf`, status bar |
| `src/gfx.c/.h` | framebuffer pixel primitives, RGB/BGR/bitmask conversion |
| `src/keyboard.c/.h` | PS/2 scan code set 1 -> ASCII, ring buffer, IRQ1 |
| `src/serial.c/.h` | COM1 16550 driver, IRQ4 receive ring buffer |
| `src/timer.c/.h` | PIT 100 Hz tick counter, busy-wait, TSC calibration |
| `src/rtc.c/.h` | CMOS RTC UTC date/time |
| `src/power.c/.h` | ACPI poweroff / reset |
| `src/shell.c/.h` | interactive shell (`help about clear cpu date echo logo mem poweroff reboot selftest uptime`) |
| `src/string.c/.h` | `memcpy`, `memset`, `strcmp`, ... (freestanding replacements) |
| `src/arch/isr.asm` | exception/IRQ stubs and `interrupt_frame_t` layout |
| `src/arch/cpu.asm` | `gdt_flush`, `idt_load`, `cpuid_leaf`, `__chkstk` |
| `src/io.h` | inline port I/O, `cpu_cli/sti/hlt`, `irq_save/irq_restore`, `rdtsc`, `read_cr2` |
| `src/version.h` | `ZENOX_NAME`, `ZENOX_VERSION` (0.1.0), `ZENOX_CODENAME` ("Aurora") |

## Conventions

- Headers are `#pragma once`, include `<stdint.h>`/`<stddef.h>` directly.
- Public functions are prefixed by subsystem (`pmm_*`, `con_*`, `timer_*`, `pic_*`,
  `keyboard_*`, `serial_*`, `gfx_*`, `rtc_*`).
- Any custom formatter must go through `kprintf`/`ksnprintf`; `%p` prints `0x`-prefixed
  hex, `%llu` for 64-bit values, and `size_t` must be cast to `unsigned long long` for `%llu` on
  Windows x64 (`size_t` is 64-bit; `%zu` is supported where used — match surrounding style).
- `interrupt_frame_t` in `cpu.h` must stay byte-for-byte in sync with the push order in
  `src/arch/isr.asm`. Never reorder one without the other.
- New interrupt vectors require: stub in `isr.asm`, table entry in `isr_stub_table`/`irq_stub_table`,
  gate in `idt_init`, dispatch case in `isr_dispatch`, EOI handling, and unmask in `kernel.c`.
- Check `shell.c` `g_cmds[]` before adding a command; keep alias + help text + handler together.

## Adding a kernel feature: checklist

1. Decide if it needs interrupts, allocation, or port I/O; pick the right init point in `zenox_entry`.
2. Keep statics zero-initialized and sized at compile time (no large stack buffers; the
   UEFI stack is reused).
3. Handle failure explicitly; do not silently ignore `NULL` from `kmalloc`.
4. Add a `selftest` case in `shell.c` when logic is testable in isolation.
5. Build and verify (below). Never claim a change works without both passing.

## Verification

```powershell
.\build.ps1                 # clang + nasm + lld-link -> build\esp\EFI\BOOT\BOOTX64.EFI
python tools\test_boot.py   # headless QEMU boot, shell, keyboard, screenshot, poweroff
.\run.ps1                   # interactive QEMU with serial on stdio
```

`test_boot.py` must report `ALL CHECKS PASSED`. It greps the serial log for the boot
banner strings, so changing `kernel.c` status lines requires updating the test.
Serial output is the primary debugging channel (`-serial stdio`).
