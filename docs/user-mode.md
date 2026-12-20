# ZenoxOS User Mode, ELF Loading and Process Lifecycle

Status: M4 Stage 5. Ring-3 execution, the ELF64 loader, two concurrent user
processes and the termination path are implemented and verified.

## Address-space model

- Every process owns a PML4 that **shares the kernel half** with the master
  address space and has a private 1 TiB user window at 64 TiB
  (`PAGING_USER_BASE`, PML4 entries 128-129).
- Kernel mappings are supervisor-only (`U/S = 0` at every level).
- User mappings set `U/S = 1` at the leaf **and** every intermediate level
  (x86 requires this).
- Each thread carries its address space (`cr3`); the scheduler switches CR3
  when the incoming thread's space differs.

## ELF64 loader (`src/elf.c`)

Only static `ET_EXEC` ELF64 little-endian x86-64 images are accepted. Every
field is validated before use:

- magic, class, endianness, version, type (`ET_EXEC`), machine (`EM_X86_64`),
  `e_ehsize`, `e_phentsize`;
- `1 <= e_phnum <= 16` and `e_phoff + e_phnum * 56 <= image size` (checked with
  `__builtin_*_overflow`);
- per `PT_LOAD`: `p_memsz >= p_filesz`, `p_offset + p_filesz <= size`,
  `p_vaddr + p_memsz` cannot overflow and lies inside the user window,
  `p_align` is 0/1/a power of two and `p_vaddr % p_align == p_offset % p_align`,
  no `PF_W|PF_X` combination, at least one permission bit;
- the entry point must fall inside an executable segment;
- page-rounded segments must not overlap (the user linker script page-aligns
  segments; sharing a page between segments with different permissions is
  rejected by policy).

Permissions: `PF_X` -> RX, `PF_W` -> RW/NX, otherwise R/NX. Writable and
executable is never produced.

Loading maps each page through `process_map_page`, rejects already-mapped
target pages, copies the file-backed bytes through the identity map,
explicitly zeroes the `p_memsz - p_filesz` tail, and on any failure unmaps and
frees every page it mapped.

## Embedded user program

