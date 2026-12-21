# ZenoxOS System Calls

Status: M4 Stage 4. Kernel-side infrastructure and six calls are implemented
and tested. Ring-3 callers arrive in Stage 5.

## ABI v1

| Item | Convention |
|---|---|
| Instruction | `SYSCALL` |
| Number | `RAX` |
| Arguments | `RDI, RSI, RDX, R10, R8, R9` (1..6) |
| Return | `RAX` = result >= 0 or negative error `ZX_ERR(errno)` |
| Preserved | `RBX, RBP, R12, R13, R14, R15` |
| Clobbered | `RAX, RCX, R11` (SYSCALL), `RDI, RSI, RDX, R8, R9, R10` |

The ABI version is 1 and is reported by `SYS_INFO(SYSINFO_ABI_VERSION)`. Call
numbers are stable and never reused; a removed call's number stays reserved.
New calls get new numbers. Registered names are available through
`syscall_name()` for diagnostics.

## Calls

| Nr | Name | Arguments | Returns |
|---|---|---|---|
| 0 | `getpid` | - | current process id |
| 1 | `exit` | status | terminates the calling thread; `-EPERM` from the shell thread |
| 2 | `write` | fd, buf, len | bytes written, `-EBADF`, `-EINVAL`, `-EFAULT` |
| 3 | `info` | field | field value or `-EINVAL` |
| 4 | `yield` | - | 0 |
| 5 | `sleep` | ticks | 0, or `-EINVAL` for 0 or more than 360000 |

`write` supports console descriptors and file/pipe descriptors, len <= 4096. `read` supports fd 0 (blocking
console input) and open files. `spawn` reads a NULL-terminated argv/envp array
of user pointers (8 args, 8 env entries, 128 bytes per string, 1024 combined)
and returns the child pid; `proclist` copies up to `max` entries of
`{pid, parent, state, name[16]}`. `info` fields: ABI version,
kernel version, total/free memory pages, CPU count (1, only the BSP runs),
tick rate, uptime ticks, page size.

## Dispatcher

`syscall_dispatch(nr, a1..a6)` looks up a 256-entry table. Unknown numbers and
holes return `-ENOSYS`. Calls register with `syscall_register(nr, name, fn)`;
duplicate registration is rejected. Versioning is by number stability plus the
ABI-version info field.

## User pointer validation (`src/uaccess.c`)

A pointer is accepted only when **all** of the following hold:

1. The range `[ptr, ptr + len)` does not overflow and lies entirely inside the
   user window (`64 TiB .. 65 TiB`).
2. Every page of the range is present in the address space that is active
   **right now** (`CR3`), and has `U/S = 1`.
3. For write-to-user buffers, every page is writable.

Being inside the window is never sufficient. Kernel addresses are rejected
because they are outside the window; unmapped pages inside the window are
rejected by the page-table walk.

`copy_from_user`/`copy_to_user` copy page by page, re-validating each chunk.
With one thread per address space this is race-free in practice; a concurrent
unmap could still invalidate a page between validation and access, which is
documented as a Stage 5 item (it requires a per-process lock or a
fault-fixup copy).

## Security properties

- Kernel structures are never exposed to user-controlled pointers: arguments
  are copied into kernel buffers with explicit bounds.
- Invalid numbers, bad descriptors, oversized lengths, kernel pointers,
  unmapped pages and ranges crossing the window end are all rejected.
- The SYSRET return validates RIP/RSP against the user window and sanitizes
  RFLAGS; invalid contexts halt instead of returning.

## Testing

The `system calls + user pointers` self-test covers: getpid, info (valid and
invalid field), yield, sleep (valid, invalid), `exit` refused for the shell,
a real SYSCALL round trip with callee-saved register preservation, the
return-safety predicate, and inside a private process address space: a valid
user write, kernel pointer, unmapped page, window-crossing range, bad fd, and
a full SYSCALL path writing from the user buffer. `SYS_EXIT` from a worker
thread records its status. All boot configurations pass.

`syscall fuzzing` (M4 Stage 6) adds unknown/boundary numbers, bad descriptors,
zero/oversized lengths, kernel pointers, unmapped pages, overflowed ranges,
invalid info fields and repeated exit attempts, both from the kernel and from
ring 3; nothing was allocated and no other process was affected. See
`docs/stage6-verification.md`.

## Ring 3 callers (Stage 5)

User processes execute the embedded static ELF and reach the kernel with
`SYSCALL`. The entry switches to the thread's kernel stack, and the return
validates RIP/RSP and uses the 64-bit `SYSRET` form. `docs/user-mode.md`
describes the transition, the selectors and the failure rules.

