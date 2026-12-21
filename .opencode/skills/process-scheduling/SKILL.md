---
name: process-scheduling
description: Process, thread and scheduler engineering for ZenoxOS. Covers task control blocks, kernel stacks, context switching, preemption, run queues, wait queues, user-mode entry, syscalls, FPU state and SMP affinity. Use when introducing multitasking, changing scheduling policy or debugging hangs, lost wakeups and priority problems.
---

# ZenoxOS Process and Scheduling

The current kernel runs preemptive round-robin kernel threads in ring 0;
processes, user mode and syscalls arrive in later stages. This skill owns the
execution model without breaking interrupts or memory safety.

## Current implementation (M4 stages 1-3, verified)

- Kernel threads (`src/thread.c`): 16 TCB slots, 32 KiB guarded stacks, create/
  exit/yield/sleep, context switch in `src/arch/thread.asm`.
- Preemptive round-robin: FIFO ready queue, 5-tick slice from the APIC timer,
  context switches in a post-EOI hook (`irq_set_post_eoi_hook`).
- Blocking: sleep list, wait queues with atomic test-and-block under
  interrupt-disabled sections, a mutex built on them.
- Processes (`src/process.c`): PCBs, private 4-level address spaces with a
  shared kernel half and a 1 TiB user window at 64 TiB, per-thread CR3,
  creation/termination with full page ownership and cleanup.
- Ring 3 (M4 stage 5): static ELF64 loading, a validated IRETQ transition,
  user processes with their own stacks, ring-3 faults contained as process
  termination, and automatic reaping after the owning thread dies.
- Lifecycle (M6.2): processes are `NEW/READY/RUNNING/BLOCKED/EXITED`; zombies
  keep their pid and status until a parent `SYS_WAIT` reaps them, and orphans
  are reparented to pid 0 and reclaimed. Pids are never reused.
- Arguments/environment (M6.3): the initial user stack holds argc, argv[],
  envp[] and NUL-terminated strings; entry has RSP % 16 == 8. Limits: 8 args,
  8 env entries, 128 bytes/string, 1024 combined bytes. Validate counts,
  pointers, lengths and KEY=VALUE format before creating a process.
- User-space runtime (M6.4): `user/runtime` provides startup, syscall wrappers,
  strings, a bounded static heap, numeric conversion and a limited printf,
  linked statically into each app. Heap memory lives in the app's own address
  space; no kernel heap is reachable from user code.
- User shell (M6.5): `/SHELL.ELF` runs in ring 3 at boot; the kernel waits for
  it and falls back to its own shell on exit or failure. External commands are
  spawned with `SYS_SPAWN` and waited for with `SYS_WAIT`; fd 0 is blocking
  console input.
- IPC (M6.6): anonymous pipes live in the kernel with bounded buffers and
  endpoint reference counts; descriptors are typed (console/file/pipe) and
  blocking I/O uses the scheduler wait queues (atomic test-and-block). Shell
  pipelines connect ring-3 children through spawn-time stdin/stdout.
- Executables are loaded from the VFS (`process_spawn_path`): open, size
  bound (256 KiB), full read into a bounded kernel buffer, `elf_validate`,
  then the existing loader/process path; every failure path frees its buffer
  and rolls back pages.
- PMM and heap critical sections disable interrupts, so preemption cannot
  corrupt allocator state.
- Verified: 21/21 boot checks and 25/25 self-tests across ESP, ISO, 2 GiB,
  5 GiB, `-smp 2` and `-cpu max`. Details in `docs/scheduler.md`,
  `docs/processes.md` and `docs/user-mode.md`.

## Current implementation (M7.2.2: input events)

- IRQ handlers decode minimal information and push it into a bounded 64-entry
  ring; the consumer disables interrupts while popping (single-CPU atomicity).
- Overflow drops the newest event and increments a counter (documented).
- Ring 3 reads events through `SYS_INPUT` (non-blocking, validated buffer).
- Pointer redraw happens in a worker thread, never in the IRQ handler.

## Engineering responsibilities

- Define the task model: process, thread, address space, capabilities.
- Implement context switching (assembly) and the scheduler (C).
- Provide idle, sleep, wakeup, yield and preemption paths.
- Manage kernel stacks, TSS `rsp0`, per-CPU state and (later) `swapgs`.
- Define the syscall ABI and the user-mode transition.
- Save and restore FPU/SIMD state correctly (`fxsave`/`xsave`).
- Handle process creation, teardown, zombie reaping and resource limits.
- Provide fair CPU allocation, priorities and future SMP load balancing.

## When this skill activates

