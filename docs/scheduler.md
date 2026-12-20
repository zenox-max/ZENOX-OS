# ZenoxOS Scheduler and Kernel Threads

Status: M4 Stages 1-2 complete. Preemptive round-robin kernel threads on one
CPU in ring 0. No processes, user mode or syscalls yet (Stages 3-5, awaiting
authorization).

## Model

- Kernel threads share one address space and run in ring 0.
- `THREAD_MAX` = 16 threads, 32 KiB stack + 4 KiB guard page each.
- The main thread runs on the boot stack (64 KiB + guard page) and becomes
  the shell thread. An idle thread is the fallback when nothing is runnable.
- Secondary CPUs are parked; exactly one CPU executes threads.

`thread_t` (in `src/thread.h`) holds the id, name, state, saved RSP, stack
bounds, entry function, argument, wake tick, switch count and queue links.

## Thread states

```
UNUSED --create--> READY --dispatch--> RUNNING --preempt--> READY
                     ^                   |  |
                     |                   |  +--sleep------> SLEEPING --tick--> READY
                     |                   |  +--wait-----> BLOCKED --wake--> READY
                     |                   v
                     +----------------- (exit) DEAD --> reaped
```

- `READY`: on the run queue.
- `RUNNING`: the current thread.
- `SLEEPING`: on the sleep list until `wake_tick`.
- `BLOCKED`: on a wait queue.
- `DEAD`: exited; its stack is freed by the next thread that resumes.

## Stacks and guard pages

- Stack memory comes from the PMM as one contiguous run: one guard page plus
  8 stack pages, identity-mapped read/write/non-executable.
- The guard page is unmapped from the page tables. It is registered in the
  fault guard registry with the thread name, so a fault there is reported as
  "guard page hit (<name>) - stack overflow likely".
- On reap the guard page is re-mapped, unregistered, and the whole run is
  returned to the PMM.
- The main thread's guard is the boot-stack guard, registered as "main stack".

## Context switching (`src/arch/thread.asm`)

`thread_switch(uint64_t *from_rsp, uint64_t *to_rsp)`:

1. Pushes the Windows x64 callee-saved registers: RBP, RBX, RDI, RSI, R12-R15.
2. Stores RSP into `from`, loads RSP from `to`.
3. Pops the same registers and `ret`s into the target context.

A new thread's initial stack is laid out so that the restore path ends in
`thread_bootstrap`, which enables interrupts, moves the argument into RCX and
calls the entry function (R12), then `thread_exit()` if it returns.

Interrupt state is managed by callers, not by the switch: `schedule()` always
runs with interrupts disabled and returns with them disabled. Cooperatively
yielded threads restore their flags in `thread_yield()`; preempted threads
return through the interrupt path; new threads enable interrupts in the
bootstrap.

## Scheduler

- FIFO ready queue (doubly linked), O(1) push/pop.
- `schedule()` picks the next ready thread (or idle), marks it running,
  re-queues the previous thread if it is still ready, switches, and reaps dead
  threads after the switch.
- Round-robin, no priorities. Slice = 5 timer ticks (50 ms).

## Preemption

- The APIC timer (100 Hz) drives `sched_tick()`.
- `sched_tick()` wakes sleepers, decrements the slice and, when the slice
  expires (or the idle thread is running and something woke), sets
  `need_resched`.
- The actual context switch happens in `sched_post_irq()`, a **post-EOI hook**
  run by the interrupt dispatcher after the APIC/PIC has been acknowledged.
  This ordering is mandatory: switching before EOI would leave the timer
  vector in service and block all further interrupts.

## Sleep

`thread_sleep(ticks)` puts the current thread on the sleep list with
`wake_tick = now + ticks`. Each timer tick wakes expired sleepers into the
ready queue. A sleeping thread resumes in `thread_sleep` with interrupts still
disabled and restores them.

## Wait queues and lost wakeups

- `wait_queue_wait()` is the blocking half of an atomic test-and-block: the
  caller holds an interrupt-disabled critical section, so a waker cannot run
  between the condition check and the enqueue.
- `wait_queue_wake_one/all()` are safe in IRQ or thread context; they move
  threads to the ready queue under an interrupt-disabled section.
- This discipline is what prevents lost wakeups; the self-test performs 100
  producer/consumer wakeups and verifies all are consumed.

## Mutexes

`mutex_lock()` acquires under an interrupt-disabled section, blocks on the
mutex's wait queue while owned, and re-checks after each wakeup (no barging
assumption). `mutex_unlock()` clears the owner and wakes one waiter. Mutexes
may sleep and must never be used in interrupt context. The self-test runs two
threads doing 300 guarded increments each and verifies exactly 600.

## Concurrency safety

- PMM and kernel heap are now interrupt-safe (their critical sections disable
  interrupts), so a thread can be preempted between any two instructions without
  corrupting allocator state.
- Thread creation/reaping and page-table mutation run with interrupts disabled.
- The console is **not** reentrant: output from two threads can interleave
  mid-line. Workers in the test suite do not print. A console lock is future
  work.
- SMP is not enabled, so no cross-CPU races exist yet.

## Tests (self-test suite)

- Cooperative workers: two threads, 10 iterations, context switches counted.
- Guard page: a live thread's guard faults and is attributed to its owner.
- Preemptive round-robin: two CPU-bound threads that never yield both make
  progress through timer preemption.
- Sleep and wake: `thread_sleep(5)` returns in 5-8 ticks.
- Mutex: 2 x 300 guarded increments -> 600.
- Wait queue: 100 wakeups, none lost.

Plus the full boot matrix (ESP, ISO, 2 GiB, 5 GiB, SMP 2, `-cpu max`): all
20 boot checks and 20 self-tests pass.

## Known limitations

- No priorities, fairness accounting or CPU affinity.
- No per-thread FPU/SIMD state (the kernel is built without SSE; user mode
  will need `xsave` state per thread).
- Wait queues have no timeouts and no condition variables yet.
- Console output is not serialized between threads.
- Threads cannot be joined explicitly; tests synchronize with counters.
- Preemption relies on a single timer source and a single CPU.
- The idle thread is not queued; it is selected only when nothing else is ready.