- Source: `user/hello.c`; layout: `user/user.ld`.
- Built by `build.ps1`:

  ```powershell
  clang --target=x86_64-unknown-elf -ffreestanding -fno-stack-protector `
        -mno-red-zone -mcmodel=large -O2 -nostdlib -c user/hello.c -o build/user/hello.o
  ld.lld -T user/user.ld --no-dynamic-linker -o build/user/hello.elf build/user/hello.o
  ```

  The large code model is required because the program lives above 4 GiB.
- Embedded with `incbin` in `src/arch/user_elf.asm` (`user_elf_start` /
  `user_elf_end`), so the kernel carries it in `.rodata`.
- The program has no libc: it calls `SYS_WRITE`, `SYS_GETPID`, `SYS_YIELD` and
  `SYS_EXIT` through inline `syscall` instructions.
- Entry ABI set by the kernel: `RDI = mode`, `RSI = probe address`.
  Mode 0 = normal, 1 = probe a kernel address, 2 = probe another process's
  private page. A fault in modes 1/2 proves the isolation boundary.

## Ring-3 transition (`src/arch/usermode.asm`)

1. `process_spawn_user` loads the ELF, maps a 4-page user stack at the top of
   the window, maps a per-process canary page below it, and creates a thread
   whose entry is `user_trampoline`.
2. The trampoline calls `process_enter(p)` (sets the thread's process, loads
   CR3) and then `enter_user_mode(entry, stack_top - 8, mode, probe)`.
3. `enter_user_mode` builds an `IRETQ` frame:

   | Field | Value |
   |---|---|
   | RIP | validated ELF entry |
   | CS | `0x23` (user code, RPL 3) |
   | RFLAGS | `0x202` (IF set) |
   | RSP | `stack_top - 8` (keeps the SysV ABI's 8-mod-16 entry alignment) |
   | SS | `0x1B` (user data, RPL 3) |

   It sets `RDI`/`RSI` from the arguments, zeroes every other
   general-purpose register so no kernel value leaks, and executes `IRETQ`.
4. `TSS.rsp0` is the running thread's kernel stack top (updated by the
   scheduler), so timer interrupts and syscalls from ring 3 land on the
   kernel stack, not the user stack.

## Returning to the kernel

- `SYSCALL` (from ring 3) switches to the kernel stack, pushes RIP/RFLAGS/RSP,
  and dispatches the call.
- Return uses the REX.W `SYSRET` form (`db 0x48,0x0F,0x07`): NASM's plain
  `sysret` encodes the 32-bit compatibility form, which truncates RIP to ECX.
- `STAR[63:48] = 0x10`, so SYSRET loads `CS = 0x23` and `SS = 0x1B`.
  (`STAR[47:32] = 0x08` for the SYSCALL side.)
- Before SYSRET the kernel validates RIP and RSP against the user window and
  sanitizes RFLAGS (IOPL/TF/NT/RF/VM cleared, IF set). An invalid context halts
  instead of returning to a kernel address.

## Process lifecycle

1. **Spawn** - PCB allocated, ELF loaded, stack/canary mapped, thread created.
2. **Run** - the trampoline enters ring 3; the process can be preempted by the
   timer (ring-3 interrupts are counted as evidence).
3. **Terminate** - either `SYS_EXIT(status)` or a ring-3 fault:
   - `SYS_EXIT` records the status in the PCB and the exit-record table, then
     calls `thread_exit()`.
   - A ring-3 fault (vector < 32 with `CS & 3 == 3`) is handled by the kernel:
     it records `0x8000000000000000 | vector`, prints a controlled diagnostic
     and terminates the thread. It never panics the kernel.
4. **Reap** - after the context switch, `thread_reap()` (on another thread)
   destroys the address space (all user pages, page tables and PML4), frees
   the kernel stack, and clears the PCB. It refuses to destroy a space that is
   still active or referenced by any live thread.
5. **Return** - the scheduler picks a valid runnable thread; the shell thread
   is never terminated (`SYS_EXIT` from it returns `-EPERM`).

## Isolation evidence

- Two normal processes print their own PIDs and exit with them; the exit
  statuses differ.
- Cross-process probe: process D reads process C's canary VA and is terminated
  by a page fault; C exits normally.
- Kernel probe: a user process reads a kernel address and is terminated with
  a fault status while the system keeps running.
- ELF text pages are user RX, data pages user RW/NX, BSS is zeroed, and the
  kernel text mapping reports `user=0`.
- The PMM free-page count returns to its baseline after all user processes are
  reaped.

## Executables from the VFS (M6.1)

`process_spawn_path(path, name, mode, probe)` loads a real ELF64 file instead
of an embedded image:

1. `vfs_open(path)` - rejects missing files (`VFS_ENOENT`), directories
   (`VFS_EINVAL`).
2. Size checks: empty files are `VFS_ENOEXEC`, files above 256 KiB are
   `VFS_ENOMEM` (bounded kernel allocation).
3. The whole file is read into a kernel heap buffer (bounded, freed on every
   path) with partial-read handling.
4. `elf_validate` runs before spawning: any malformed header, segment or entry
   point returns `VFS_ENOEXEC` without touching the process table.
5. `process_spawn_user` loads the image into a fresh address space and starts
   the ring-3 thread; on failure the loader rolls back its pages.

Shell commands: `init` mounts the root filesystem and runs `/INIT.ELF`; `run
<path>` runs any executable path. The embedded `hello.elf` remains a kernel
test image only - the init process is no longer embedded.

Verified: `/HELLO.ELF` from FAT executes in ring 3; missing, empty, garbage,
truncated, bad-entry, directory and oversized files are rejected; 20 failed
loads leave the PMM free-page count exactly unchanged.

## Known limitations

- No `fork`/`exec`, no argv/environment, no file-descriptor table, no signals,
  no process groups or parent/child relationships.
- One thread per process; exit destroys the whole process.
- Fixed 4-page user stack, no demand paging or stack growth.
- The ELF loader rejects segments that share a page (policy), and supports no
  dynamic linking, PIE or TLS.
- Ring-3 entry clears GPRs but not the XMM register file; the kernel itself
  never uses SSE, so no kernel XMM data exists to leak.
- `swapgs`/per-CPU GS is not used yet; SYS_EXIT and fault handling assume one
  CPU and a single thread per process.
