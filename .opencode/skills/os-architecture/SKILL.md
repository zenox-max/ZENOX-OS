---
name: os-architecture
description: Overall ZenoxOS system architecture and design invariants (boot flow, privilege model, memory model, I/O paths, build layout). Use when planning a new subsystem, deciding where code belongs, or reasoning about cross-subsystem interactions.
---

# ZenoxOS Architecture

ZENOX OS v0.1.0 ("Aurora") is a single-address-space, single-CPU, ring-0 x86_64 kernel
booted as a UEFI application. The whole OS is one PE32+ `.efi` image built from `src/`
and placed on a FAT image as `EFI\BOOT\BOOTX64.EFI`.

## Layers, bottom to top

```
UEFI firmware (OVMF in QEMU)
   |  GOP framebuffer, memory map, ACPI RSDP, ConOut for fatal errors
boot phase  src/boot.c
   |  boot_info_t  (framebuffer, memory map, RSDP, firmware info)
   |  ExitBootServices()  -- no firmware services afterwards
kernel core  src/kernel.c
   |  console  src/console.c  -> gfx (framebuffer) + serial (COM1 mirror)
   |  memory   src/memory.c   -> PMM bitmap + slab/page heap
   |  paging   src/paging.c   -> 4-level address space, W^X, guard page
   |  cpu      src/cpu.c      -> GDT, IDT, 8259 PIC
   |  drivers  timer.c (PIT), keyboard.c (PS/2), serial.c (16550), rtc.c (CMOS), power.c (ACPI)
   |  shell    src/shell.c    -> interactive command loop (the only "userspace" today)
```

## Key architectural decisions (do not break silently)

1. **Identity-mapped paging (since M2).** The kernel owns a 4-level address space but
   keeps phys == virt; `pmm_alloc_pages()` returns a physical address that is used
   directly as a pointer. W^X, NX and a stack guard page are enforced. A higher-half or
   per-process address space is a major change touching `paging.c`, `bootinfo.h` and
   every pointer assumption in `memory.c`/`console.c`/`gfx.c`.
2. **UEFI is abandoned, not reused.** After `ExitBootServices` no Runtime Services are
   called. ACPI RSDP is only stored; AML is not parsed. `power.c` uses fixed ACPI ports
   (see `src/power.c`) rather than ACPI tables.
3. **Interrupts: APIC primary, PIC fallback (since M3).** LAPIC + I/O APIC route device
   IRQs through a vector registry; the 8259 is masked when the APIC is active. Vectors 0-31
   exceptions, 32-47 legacy PIC, 0x40+ dynamic APIC, 0x50 LAPIC timer, 0xFE error,
   0xFF spurious. The timer is the LAPIC timer (TSC-deadline when supported) with a PIT
   fallback.
4. **Interrupts are doorbells + ring buffers.** IRQ handlers (`timer_on_irq`,
   `keyboard_on_irq`, `serial_on_irq`) do minimal work; shell reads via buffers.
   Long work must not run in interrupt context (no reentrancy protection).
5. **Console is dual-sink.** `kprintf`/`con_putc` writes to the framebuffer terminal and
   mirrors to COM1. `serial_write` is raw and used before `console_init` and for raw output.
6. **Heap and PMM are explicit.** Since M2, `kmalloc`/`kfree` use slab caches plus page
   runs, and the PMM bitmap covers all firmware-reported RAM. Empty slabs are not
   reclaimed yet and the heap is not IRQ-safe; long-lived structures may still be static
   arrays.
7. **No userspace, no syscalls yet.** GDT reserves selectors 0x18 (user data) and 0x20
   (user code). The shell runs in ring 0 in the same address space. `isr.asm` does not
   `swapgs` and always uses kernel CS/SS via `iretq` from the same ring.
8. **Build is the contract.** C is C11 with `-Werror`, Windows x64 ABI, no red zone, no
   SSE (`-mgeneral-regs-only`). Nasm objects use `-f win64`. Linker: `lld-link
   /subsystem:efi_application /entry:efi_entry /nodefaultlib`.
   Note: the kernel is mostly C11. Since M1, new components may use freestanding
   C++20 under `docs/cpp-freestanding-plan.md`; migrate a module only when it is
   touched and tested.

## Repository layout

```
src/            C sources + headers (flat), src/arch/*.asm
tools/ovmf/     OVMF CODE/VARS firmware blobs
tools/test_boot.py   headless QEMU integration test
tools/fetch-tools.ps1
build.ps1       builds build/esp/EFI/BOOT/BOOTX64.EFI + build/zenox.map
run.ps1         interactive QEMU launcher (serial stdio, monitor none, -vga std)
docs/           architecture, boot, memory, C++ and skills documentation
build/          generated artifacts (esp/, obj/, *.log, screenshots)
```

## Where does my change go?

| Change | Location |
|---|---|
| Boot-time firmware interaction | `src/boot.c`, `src/efi.h`, `src/bootinfo.h` |
| Init order / new subsystem startup | `src/kernel.c` |
| New IRQ source | `src/cpu.c` (`isr_dispatch`), stub tables in `isr.asm`, driver module, `kernel.c` unmask |
| New shell command | `src/shell.c` (`g_cmds[]` + `cmd_*`) |
| New allocator/memory policy | `src/memory.c/.h` |
| Page tables / protection   | `src/paging.c/.h`, `src/fault.c/.h` |
| Process / address space    | `src/process.c/.h` |
| Output formatting / palette | `src/console.c/.h`, `src/font8x16.c` |
| New tool / test step | `tools/test_boot.py` |

## Quality bar

- Every change must build cleanly (`.\build.ps1`) and pass `python tools\test_boot.py`.
- Boot banner strings in `kernel.c` are asserted by the test; update both together.
- Prefer explicit failure paths (halt with serial message) over undefined behavior.
- Keep `skill.json` and `SKILL.md` files in `.opencode/skills/` in sync when adding skills.
