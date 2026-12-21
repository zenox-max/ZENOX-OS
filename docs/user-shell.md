# ZenoxOS Ring-3 User Shell

Status: M6.5. Application: `user/shell.c` (`/SHELL.ELF`). Kernel support:
`src/console_input.c`, `src/rootfs.c`, `SYS_SPAWN` / `SYS_PROCLIST`.

## Architecture

- `/SHELL.ELF` is a normal static ELF64 application built with the user
  runtime (zxlib). It runs entirely in ring 3 and owns no hardware or
  filesystem internals: every operation goes through the ZX system-call ABI.
- It is launched at boot by the kernel and started as a ring-3 process; the
  kernel thread waits for it (`process_wait`), so the ring-3 shell owns the
  console while it runs.
- The **kernel shell remains available**: when the user shell exits (or
  crashes), the kernel shell starts on the same console. If the root
  filesystem cannot be mounted or `/SHELL.ELF` cannot be loaded, the kernel
  shell starts immediately - the system is never unrecoverable.

## Command list

| Command | Behavior |
|---|---|
| `pwd` | prints the current directory |
| `cd [dir]` | changes the current directory (validated with `stat`) |
| `ls [dir]` | lists entries (`/` suffix for directories) |
| `cat <file>` | writes file contents to the console |
| `mkdir <dir>` | creates a directory |
| `touch <file>` | creates an empty file / opens it without truncating |
| `rm <file>` | deletes a file |
| `rmdir <dir>` | removes an empty directory |
| `mv <old> <new>` | renames or moves |
| `stat <path>` | prints type, size and inode |
| `clear` | scrolls the console (40 newlines; no terminal control API exists) |
| `echo [args...]` | prints the arguments |
| `help` | lists built-ins |
| `exit` | leaves the user shell, returning to the kernel shell |
| `ps` | lists processes (pid, parent, state, name) via `SYS_PROCLIST` |
| `whoami` | prints the process id (single-user system, no accounts) |
| `uname` | kernel version, ABI, CPU count, tick rate, page size |

Anything else is treated as an executable:

- Lookup policy: an absolute path (`/HELLO.ELF`) is used as-is; otherwise the
  current directory is prefixed (`HELLO.ELF` -> `<cwd>/HELLO.ELF`). No `PATH`
  search, no `.ELF` suffix guessing.
- The shell resolves the path, spawns a child (`SYS_SPAWN`) and waits
  (`SYS_WAIT`), so commands run as separate processes.
- Exit statuses are reported: a normal non-zero status as
  `[name: exit status N]`, a fault as `[name: terminated by fault, status 0x...]`.
- A missing or invalid executable prints `cannot execute` and the shell stays
  alive.

## Input implementation

`SYS_READ` on fd 0 is a blocking console read (`console_input_read`):
keyboard/serial events are drained into a small kernel buffer, and while none
is available the kernel re-enables interrupts and executes `hlt` (so the timer
keeps running and the thread can be preempted). The shell performs its own
line editing: echo, backspace (`\b \b`), Enter, 200-character limit. There is
no terminal control interface (no raw mode, no ANSI handling); the kernel
console renders plain characters and `\n`, `\b`, `\t`.

## Tokenization

Whitespace separates arguments; double quotes group (`echo "two words"`).
There is no escaping, no single quotes, no variable expansion, no redirection
and no pipes.

## Pipelines

`command1 | command2 [| ...]` (up to four stages, external executables only)
connects each stage's stdout to the next stage's stdin through anonymous
pipes. The shell closes its copies immediately, waits for every child and
reports non-zero statuses; a stage that cannot execute closes the remaining
ends so other stages see EOF instead of hanging. `|` is only special outside
double quotes, and the whole pipeline is syntax-checked before anything runs.

## Process integration

- Built-ins run inside the shell process.
- External commands are children of the shell (the kernel sets
  `parent_pid`), waited for synchronously; exit statuses and faults are
  reported.
- No process groups, job control, background jobs or asynchronous
  cancellation.
- Child descriptors are not inherited (a child gets its own empty table; fd 1
  is the console by convention).

## Boot integration and recovery

1. The kernel mounts the development root filesystem (`src/rootfs.c`) and
   spawns `/SHELL.ELF`.
2. The kernel waits for it. While it runs, the ring-3 shell reads the console.
3. On `exit`, crash or a failed load, control returns to the kernel shell.
4. The user shell is launched again only on the next boot.

## Testing

The boot harness drives the real shell over the serial console in every
configuration: boot start, `echo hello world`, `pwd`, `ls`, `cat`,
`echo "two words"`, an unknown command, `/HELLO.ELF` execution, `ps`, `uname`,
`mkdir`/`ls`/`rmdir`, `stat`, and `exit` back to the kernel shell (13 checks).
`libtest`, `init`, `args` and the kernel suites continue to pass.

## Known limitations

- No pipes, redirection, scripting, job control, history or tab completion.
- No `PATH`; no globbing; no escaping.
- `clear` scrolls rather than clearing (no terminal control).
- The shell is single-threaded and blocks while a child runs.
- Child processes cannot inherit descriptors or the environment beyond the
  passed `envp`.
