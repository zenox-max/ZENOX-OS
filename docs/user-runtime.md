# ZenoxOS User-Space Runtime (zxlib)

Status: M6.4. Sources: `user/zx.h`, `user/zxlib.h`, `user/start.h`,
`user/runtime/*.c`. Linked statically into every application.

## Layout

```
user/
  zx.h                 system-call ABI (numbers, errno, stat/dirent, wrappers)
  zxlib.h              library API (strings, heap, numeric, printf, main)
  start.h              entry contract: RSP -> argc/argv/envp, RSP % 16 == 8
  runtime/
    crt.c              _start: parse stack, align, call main, exit(main())
    syscall.c          validated wrappers over the ZX ABI
    string.c           strlen/strcmp/.../memcpy/memmove/memset
    malloc.c           bounded heap (malloc/calloc/realloc/free)
    stdlib.c           itoa/utoa/strtol/atoi
    printf.c           printf/snprintf/vsnprintf/puts/putchar
  init.c, args.c, libtest.c   applications using the runtime
  hello.c              kernel test image (private register ABI, no runtime)
```

## Startup contract

The kernel enters `_start` with `RSP` pointing at the initial stack block:

```
argc, argv[0..argc-1], NULL, envp[0..envc-1], NULL, strings
```

`crt.c` uses `ZX_START_ENTRY` (`start.h`) to read the block, align the stack
and call `main(argc, argv, envp)`; the return value becomes the exit status
(`SYS_EXIT`). Applications only provide `main`.

## System-call wrappers (`zx.h`, `syscall.c`)

Wrappers exist for `getpid`, `exit`, `write`, `read`, `open`, `close`, `stat`,
`seek`, `getdents`, `yield`, `sleep`, `wait`, `mkdir`, `unlink`, `rmdir`,
`rename`, `truncate`. All keep the ZX ABI (numbers unchanged): negative return
values are `-ZX_E*` error codes. Wrappers reject obviously invalid arguments
(NULL paths or buffers, negative descriptors, bad seek origins, zero sleep)
before invoking the kernel. The raw call declares every argument register as
clobbered, matching the kernel's ABI.

## String and memory routines

`strlen, strcmp, strncmp, strcpy, strncpy, strcat, strchr, memcmp, memcpy,
memmove, memset` - standard semantics, including overlapping `memmove`. They
also satisfy the calls the compiler emits for struct copies and loop idioms.

## Heap

A first-fit free list with coalescing over a **static 256 KiB arena** in the
application's own `.bss` (16-byte aligned payloads, 32-byte block headers).
There is no `brk`/`mmap` syscall, so the heap cannot grow beyond the arena.

- `malloc`: rejects 0, sizes beyond the arena, splits large blocks.
- `calloc`: multiplication-overflow checked, zeroed.
- `realloc`: in-place when the block is large enough, otherwise allocate,
  copy the old size and free; `realloc(NULL, n)` = malloc, `realloc(p, 0)` =
  free + NULL.
- `free`: ignores invalid and double frees (magic-checked), coalesces with
  neighbours.
- `zx_heap_used/peak/size` expose statistics for tests.

The arena lives inside the application's user address space; the heap can
never reach kernel memory because user mappings only exist inside the user
window enforced by the kernel.

## Numeric conversion

`itoa`, `utoa` (lowercase hex), `strtol` (bases 2-16 or 0 with `0x`/`0`
prefixes, overflow detected internally, `end` pointer), `atoi`.

## Formatting

`printf`, `snprintf`, `vsnprintf`, `puts`, `putchar`. Supported: `%s %c %d %i
%u %x %X %p %%`, optional width, zero padding and `-` left alignment.
Unsupported specifiers are printed literally, a trailing `%` is literal, and
`snprintf` always NUL-terminates within its bound and returns the untruncated
length.

## Build and linking

`build.ps1` compiles the six runtime objects once into `build/user/rt/` and
links them into each application (`init.elf`, `args.elf`, `libtest.elf`) with
`ld.lld -T user/user.ld`; `hello.elf` stays standalone. Headers come from
`-I user`. All user code is freestanding (`--target=x86_64-unknown-elf
-nostdlib -ffreestanding -mno-red-zone -mcmodel=large`) with `-Wall -Wextra
-Werror`; no host library can be imported because none is on the link line.
The resulting ELF64 images are static `ET_EXEC` with RX text and RW/NX data.

## Testing

`libtest.c` runs in ring 3 (spawned by the kernel self-test from
`/LIBTEST.ELF`) and checks every string function, memory overlap cases, heap
allocation/alignment/reallocation/free/overflow/failure/double-free, numeric
conversion, every format specifier plus malformed formats and bounded output,
syscall wrappers, and file open/read/seek/stat/close/getdents. It exits 0 only
when every check passes; the kernel test asserts that status.

## Known limitations

- No dynamic linking or shared runtime: each executable carries its own copy.
- 256 KiB fixed heap; no `brk`/`mmap`; no thread-safety (single-threaded apps).
- No file buffering/streams, locale, floating point, or wide characters.
- `printf` output is batched into one 512-byte write per call.
- Only static `ET_EXEC` ELF64 applications are supported.
