# ZenoxOS Project Status

Last updated: 2026-12-20

## Tracks

- **Independent kernel research track** - the custom UEFI-booted x86-64 kernel
  in this repository. Active.
- **Practical distribution track** - a Linux-kernel-based ZenoxOS with the
  desktop, compatibility layers and customization ecosystem. Not started; not
  part of this repository.

## Milestones

- **M0 - foundation**: complete. Boot under QEMU/OVMF (q35), git, ISO
  generation, architecture/boot/memory docs.
- **M1 - C++ freestanding foundation**: complete.
- **M2 - paging and memory protection**: complete.
- **M3 - platform and interrupt-controller modernization**: **complete**.

## M3 summary

- **ACPI** (`src/acpi.c`): RSDP validation (signature, v1 and extended
  checksums), XSDT/RSDT enumeration, per-table signature/length/checksum
  validation, FADT (SCI, PM1a_CNT, PM timer, reset register), MADT (LAPIC base
  and override, CPUs incl. x2APIC entries, I/O APICs, interrupt source
  overrides) and HPET (base, period, comparators, counter width).
- **Interrupt controllers** (`src/apic.c`, `src/irq.c`): xAPIC LAPIC enabled
  via `IA32_APIC_BASE`; I/O APIC redirection entries with MADT GSI translation,
  polarity and trigger; a 256-entry vector registry with one owner per vector;
  correct LAPIC/PIC EOI; spurious APIC and PIC handling; documented 8259 PIC
  fallback.
- **IDT**: all 256 vectors now have generated stubs and present gates (was 48).
- **Timers** (`src/timer.cpp`): TSC and APIC timer calibrated against a polled
  PIT channel-2 window (no interrupts needed); LAPIC timer periodic tick, or
  TSC-deadline one-shot when the CPU exposes it (CPUID.01H:ECX[24]); PIT
  fallback. One-shot `tsc_deadline_rearm()` is the tickless-idle groundwork.
- **SMP groundwork** (`src/smp.c`): MADT processor enumeration, per-CPU data,
  BSP identification by LAPIC id, a guarded 64 KiB stack prepared for every
  enabled secondary. APs stay parked; only the BSP runs.
- **Diagnostics**: new `acpi`, `irq` and `cpus` shell commands; idle residency
  and handler duration measured in TSC cycles (true hardware interrupt latency
  is not claimed).

## Build status

- `.\build.ps1` - **passing**. Produces
  `build/esp/EFI/BOOT/BOOTX64.EFI` (74,240 bytes, PE32+, EFI application,
  entry `efi_entry`) and `build/zenox.iso` (8,517,632 bytes).
- Toolchain: Clang 23.1.7, NASM 3.02, lld-link 23.1.7, QEMU 11.2.0, Python 3.15.

## Test results (verified)

| Configuration | Result |
|---|---|
| ESP, 256 MiB | **20/20 boot checks**, 15/15 self-tests |
| ISO, 256 MiB | **20/20 boot checks**, 15/15 self-tests |
| ESP, 2048 MiB | **20/20 boot checks**, 15/15 self-tests |
| ESP, 5120 MiB (RAM above 4 GiB) | **20/20 boot checks**, 15/15 self-tests |
| ESP, `-smp 2` | **20/20 boot checks**, 15/15 self-tests |
| ESP, `-cpu max` | **20/20 boot checks**, 15/15 self-tests |

The 15 kernel self-test suites: strings, framebuffer, PMM, heap
(slab/large/aligned/free/reuse/double-free), IDT (256 gates), timer accuracy,
RTC, CPUID/TSC, COM1/i8042, paging, protection and fault recovery, ACPI
discovery/validation, APIC + vector registry (incl. spurious path and PIC
fallback registration), SMP topology, C++ runtime.

## Verified limitations

- **TSC-deadline**: implemented and detected, but QEMU TCG (even `-cpu max`)
  does not expose the CPUID feature, so only the periodic-LAPIC fallback could
  be exercised. Real hardware or KVM is required to test the deadline path.
- **Legacy PIC boot**: cannot be boot-tested under OVMF because the firmware
  itself requires the local APIC (`-cpu qemu64,-apic` and `-machine
  q35,acpi=off` both fail before reaching the kernel). The PIC registration
  path is unit-tested instead.
- HPET is discovered and validated but not yet used for timekeeping.
- x2APIC is detected but not enabled; no MSI/MSI-X, no IPIs.
- Secondary processors are parked; ZenoxOS executes on one CPU.

## Bugs found and fixed

**M0**: OVMF pflash hang on `pc`; GDT segment-selector bug; serial burst loss;
test assertion bugs.

**M1**: C++20 volatile increment warning.

**M2**: framebuffer and RAM mappings missing `PTE_WRITE`; writable kernel pages
missing `PTE_NX`; PMM bitmap placed at physical address 0 masquerading as NULL.

**M3**: none open. Improvements made during the milestone: calibration moved to
a polled PIT window (independent of interrupts and more accurate), and the
panic path de-duplicated on serial.

## Other known limitations

- Identity-mapped kernel only; no per-process address spaces, user mode or
  copy-on-write.
- Empty slab pages are not reclaimed; the heap is not IRQ-safe.
- No 1 GiB pages, swap, page cache or demand paging.
- Fault recovery only for explicit probes; other kernel faults are fatal.
- The `tools/ovmf` blobs are unused and can be removed after review.

## Next milestone (M4) - proposed, awaiting authorization

**Execution model: threads, scheduler, syscalls and user mode**

1. Kernel threads with per-task kernel stacks and guard pages.
2. Preemptive round-robin/priority scheduler driven by the APIC timer.
3. Blocking primitives: wait queues, mutexes, sleep/wake.
4. TSS + IST stacks and a syscall entry path (`syscall`/`sysret`).
5. Per-process address spaces (extending `paging.c`) and an ELF loader.
6. User mode with validated syscall arguments; shell eventually moves to user.
7. Tests: two-thread preemption, sleep/wake, lost-wakeup, stack overflow,
   user/kernel isolation, and the full existing matrix kept green.

Exit criteria: two isolated user processes run concurrently under a
preemptive scheduler, with all prior boot/protection/ACPI/APIC tests passing.

## Dependencies

- LLVM/Clang + lld-link, NASM, QEMU (with its OVMF code image), Python 3, Git.

## Language policy

Existing kernel code is mostly C11 + NASM. Since M1, new kernel components may
be C++20 under the freestanding policy in `docs/cpp-freestanding-plan.md` (no
hosted library, exceptions or RTTI). `timer` is the verified pilot conversion;
migration is incremental and always tested.
