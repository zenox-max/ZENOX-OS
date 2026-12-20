# ZenoxOS M4 Stage 6 - Verification, Stress and Release Audit

Status: complete. All results below were produced by booting the kernel in
QEMU 11.2 + OVMF (q35) and reading the serial log; compilation success alone is
never treated as a result.

## Regression matrix

| Configuration | Boot checks | Kernel self-tests |
|---|---|---|
| ESP, 256 MiB | 21/21 | 30/30 |
| ISO, 256 MiB | 21/21 | 30/30 |
| ESP, 2048 MiB | 21/21 | 30/30 |
| ESP, 5120 MiB (RAM above 4 GiB) | 21/21 | 30/30 |
| ESP, `-smp 2` (APs parked) | 21/21 | 30/30 |
| ESP, `-cpu max` | 21/21 | 30/30 |

No test was removed, weakened or skipped; the M0-M4 Stage 5 suites all still
run.

## Simultaneous process execution

`simultaneous user processes` launches two ring-3 spinners, samples both PCBs
with interrupts disabled (so the reaper cannot clear them mid-inspection), and
samples again one tick later. Recorded run:

```
overlap pid 11/tid 16/cr3 0x0000000000100000 + pid 12/tid 17/cr3 0x0000000000118000,
counters +5098947/+5068333, survivor pid 13
```

This is overlapping-lifetime evidence, not sequential exit records:

- both PCBs were alive at the same instant, with distinct pids, distinct thread
  ids and distinct address-space identifiers (CR3);
- both user-space counters advanced by ~5 million during one tick, so both
  processes received CPU time under timer preemption and neither monopolized
  execution (ratio 1.006);
- the survivor round kills one process with a cross-process probe and verifies
  the other still exits normally with its pid.

Ring-3 timer interrupts are counted (`thread_user_irqs`), e.g. +166 in one
soak and 25 during the ring-3 lifecycle test, proving preemption happened while
the CPU was in user mode.

## Syscall fuzzing

Tested from the kernel dispatcher and from ring 3:

- unknown/boundary numbers (`SYS_COUNT`, `+1`, 255, 256, 999, `~0`),
- bad descriptors (0, 2), zero-length, oversized (`4097`, `~0`) and
  window-crossing buffers, kernel pointers, unmapped user pages, pointer
  overflow (`~0 + 2`),
- invalid info fields, invalid sleep counts, repeated `SYS_EXIT` attempts from
  the shell thread,
- the same checks in ring 3 (the user program verifies the error codes and
  exits 0).

All returned the documented error codes, allocated nothing (PMM and heap
statistics unchanged), and did not disturb any other process.

## Privilege / return-context validation

- 9 x 9 RIP/RSP combinations across the user window boundary, kernel addresses,
  non-canonical values and `~0` checked against `syscall_return_is_safe`.
- A ring-3 syscall that returns with an unmapped RSP was terminated as a user
  fault with a recorded status; the kernel kept running.
- The SYSRET refusal path (invalid RIP) is fail-closed but only reachable
  through kernel corruption, so it is not executed by tests. This is an
  unresolved coverage gap, not a claimed pass.

## Process lifecycle stress

30 spawn/exit cycles mixing normal exits and kernel-probe faults:

```
free pages 63770 -> 63770 -> 63770
```

Free pages were sampled at baseline, mid-run (after 15 cycles and reaping) and
at the end; all equal. Exit statuses are recorded in the exit-record table,
PCBs are cleared only after the owning thread has switched away, and stacks,
page tables and data pages return to the PMM.

## Concurrency soak

Up to 2 seconds / 60 spawns of a mixed workload (normal ring-3 programs,
kernel-probe faults, quick exits), with timer preemption and repeated syscalls:

```
38 processes over 2040 ms in 19 samples (min live free 63770),
ring-3 IRQs +166, free 63770 -> 63770
```

Memory was sampled every iteration: the live minimum equals the baseline (each
process is small and reaped quickly), and the final free count equals the
starting count. `ring-3 IRQs +166` proves the timer interrupted user mode
during the soak. Stability is claimed from the flat memory trend and the
per-sample statistics, not merely from QEMU still running.

## Memory baselines

- 256 MiB guest, default CPU: 62,749 free pages at the prompt.
- 256 MiB guest, `-cpu max`: 63,773 free pages (different firmware reservations).
- Boot matrices at 2 GiB and 5 GiB show the full address space managed; see
  `docs/memory-layout.md`.

Baselines differ between CPU models because the firmware reserves different
amounts, but within a configuration every stress/soak run returns exactly to
its own baseline.

## Architecture and security audit

| Area | Finding |
|---|---|
| Memory ownership | Process pages are freed only in `process_destroy`, after the owner thread is dead and the space is not active; `paging_destroy_address_space` only walks the private user window. ELF load failures roll back their own pages. |
| Paging permissions | U/S is set at every level for user pages; kernel mappings are supervisor-only; verified by `paging_query_in` checks in the self-tests. |
| W^X | Kernel image W^X enforced per page; ELF loader rejects W+X and maps RX / R-NX / RW-NX. |
| Privilege transitions | One validated `IRETQ` entry (selectors, alignment, cleared GPRs); SYSRET validated and sanitized; ring-3 faults terminate the process. |
| Syscall ABI | `docs/syscalls.md` matches `src/syscall.h`; negative error codes verified for every invalid class. |
| Address-space destruction | Refuses the active CR3 and any space referenced by a live thread; double destruction is prevented by clearing the PCB. |
| Scheduler lifecycle | Context switches run after EOI; dead threads are never selected; the reaper runs on the resuming thread's stack. |
| Stack alignment | Kernel ABI 16-byte alignment at calls; user entry at 8 mod 16 as SysV expects; verified by running user code. |
| Interrupt state | Scheduler and allocators use interrupt-disabled critical sections; SYSCALL clears IF via FMASK. |
| Failure paths | User faults terminate; kernel faults panic with a serial-first diagnostic; allocation failures return errors. |

## Milestone completion checklist (M4)

- [x] Kernel threads with guarded stacks and context switching.
- [x] Preemptive round-robin scheduler with sleep, wait queues and mutexes.
- [x] Processes with independent address spaces and reclamation.
- [x] TSS/IST, SYSCALL/SYSRET, documented ABI and user-pointer validation.
- [x] Validated ELF64 loading with rollback.
- [x] Ring-3 execution with kernel/user separation.
- [x] Two isolated user processes executing concurrently under preemption.
- [x] User processes cannot access kernel memory or each other's private pages.
- [x] Invalid syscalls, arguments and return contexts handled safely.
- [x] Process termination reclaims all resources (PMM returns to baseline).
- [x] Stress and soak runs show no progressive memory loss.
- [x] All M0-M3 regression tests remain green.
- [x] Documentation and skills updated.

## Unresolved risks

- User-pointer validation has a TOCTOU window (no per-process lock or
  fault-fixup copy yet).
- No `swapgs`/per-CPU GS; all syscall/SMP assumptions are single-CPU.
- XMM register state is not cleared on ring-3 entry (the kernel never uses SSE).
- The invalid-return refusal path is untested by construction.
- Empty slab pages are never returned to the PMM.
- One thread per process; address-space teardown assumes no other thread
  shares it.
- Timer accuracy and preemption behaviour are validated under QEMU TCG, whose
  timing differs from real hardware.
