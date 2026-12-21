# ZenoxOS IPC: Anonymous Pipes

Status: M6.6. Implemented in `src/pipe.c/.h`, `src/fd.c`, `src/syscall.c` and
used by the ring-3 shell pipelines (`user/shell.c`).

## Architecture

A pipe is a kernel object with a bounded ring buffer and two independent
endpoint reference counts:

```c
struct pipe {
    bool used;
    uint32_t read_refs, write_refs;   /* owned by descriptors */
    uint32_t read_pos, write_pos, count;
    uint8_t buffer[PIPE_BUFFER_SIZE]; /* 4096 bytes */
    wait_queue_t readers, writers;
};
```

- **Buffer**: `PIPE_BUFFER_SIZE` = 4096 bytes, statically allocated in a pool
  of `PIPE_MAX` = 8 pipes (32 KiB total, no dynamic allocation).
- **References**: every descriptor referring to an endpoint owns exactly one
  reference; `dup2` adds one and closing drops one. When both counts reach
  zero the pipe returns to the pool. The pipe is never freed while a
  descriptor (or a dup) still refers to it.
- **Ownership**: descriptors own endpoints; processes own descriptors; the fd
  table releases everything on process teardown.

## Blocking semantics

`pipe_read` / `pipe_write` run with interrupts disabled and use the scheduler
wait queues with the atomic test-and-block pattern (the condition is checked
and the waiter enqueued before any wakeup can be lost). No busy waiting.

- A read on an empty pipe blocks while at least one write endpoint is open.
- A read returns 0 bytes (EOF) when all write endpoints are closed.
- A write blocks while the buffer is full and a reader exists.
- A write to a pipe with no read endpoints returns `-EPIPE` (no `SIGPIPE`
  exists in ZenoxOS); a partially written buffer returns the short count.
- Closing an endpoint wakes the opposite side.

## Descriptor integration

`fd_entry_t` is now typed:

| Kind | Object | Notes |
|---|---|---|
| `FD_KIND_CONSOLE` | - | fds 0-2 at startup; read = console input, write = console |
| `FD_KIND_FILE` | `vfs_file_t *` | unchanged VFS semantics |
| `FD_KIND_PIPE_R` | `pipe_t *` | read end |
| `FD_KIND_PIPE_W` | `pipe_t *` | write end |

`dup2(oldfd, newfd)` replaces `newfd` (closing it first), copies the entry and
takes an additional reference. `fd_copy_from` does the same across processes
and is used for spawn-time stdio. `read`/`write` dispatch on the entry kind;
`close` releases the reference for the kind. `fd_close_all` releases every
descriptor (including 0-2) and restores the console entries.

## System calls

| Nr | Name | Arguments | Returns |
|---|---|---|---|
| 20 | `pipe` | int fds[2] | 0 (fds written) |
| 21 | `dup2` | oldfd, newfd | newfd |

`spawn` (18) gained two optional arguments: `stdin_fd` and `stdout_fd`
(`-1` keeps the console). The child receives its own references to those
descriptors, which is how pipeline stages get their ends.

All existing syscall numbers are unchanged.

## Shell pipelines

`command1 | command2 | ...` (up to 4 stages):

- `|` is split only outside double quotes; every stage is tokenized and the
  whole pipeline is syntax-checked before anything is spawned.
- Each stage must be an external executable (built-ins are rejected).
- For every adjacent pair a pipe is created; stage *i* is spawned with
  stdin = the previous read end (console for the first) and stdout = the next
  write end (console for the last).
- The parent closes its copies immediately after each spawn so EOF propagates
  when a stage exits; it waits for every child afterwards.
- A failed stage reports `cannot execute`, closes the remaining ends, and the
  other stages see EOF/EPIPE instead of deadlocking.
- Exit statuses of stages are reported.

## Testing

- Kernel suite `pipes + IPC` (passes): basic write/read, EOF, broken pipe,
  blocking reader (woken by a write), full-buffer blocking writer (woken by a
  read), `dup2` reference accounting, and a ring-3 child writing into a pipe
  whose output is verified and terminated by EOF after the child exits.
- Ring-3 `libtest` (passes): `pipe`, `read`/`write`, EOF, `dup2` to fd 7,
  broken pipe, invalid arguments.
- Interactive shell harness (passes in all six configurations):
  `ARGS.ELF p1 | CAT.ELF`, a three-stage pipeline, trailing/leading `|`
  syntax errors, a missing executable in a pipeline, and the stage limit;
  afterwards `ps` shows no leftover children.

## Post-implementation audit (M6.6.1)

| Edge case | Result |
|---|---|
| `dup2(fd, fd)` | already correct: returns `fd`, closes/replaces nothing, leaves reference counts unchanged (now explicitly tested) |
| `dup2` invalid/wide descriptors | fixed: fd arguments are checked against `FD_MAX` before narrowing, so `dup2(0x100000003, ...)` returns `EBADF` instead of acting on fd 3 |
| `SYS_PIPE` read-fd allocation failure | fixed: the pipe object was leaked; it is now abandoned when no descriptor references it |
| `SYS_PIPE` write-fd failure | correct: closing the read descriptor releases the object |
| `SYS_PIPE` copy-out failure | correct: both descriptors are closed and the object is released |
| Reader closed while writers block | correct: writers wake and return `EPIPE` |
| Writer closed while readers block | correct: readers wake, drain buffered data, then get EOF |
| Spawn stdio inheritance | correct: `fd_copy_from` adds references; process destruction releases them |
| Pool reuse | verified: eight pipes can be created, exhausted, released and created again |

The audit added kernel checks (same-fd `dup2`, pool baseline) and ring-3
checks (`dup2(fd, fd)`, wide-fd rejection, repeated `SYS_PIPE` failures against
a full descriptor table followed by eight successful create/close rounds).

## Known limitations

- Anonymous pipes only: no named pipes, sockets, shared memory or message
  queues.
- 8 pipes system-wide, 4096-byte buffer each, no non-blocking mode, no
  `poll`/`select`.
- A process blocked in a pipe cannot be cancelled (no asynchronous
  termination).
- Only stdin/stdout are inherited at spawn; other descriptors are not
  inherited.
- Pipelines are limited to four stages of external commands; no redirection
  or background jobs.
- Single CPU; the wait-queue discipline assumes one processor.