`SYS_EXIT` from a user process records its status in the PCB and the exit
record table and terminates the thread. A ring-3 fault is equivalent to a
controlled termination: the kernel records `0x8000000000000000 | vector`,
prints a diagnostic and kills the process instead of panicking.

## File calls (M5 stage 3)

| Nr | Name | Arguments | Returns |
|---|---|---|---|
| 6 | `open` | path, flags, mode | fd (>= 3), or error |
| 7 | `read` | fd, buf, len | bytes read (0 at EOF) |
| 8 | `close` | fd | 0 |
| 9 | `stat` | path, zx_stat_t * | 0 |
| 10 | `seek` | fd, offset, whence | new position |
| 11 | `getdents` | fd, buf, len | bytes written |
| 12 | `mkdir` | path, mode | 0 |
| 13 | `unlink` | path | 0 |
| 14 | `rmdir` | path | 0 |
| 15 | `rename` | src_path, dst_path | 0 |
| 16 | `truncate` | path, size | 0 |
| 17 | `wait` | pid, status_ptr | child pid |
| 18 | `spawn` | path, argv, envp | child pid |
| 19 | `proclist` | zx_procinfo_t *, max | entry count |
| 20 | `pipe` | int fds[2] | 0 |
| 21 | `dup2` | oldfd, newfd | newfd |
| 22 | `input` | zx_input_event_t *, max | event count (0 = empty) |
| 23 | `shm` | op, arg, zx_shm_result_t * | handle (0 for unmap) |
| 24 | `display` | op, out/arg, arg | 0 |

`SYS_WRITE` (2) serves fd 1 (console) and open file descriptors.

Open flags: `0` read-only, `1` write-only, `2` read/write, `0x40` create,
`0x200` truncate. Any other bit is rejected with `-EINVAL`.

Userspace structures (stable ABI):

```c
typedef struct { uint64_t size, ino; uint32_t mode, pad; } zx_stat_t;
typedef struct { uint64_t ino; uint32_t mode, name_len; char name[56]; } zx_dirent_t;
```

`seek` origins: 0 = start, 1 = current, 2 = end. The target must be within
`[0, size]`; overflow is rejected.

Error codes: `EPERM, ENOENT, EIO, EBADF, ENOMEM, EBUSY, ENOTDIR, EEXIST, EXDEV, EMFILE,
ENOSPC, EINVAL, EFAULT, ENOSYS, ENOTEMPTY, ECHILD`.

Descriptors: 0-2 are reserved standard streams (only 1 is backed), files are
allocated from 3 upward in a per-process table of `FD_MAX = 16` entries, reusing
the lowest free slot. Each descriptor owns one reference to a VFS file; the
opening reference is released once the descriptor owns it. All descriptors are
closed when the process is destroyed.

## Shared memory and display (M7.3.1)

`shm(op, arg, out)` with `op` in `CREATE(0)`, `MAP(1)`, `UNMAP(2)`, `INFO(3)`:

```c
typedef struct { uint64_t handle, address, size, refs; } zx_shm_result_t; /* 32 B */
```

`CREATE` takes a size in `arg` (1 byte..8 MiB) and returns a non-zero
capability handle; `MAP` maps an existing handle (idempotent); `UNMAP` removes
the caller's mapping; `INFO` reports size and reference count. Mappings are
writable user pages (`U/S=1`, `NX`) at 64 TiB + 1 GiB. Errors: `EINVAL`,
`ENOMEM`, `EBADF`, `EMFILE`, `EFAULT`. Details: `docs/shared-memory-display.md`.

`display(op, out, arg)` with `op` in `INFO(0)`, `ACQUIRE(1)`, `RELEASE(2)`,
`PRESENT(3)`:

```c
typedef struct { uint32_t width, height, pitch, bpp, format,
                 red_mask, green_mask, blue_mask, owned; } zx_display_info_t; /* 36 B */
typedef struct { uint64_t address; int32_t x, y, w, h;
                 uint32_t pitch, format; } zx_display_blit_t;                    /* 32 B */
```

Exclusive ownership (`ACQUIRE`/`RELEASE`, `-EBUSY` when a live process owns
it); `PRESENT` requires ownership (`-EPERM` otherwise), a rectangle fully
inside the display, a matching format and `pitch >= w*4` (`-EINVAL`
otherwise). The kernel copies from the validated user buffer row by row.

## Known limitations

- No file descriptor table (fd 1 is the console by convention).
- No blocking I/O, signals, restart semantics or process-wide exit status.
- Validation assumes the address space is not concurrently modified.
