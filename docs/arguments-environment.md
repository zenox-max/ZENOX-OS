# ZenoxOS Arguments and Environment

Status: M6.3. Implemented in `src/process.c` (`process_setup_args`,
`process_spawn_path_args`) and `user/start.h`.

## Initial stack ABI

At process entry, `RSP` points at the initial stack block and `RSP % 16 == 8`
(the C call convention used by ZenoxOS `_start` functions):

```
RSP -> argc                 (8 bytes, always present)
       argv[0] .. argv[argc-1], NULL
       envp[0] .. envp[envc-1], NULL
       argument strings (NUL terminated)
       environment strings (NUL terminated)
       ... free stack space ...
```

`argv[0]` is conventionally the executable path. `envp` is always a valid
array (a lone NULL for an empty environment). Every pointer references a
mapped, user-writable page of the process's own stack; the kernel writes the
block through the process page tables, never assuming a shared address space.

## Limits

| Constant | Value | Meaning |
|---|---|---|
| `PROCESS_ARG_MAX` | 8 | argv entries, including argv[0] |
| `PROCESS_ENV_MAX` | 8 | environment entries |
| `PROCESS_ARG_STR_MAX` | 128 | bytes per string, including the NUL |
| `PROCESS_ARGS_BYTES_MAX` | 1024 | combined string bytes (args + env, NULs included) |
| `USER_STACK_PAGES` | 8 | 32 KiB user stack; the block must fit |

Out-of-limit input returns `VFS_EINVAL` before any process is created: more
than 8 arguments or variables, a string of 128+ characters, a combined size
over 1024 bytes, a NULL string, or a block larger than the user stack.

## Environment format

Entries are `KEY=VALUE`:

- the key is non-empty and starts with `[A-Za-z_]`, followed by
  `[A-Za-z0-9_.-]`;
- the value may be empty (`EMPTY=`);
- a missing `=`, an empty key or an invalid character is rejected with
  `VFS_EINVAL`.

The environment is copied onto the process stack, so it lives exactly as long
as the process. There is no global mutable environment in the kernel: the
shell passes a fixed list (`OS=ZenoxOS`, `ARCH=x86_64`) to children; there is
no `export`, no inheritance store and no per-process environment mutation yet.
An explicitly supplied environment replaces the list entirely.

## Startup helper

`user/start.h` provides `ZX_START_ENTRY`, a reusable naked entry point that
reads argc/argv/envp from the stack, aligns the stack and calls
`main(argc, argv, envp)`; `main`'s return value becomes the exit status. It is
used by `user/args.c` (`/ARGS.ELF`). `hello.elf` keeps its private register
ABI (mode/probe/aux) for kernel tests; that is a test image, not the process
ABI.

## Shell integration

`run <elf-path> [args...]` builds the child argv from the shell's own
tokenizer: whitespace separates arguments and double quotes group them
(`run /ARGS.ELF "two words"`). There are no escapes, single quotes,
variables, pipes or redirection. `run` mounts the root filesystem first if
needed (shared with `init`).

## Validation and errors

`process_validate_args()` is called by `process_spawn_path_args()` before the
executable is read and again by `process_setup_args()`. Errors: `VFS_EINVAL`
for invalid counts, pointers, lengths, environment entries or combined size;
`VFS_EIO` if writing the block into the stack fails; plus the existing
`VFS_ENOENT`/`VFS_ENOEXEC`/`VFS_ENOMEM` from loading.

## Testing

`arguments + environment` self-test:

- limits: 9 args / 9 env vars rejected, 128-char string rejected, 127-char
  string accepted, exactly 1024 combined bytes accepted and 1027 rejected,
  NULL string rejected, malformed `KEY=VALUE` forms rejected, `EMPTY=`
  accepted;
- stack layout inspected by the kernel: `RSP % 16 == 8`, argc, argv/envp
  terminators, and exact strings;
- end to end in ring 3 via `/ARGS.ELF`: no args/empty env, three args with
  spaces plus two env vars, empty argument string, argument with a space;
- repeated execution returns to the same free-page count;
- the boot harness also runs `run /ARGS.ELF alpha beta` and a quoted form and
  checks the program echoes them.

All six boot configurations pass (26 boot checks, 47 kernel self-tests).

## Known limitations

- No `execve`-style per-call environment beyond the fixed shell list, no
  `getenv`/`setenv` API, no environment inheritance across user-spawned
  processes (there is no user spawn syscall yet).
- Arguments are ASCII strings up to the documented limits; no pointers or
  handles can be passed.
- The stack is fixed at 32 KiB.
- The shell parser is minimal (double quotes only).
- Single CPU only; no SMP.
