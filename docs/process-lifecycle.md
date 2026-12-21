# ZenoxOS Process Lifecycle

Status: M6.2. Implemented in `src/process.c/.h`, `src/thread.c` (reaper) and
`src/syscall.c` (`SYS_WAIT`).

## States and transitions

| State | Meaning |
|---|---|
| `PROCESS_UNUSED` | free slot |
| `PROCESS_NEW` | PCB allocated (address space exists), no thread yet |
| `PROCESS_READY` | spawn succeeded, thread runnable |
| `PROCESS_RUNNING` | this process's address space is active |
| `PROCESS_BLOCKED` | its thread is blocked (e.g. waiting for a child) |
| `PROCESS_EXITED` | terminated; zombie keeps pid/status until waited or orphaned |

Valid transitions: `UNUSED -> NEW -> READY -> RUNNING <-> READY`,
`RUNNING -> BLOCKED -> RUNNING`, `RUNNING -> EXITED`, `EXITED -> UNUSED`
(reaped). Anything else is rejected by the functions that own the state
(`process_enter` refuses `EXITED`/`UNUSED`, `process_exit` refuses `BLOCKED`,
`process_reap` refuses already reaped entries).

`REAPED` is not a stored state: reaping is the transition back to
`PROCESS_UNUSED`.

## PIDs, parents and children

- PIDs are monotonic and never reused; a zombie keeps its pid until reaped, so
  stale references cannot hit a recycled pid.
- `process_create()` records `parent_pid = process_current()->pid` (the kernel
  process, pid 0, for kernel-spawned work).
- When a process is cleared, its children are reparented to pid 0; orphan
  zombies are reclaimed immediately and live orphans are auto-reaped on exit.
- Process-table exhaustion (8 slots) is reported as a spawn failure, never a
  crash.

## Termination

- `SYS_EXIT(status)` from a user thread: records the status, marks the process
  `EXITED`, wakes waiters, then `thread_exit()`.
- A ring-3 fault: the kernel records `0x8000000000000000 | vector` as the
  status and terminates the process the same way.
- `process_exit(pcb)` is a kernel-level immediate destroy used by tests and
  spawn failures; it refuses the kernel process and any `BLOCKED` process.
- Asynchronous termination of a live process is not supported (there is no safe
  cancellation point); `SYS_EXIT` and faults are the termination paths. This
  is a documented limitation, not a claimed feature.

## Wait and exit status

`SYS_WAIT(pid, status_ptr)` (`SYS_WAIT = 17`):

- `pid` is a child pid or `~0` for any child.
- If the child has exited, its status is copied to the user pointer and the
  child's slot is reaped; the child pid is returned.
- If it is still running, the parent blocks on the child's wait queue (atomic
  test-and-block with interrupts disabled) until the child exits and the
  scheduler has released its resources.
- Errors: `-ECHILD` (no such child), `-EINVAL` (bad pid, e.g. self or <= 0),
  `-EFAULT` (status pointer not a writable user range).
- A reaped process cannot be waited on again: the slot is gone and the pid is
  never reused, so the next wait returns `-ECHILD`.
- `status_ptr` may be 0 to discard the status.

## Resource ownership

| Resource | Owner | Released at |
|---|---|---|
| Address space / page tables | process | scheduler reaper after the thread switched away (`process_reap`) |
| Kernel stack, TCB | thread table | `thread_reap` (same pass) |
| File descriptors / VFS references | process fd table | `fd_close_all` during reap or destroy |
| PCB / pid / exit status | process (zombie) | parent's `SYS_WAIT`, or auto-reap when orphaned |
| Wait queue entries | child PCB | child exit wakes them |
| User data pages | address space | address-space destruction |

## Concurrency assumptions

Single CPU only (secondary processors are parked). All lifecycle state changes
run with interrupts disabled; a parent blocks with the same atomic
test-and-block pattern as mutexes, so a wakeup cannot be lost. There is no SMP
locking and no claim of SMP safety.

## Invariants

1. An address space is destroyed only when it is not the active CR3 and no live
   thread references it.
2. An exit status is recorded exactly once.
3. A blocked parent is never destroyed by another context.
4. A zombie keeps its pid and status until waited for or orphaned.
5. Every spawned process is eventually reaped by its parent or by the orphan
   path.

## Testing

`process lifecycle + wait` self-test: parent/child creation, blocking wait,
wait after exit, wait-any over multiple children, fault-marked status, invalid
and non-child waits, `SYS_WAIT` through the dispatcher with a user status page,
10 repeated cycles, parent exit with a live child (orphan reclamation), table
exhaustion, and a zero-leak check (process count, heap live objects, open VFS
files).

## Known limitations

- No asynchronous kill of a running process.
- No signals, process groups, sessions or job control.
- No wait timeouts or `WNOHANG`-style polling.
- One thread per process; exit destroys the whole process.
- At most 8 process slots (zombies occupy slots until waited for).
- The status word is opaque (an exit code or a fault marker).
