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
- **M3 - platform and interrupt-controller modernization**: complete.
- **M4 - execution model**: **stages 1-4 complete** (kernel threads, preemptive scheduler, processes and address spaces, syscalls and privilege infrastructure); Stage 5 (ELF loading and user mode) awaiting authorization.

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

## M4 stages 1-2 summary

- **Stage 1 - kernel threads** (`src/thread.c/.h`, `src/arch/thread.asm`):
  thread control blocks, per-thread 32 KiB guarded kernel stacks, creation,
  exit, state management, context switching and cooperative scheduling.
- **Stage 2 - preemptive scheduler**: round-robin ready queue, APIC-timer
  preemption with a 5-tick slice, the post-EOI switch hook, sleep/wake, wait
  queues, a mutex, and interrupt-safe PMM/heap critical sections.
- Switches only happen after the interrupt controller is acknowledged; the
  scheduler never runs with a lock held or from an unacknowledged IRQ.
- Documented in `docs/scheduler.md`.
- **Stage 3 - process infrastructure** (`src/process.c/.h`): process control
  blocks, private 4-level address spaces with a shared kernel half and a
  1 TiB user window at 64 TiB, per-thread CR3 switching, process creation and
  termination, complete page ownership and cleanup, and verified cross-process
  isolation. Documented in `docs/processes.md`.
- **Stage 4 - syscalls and privilege infrastructure** (`src/syscall.c/.h`,
  `src/uaccess.c/.h`, `src/arch/syscall.asm`): GDT privilege layout with a
  64-bit TSS, IST stacks for #DF/NMI/#MC, SYSCALL/SYSRET entry and return with
  stack selection and fail-closed return validation, ABI v1 with a dispatcher
  and registration, strict user-pointer validation, and six initial calls
  (getpid, exit, write, info, yield, sleep). Documented in
  `docs/cpu-privileges.md` and `docs/syscalls.md`.

## Build status

- `.\build.ps1` - **passing**. Produces
  `build/esp/EFI/BOOT/BOOTX64.EFI` (93,696 bytes, PE32+, EFI application,
  entry `efi_entry`) and `build/zenox.iso` (8,536,064 bytes).
- Toolchain: Clang 23.1.7, NASM 3.02, lld-link 23.1.7, QEMU 11.2.0, Python 3.15.

## Test results (verified)

| Configuration | Result |
|---|---|
| ESP, 256 MiB | **21/21 boot checks**, 23/23 self-tests |
| ISO, 256 MiB | **21/21 boot checks**, 23/23 self-tests |
| ESP, 2048 MiB | **21/21 boot checks**, 23/23 self-tests |
| ESP, 5120 MiB (RAM above 4 GiB) | **21/21 boot checks**, 23/23 self-tests |
| ESP, `-smp 2` | **21/21 boot checks**, 23/23 self-tests |
| ESP, `-cpu max` | **21/21 boot checks**, 23/23 self-tests |

The 23 kernel self-test suites include strings, framebuffer, PMM, heap
(slab/large/aligned/free/reuse/double-free), IDT (256 gates), timer rate
accuracy (APIC vs PIT), RTC, CPUID/TSC, COM1/i8042, paging, protection and
fault recovery, ACPI, APIC + vector registry, SMP topology, kernel threads,
preemptive round-robin, sleep/wake, mutex, wait queue/lost wakeup, process
isolation, TSS + IST privilege infrastructure, system calls + user pointers,
and the C++ runtime.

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

**M4 stages 1-4**:

- `thread_switch` preserved only six registers, but the Windows x64 ABI also
  treats RDI and RSI as callee-saved; a live local was corrupted into a
  trap-flag value, causing a #DB panic in `thread_sleep`.
- PIT channel 0 in mode 3 generated two IRQs per period through the I/O APIC,
  halving the measured TSC clock; mode 2 (rate generator) is now used.
- The APIC timer was calibrated in a busy-wait window but runs in the hlt
  regime under emulation; calibration now waits on PIT interrupts with `hlt`.
- A thread woken from sleep could wait up to a full time slice; the idle thread
  now reschedules immediately when something wakes.
- User mappings had no U/S bit on intermediate page-table entries, so no page
  would have been user-accessible; fixed in table creation and splitting.
- The process-isolation test's PMM baseline raced with the reaper freeing
  earlier threads' stacks; the test now waits for the system to quiesce.
- The periodic LAPIC period is now refined by counting LAPIC vs PIT interrupts
  over the same window instead of TSC deltas across `hlt`.
- `cpuid_leaf` did not preserve RBX. CPUID clobbers it and the Windows x64 ABI
  treats it as callee-saved, so the caller's vendor-string bytes became a bogus
  pointer and caused a page fault.
- The SYSCALL test helper clobbered RDI/RSI (also callee-saved) while passing
  syscall arguments, corrupting its caller.
- The timer accuracy self-test compared against the TSC while the LAPIC rate
  depends on vCPU scheduling under emulation; it now compares APIC ticks to
  PIT ticks, which are affected equally.

## Other known limitations

- Identity-mapped kernel only; no per-process address spaces, user mode or
  copy-on-write.
- Empty slab pages are not reclaimed; the heap is not IRQ-safe.
- No 1 GiB pages, swap, page cache or demand paging.
- Fault recovery only for explicit probes; other kernel faults are fatal.
- Threads have no priorities, no per-thread FPU state, no console
  serialization and no explicit join (see `docs/scheduler.md`).
- Processes are address-space containers: no user mode, fork/exec, IPC, file
  descriptors or exit status yet (see `docs/processes.md`).
- Syscalls: no file-descriptor table, no blocking I/O, and user-pointer
  validation assumes the address space is not concurrently modified. The
  ring-3 SYSRET path exists but cannot execute until Stage 5. No `swapgs` or
  per-CPU GS yet (see `docs/syscalls.md`, `docs/cpu-privileges.md`).
- The `tools/ovmf` blobs are unused and can be removed after review.

## M4 remaining stages (5) - awaiting authorization

Stages 1-4 are complete (see above). Remaining:

- **Stage 5 - ELF64 loading and user mode**: validated loader, segment
  permissions, user/kernel stack separation, a minimal user test program, and
  the kernel shell kept operational until user space is verified.
- **Stage 6 - testing**: process isolation, user/kernel protection, syscall
  validation, ELF loading, two isolated user processes, and the full M0-M3
  matrix.

Exit criteria: two isolated user processes execute concurrently under the
preemptive scheduler while every previous milestone test stays green.

## Dependencies

- LLVM/Clang + lld-link, NASM, QEMU (with its OVMF code image), Python 3, Git.

## Language policy

Existing kernel code is mostly C11 + NASM. Since M1, new kernel components may
be C++20 under the freestanding policy in `docs/cpp-freestanding-plan.md` (no
hosted library, exceptions or RTTI). `timer` is the verified pilot conversion;
migration is incremental and always tested.