- Adding kernel threads, tasks or a scheduler.
- Implementing `syscall`, user mode, `fork`/`exec`, or a process API.
- Debugging hangs, deadlocks, lost wakeups, starvation or corrupt stacks.
- Changing timer/preemption behavior.
- Adding blocking primitives: wait queues, mutexes, semaphores, futexes.

## Required technical knowledge

- Task states: runnable, running, sleeping, blocked, stopped, zombie.
- PCB/TCB contents: saved registers, stack pointer, page table, FPU area,
  credentials, parent, children, signal state.
- Context switch mechanics: save callee-saved registers, switch stack, CR3,
  GS base, TSS `rsp0`, then restore.
- Preemption: from the timer IRQ, with the interrupted frame becoming the
  task's saved context; never switch while holding locks.
- Scheduler algorithms: round robin, MLFQ, priority, CFS/EEVDF; tradeoffs and
  latency targets.
- Syscall entry: `syscall`/`sysret` vs `int`, LSTAR/STAR/FMASK, `swapgs`,
  kernel stack selection, register marshalling.
- Synchronization: spinlocks, mutexes, condition variables, futex, priority
  inheritance, deadlock detection.
- FPU state ownership and lazy switching.
- SMP: per-CPU run queues, affinity, IPI reschedule, load balancing.

## Recommended workflow

1. Start with cooperative kernel threads and an explicit `yield()`.
2. Add the idle task and make `hlt` the only idle behavior.
3. Add timer-based preemption only after the cooperative path is stable.
4. Test with two threads that share a counter and print their IDs.
5. Add sleeping and wakeup with a tick-based timer wheel or wait queue.
6. Only then design user mode: address spaces, TSS, syscall ABI, ELF loader.
7. Keep every step bootable and covered by an integration test.

## Implementation standards

- Never call the scheduler while holding a spinlock, with interrupts disabled
  in an unknown state, or from an arbitrary IRQ context.
- Separate policy (which task) from mechanism (switch).
- Kernel stacks are fixed-size with guard pages; overflow is a panic.
- Always have an idle task per CPU.
- Preserve all ABI registers; validate the saved context before `iretq`.
- Clear or initialize FPU state for new tasks.
- Every blocking primitive needs a documented wakeup invariant.
- User pointers are never trusted: validate ranges and copy explicitly.
- Measure context-switch cost and scheduler latency; record numbers.

## Testing and verification

- Two-thread preemption test with an alternating output pattern.
- Sleep/wake test: thread A sleeps N ticks while B runs, then A resumes.
- Stress: many threads allocating and exiting; watch for stack and heap leaks.
- Lost-wakeup test with a producer blocked on a full queue.
- Priority inversion test once priorities exist.
- Deliberate stack overflow must hit the guard page and report cleanly.
- Soak test for hours under QEMU to detect slow corruption.

## Common engineering mistakes

- Switching stacks before saving all registers (or vice versa).
- Forgetting to save/restore FPU/SIMD state, or corrupting it across switches.
- Calling `schedule()` with interrupts disabled and never restoring them.
- Holding a lock across a context switch - the classic deadlock.
- Lost wakeups: checking the condition after deciding to sleep, without the
  same lock held.
- Using the timer IRQ to switch without treating the interrupted frame as the
  task's context.
- Forgetting `TSS.rsp0` updates when switching to user tasks.
- Reaping a zombie's address space before its parent reads the exit status.
- Missing `swapgs` symmetry on entry/exit.
- No idle task, so the CPU busy-loops.

## Security and performance considerations

- Process isolation depends on address-space switching and privilege levels;
  coordinate with `memory-management` and `os-security-engineering`.
- Validate syscall arguments, canonical addresses and capabilities.
- Enforce resource limits to prevent fork bombs and memory exhaustion.
- Context switch cost matters: avoid global locks and unnecessary TLB flushes.
- Prefer tickless idle and event-driven wakeups where possible.

## Integration with other ZenoxOS components

- `memory-management` - address spaces, kernel stacks, copy-on-write.
- `interrupt-management` - timer preemption, IPIs, syscall vector.
- `x86-64-assembly` - switch routine, TSS, syscall entry.
- `os-security-engineering` - privilege boundaries and sandboxing.
- `app-compatibility-engineering` - process ABI expected by runtimes.
- `low-resource-optimization` - scheduler overhead and idle behavior.

## Documentation requirements

- State machine diagram and scheduler policy document.
- Syscall ABI reference (number, arguments, return values, errors).
- Concurrency rules: which functions may sleep, lock ordering, IRQ context.
- Measured context-switch and wakeup latency in `docs/`.
