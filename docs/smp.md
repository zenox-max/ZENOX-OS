# ZenoxOS SMP Groundwork

Status: M3. Discovery and per-CPU preparation only. **One CPU executes
ZenoxOS**; secondary processors remain parked in firmware.

## What is implemented

- MADT processor enumeration (`src/acpi.c`): APIC id and enabled flag for
  every processor entry, including x2APIC entries.
- Per-CPU data (`src/smp.c`):

  ```c
  typedef struct {
      uint32_t apic_id;
      uint32_t cpu_index;
      bool     is_bsp;
      bool     enabled;      /* enabled in the MADT              */
      bool     online;       /* actually executing ZenoxOS code  */
      uint64_t stack_top;    /* prepared stack                   */
      uint64_t stack_guard;
  } cpu_info_t;
  ```

- BSP identification by matching the hardware LAPIC id against the MADT.
- One guarded stack (4 KiB guard + 64 KiB stack, from the PMM) prepared for
  every enabled secondary processor.
- `smp_init()` records counts; the `cpus` shell command shows topology.

## Why the secondaries are parked

Starting an AP safely requires infrastructure that does not exist yet:

1. A real-mode/SIPI trampoline below 1 MiB, mapped and reserved.
2. A per-CPU GDT/IDT and `GS`-based per-CPU access.
3. Synchronization primitives that are safe before the scheduler exists.
4. IPI delivery (INIT/SIPI/reschedule) and a per-CPU run queue.
5. A scheduler to give the APs work.

Bringing APs up now would introduce concurrent execution with no locking
discipline - exactly what the project directive forbids. The APs therefore stay
in firmware, and `online_count` is 1.

## Planned AP bring-up (future milestone)

1. Reserve a trampoline page below 1 MiB; copy real-mode startup code.
2. Send INIT, wait, send SIPI twice with the vector.
3. AP enters long mode on its prepared stack, loads the shared GDT/IDT.
4. AP initializes its LAPIC, sets `GS_BASE` to its `cpu_info_t`.
5. AP parks in a wait loop until the scheduler assigns work.
6. Spinlocks, atomics and memory ordering are audited before step 6.

## Per-CPU access

The BSP currently accesses its `cpu_info_t` directly. Once APs run, per-CPU
state will be reached through `GS` (`swapgs` / `wrmsr GS_BASE`), because a
global pointer would race. This is documented, not implemented.

## Resource budget

- `ZENOX_MAX_CPUS` = 8.
- 68 KiB of PMM memory per enabled secondary (guard + stack), allocated at boot
  and unused until AP startup.
- Per-CPU metadata is a few dozen bytes per processor.

## Testing

- QEMU default (1 CPU): MADT lists 1, BSP online.
- `python tools\test_boot.py --smp 2`: MADT lists 2 enabled CPUs, 1 online,
  1 parked with a prepared stack; the kernel self-test `SMP topology discovery`
  passes.
- No test starts a secondary processor, because no code does.

## Known limitations

- x2APIC not enabled; x2APIC APIC ids above 255 are stored but not used.
- No CPU hotplug, no NUMA, no per-CPU caches.
- AP stacks are not yet guard-armed (their guard pages are only meaningful once
  an AP runs on them).
