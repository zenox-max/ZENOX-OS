# ZenoxOS Project Status

Last updated: 2026-12-20

## Tracks

- **Independent kernel research track** - the custom UEFI-booted x86-64 kernel
  in this repository. Active.
- **Practical distribution track** - a Linux-kernel-based ZenoxOS with the
  desktop, compatibility layers and customization ecosystem. Not started; not
  part of this repository.

## Milestones

- **M0 - foundation**: complete. Boot under QEMU/OVMF (q35), git, ISO
  generation, architecture/boot/memory docs.
- **M1 - C++ freestanding foundation**: complete.
- **M2 - paging and memory protection**: complete.
- **M3 - platform and interrupt-controller modernization**: complete.
- **M4 - execution model**: **complete** (kernel threads, preemptive scheduler, processes and address spaces, syscalls and privilege infrastructure, ELF loading and ring-3 user mode, Stage 6 verification).
- **M6.7 - release validation**: **complete** (see `docs/release-readiness.md`)
- **M5 - storage**: **Stage 5 complete** (truncation, LFN writes, integrity checker, VFS hardening, stress/persistence); **Stage 4.4 complete** (rename); **Stage 4.3 complete** (unlink/rmdir); **Stage 4.2 complete** (mkdir + directory extension); **Stage 4.1 complete** (flush durability and FAT write ordering); **Stage 3 complete** (block layer + virtio-blk, partitions, VFS, FAT12/16/32 read/write, file descriptors, file syscalls, init process and same-image reboot persistence); later stages awaiting authorization.

## M3 summary

- **ACPI** (`src/acpi.c`): RSDP validation (signature, v1 and extended
  checksums), XSDT/RSDT enumeration, per-table signature/length/checksum
  validation, FADT (SCI, PM1a_CNT, PM timer, reset register), MADT (LAPIC base
  and override, CPUs incl. x2APIC entries, I/O APICs, interrupt source
  overrides) and HPET (base, period, comparators, counter width).
- **Interrupt controllers** (`src/apic.c`, `src/irq.c`): xAPIC LAPIC enabled
  via `IA32_APIC_BASE`; I/O APIC redirection entries with MADT GSI translation,
  polarity and trigger; a 256-entry vector registry with one owner per vector;
  correct LAPIC/PIC EOI; spurious APIC and PIC handling; documented 8259 PIC
  fallback.
- **IDT**: all 256 vectors now have generated stubs and present gates (was 48).
- **Timers** (`src/timer.cpp`): TSC and APIC timer calibrated against a polled
  PIT channel-2 window (no interrupts needed); LAPIC timer periodic tick, or
  TSC-deadline one-shot when the CPU exposes it (CPUID.01H:ECX[24]); PIT
  fallback. One-shot `tsc_deadline_rearm()` is the tickless-idle groundwork.
- **SMP groundwork** (`src/smp.c`): MADT processor enumeration, per-CPU data,
  BSP identification by LAPIC id, a guarded 64 KiB stack prepared for every
  enabled secondary. APs stay parked; only the BSP runs.
- **Diagnostics**: new `acpi`, `irq` and `cpus` shell commands; idle residency
  and handler duration measured in TSC cycles (true hardware interrupt latency
  is not claimed).

## M4 stages 1-2 summary

- **Stage 1 - kernel threads** (`src/thread.c/.h`, `src/arch/thread.asm`):
  thread control blocks, per-thread 32 KiB guarded kernel stacks, creation,
  exit, state management, context switching and cooperative scheduling.
- **Stage 2 - preemptive scheduler**: round-robin ready queue, APIC-timer
  preemption with a 5-tick slice, the post-EOI switch hook, sleep/wake, wait
  queues, a mutex, and interrupt-safe PMM/heap critical sections.
- Switches only happen after the interrupt controller is acknowledged; the
  scheduler never runs with a lock held or from an unacknowledged IRQ.
- Documented in `docs/scheduler.md`.
- **Stage 3 - process infrastructure** (`src/process.c/.h`): process control
  blocks, private 4-level address spaces with a shared kernel half and a
  1 TiB user window at 64 TiB, per-thread CR3 switching, process creation and
  termination, complete page ownership and cleanup, and verified cross-process
  isolation. Documented in `docs/processes.md`.
- **Stage 4 - syscalls and privilege infrastructure** (`src/syscall.c/.h`,
  `src/uaccess.c/.h`, `src/arch/syscall.asm`): GDT privilege layout with a
  64-bit TSS, IST stacks for #DF/NMI/#MC, SYSCALL/SYSRET entry and return with
  stack selection and fail-closed return validation, ABI v1 with a dispatcher
  and registration, strict user-pointer validation, and six initial calls
  (getpid, exit, write, info, yield, sleep). Documented in
  `docs/cpu-privileges.md` and `docs/syscalls.md`.
- **Stage 5 - ELF loading and user mode** (`src/elf.c/.h`,
  `src/arch/usermode.asm`, `src/arch/user_elf.asm`, `user/`):
  defensive static ELF64 loading with per-segment RX/R/NX permissions, BSS
  zeroing and rollback; an embedded libc-free user program built during the
  kernel build; a validated IRETQ transition to ring 3 with cleared registers;
  64-bit SYSRET return; ring-3 fault containment; process exit records; and
  automatic address-space reclamation after the owning thread dies.
  Documented in `docs/user-mode.md`.

## M5 Stage 1 summary

- **PCI** (`src/pci.c`): legacy config space, full enumeration, BAR decoding and
  sizing (32-bit, 64-bit, I/O), MMIO BAR identity-mapping, capability walking.
- **Block layer** (`src/block.c`): device registry, request validation
  (device, buffer, count, LBA overflow, range, read-only), separate device
  error and rejected-request accounting, diagnostics through the `block` and
  `pci` shell commands.
- **virtio-blk** (`src/virtio_blk.c`): modern virtio-pci MMIO transport,
  VIRTIO 1.0 feature negotiation, split virtqueue (size 256), synchronous
  3-descriptor requests, DMA buffer validation (kernel, mapped, writable,
  non-user), 2 s timeout with device reset, polled completions.
- **Disk workflow** (`tools/make_disk.py`, `run.ps1`, `tools/test_boot.py`):
  deterministic raw image, explicit reinitialization (`--force` / `-FreshDisk`),
  unchanged ESP/ISO workflows.
- Documented in `docs/storage-architecture.md` and `docs/virtio-blk.md`.

## M5 Stage 2 summary

- **Partition layer** (`src/partition.c/.h`): GPT with full header/entry CRC,
  range and overlap validation and primary/backup behavior; MBR with
  protective-entry detection, range/overlap validation and extended-partition
  detection; bounded child block devices that cannot reach adjacent
  partitions.
- **VFS core** (`src/vfs.c/.h`): inode/dentry/file/superblock/mount objects,
  filesystem registration, mount/unmount with safety rules, longest-prefix
  mount lookup, path resolution with dentry caching, metadata and read-only
  file operations.
- **FAT driver** (`src/fat.c/.h`): read-only FAT12/16/32 with BPB validation
  against the derived cluster count, bounded and cycle-checked chains, 8.3 and
  validated long names, directory listing and multi-cluster file reads.
- **Fixtures** (`tools/make_fs_images.py`): deterministic GPT, MBR and
  corruption-vector images with FAT12/16/32 file trees.
- Documented in `docs/partition-management.md`, `docs/vfs-architecture.md` and
  `docs/fat-filesystem.md`.

## M5 Stage 3 summary

- **File descriptors** (`src/fd.h/.c`): per-process table (`FD_MAX 16`, files
  from fd 3), lowest-free allocation and reuse, VFS file reference counting,
  ownership validation, `EMFILE` on exhaustion, close-all at process teardown.
- **File syscalls** (`src/syscall.c/.h`): `open(6)`, `read(7)`, `close(8)`,
  `stat(9)`, `seek(10)`, `getdents(11)`; numbers 0-5 unchanged and `write(2)`
  extended to file descriptors. All user buffers go through the validated
  `copy_from_user`/`copy_to_user` path.
- **FAT writes** (`src/fat.c`): file creation (8.3), write/extend with cluster
  allocation, truncate-to-zero with chain release, both FAT copies, FSInfo
  updates, directory-entry size/cluster updates, `ENOSPC` with rollback.
- **Init process** (`user/init.c`): a static ring-3 ELF launched by the `init`
  shell command that mounts the root filesystem; it reads a known file, then
  creates or verifies `/PERSIST.TXT`.
- **Same-image reboot persistence** (`tools/test_persistence.py`): boot 1 on a
  prepared GPT image creates the payload and powers off cleanly; boot 2 on the
  exact same file verifies it byte for byte.

## M5 Stage 4.1 summary

- **virtio-blk**: `VIRTIO_BLK_F_FLUSH` is negotiated only when offered;
  flush requests (`VIRTIO_BLK_T_FLUSH`) use the existing descriptor, used-ring,
  timeout and EOI machinery. Capability is advertised to upper layers only
  after successful negotiation.
- **Block layer**: `block_flush()` with explicit `BLOCK_ENOTSUP` for devices
  without support, error propagation, per-device flush accounting and
  `block_supports_flush()`.
- **FAT ordering**: create -> flush; data/FAT -> flush -> directory entry ->
  flush; truncate clears the entry, flushes, then releases the chain and
  flushes. Unsupported flush falls back to the documented weaker guarantee.
- **Tests**: real flush, unsupported-device contract, backend error
  propagation, injected virtio completion error, FAT ordering (flush count and
  last-request-is-flush), and an injected flush timeout that resets and
  disables the device (run last by design).
- `tools/test_persistence.py` passes again on the same disk image.

## M5 Stage 4.2 summary

- **Directory creation** (`fat_mkdir` + `vfs_mkdir` + `SYS_MKDIR = 12`): a
  cluster-backed directory with `.`/`..`, parent entry written last, flushed in
  order; duplicates, file parents, relative and missing paths rejected.
- **Directory extension**: a full cluster-backed directory gains one zeroed,
  flushed, linked cluster; the FAT12/16 fixed root returns `ENOSPC`.
- **Durability**: child contents are flushed before the parent entry, and the
  extension is flushed before it is linked into the chain (Stage 4.1 policy).
- **Tests**: mkdir/nested resolve, enumeration, duplicates, FAT16 subdirectory
  and FAT32 root extension, fixed-root ENOSPC, cluster ENOSPC with rollback and
  reuse, flush ordering; init also persists `/ZDATA` across the reboot test.

## M5 Stage 4.3 summary

- **Deletion** (`fat_unlink`, `fat_rmdir`, `vfs_unlink`, `vfs_rmdir`,
  `SYS_UNLINK = 13`, `SYS_RMDIR = 14`): directory entry marked deleted and
  flushed, then the validated cluster chain is released and flushed again.
  Root directories are protected, corrupted/cyclic chains refused, non-empty
  directories rejected, and open files or mount points return `EBUSY`.
- **Open-file policy**: no deferred reclamation yet, so an inode referenced by
  an open descriptor cannot be deleted.
- **Long names**: entries preceded by LFN entries are refused (`ENOSYS`)
  instead of leaving orphaned LFN entries.
- **Tests**: file/empty/multi-cluster/fragmented deletion, cluster reuse,
  directory removal and non-empty rejection, open-file protection, cyclic
  chain refusal, FAT12/16/32, flush ordering and an injected flush failure,
  plus ring-3 `unlink`/`rmdir` syscalls. Init now also deletes a file created
  on the previous boot, verified by the same-image reboot test.

## M5 Stage 4.4 summary

- **Rename** (`fat_rename`, `vfs_rename`, `SYS_RENAME = 15`, `rename` shell
  command): directory-metadata only - same-directory renames rewrite the entry
  in place; cross-directory moves establish and flush the destination entry,
  update and flush a moved directory's `..`, then delete and flush the source.
  The cluster chain, size, attributes and timestamps are preserved.
- **Ancestry**: a bounded `..`-chain walk rejects moving a directory into
  itself or a descendant (broken/cyclic chains are treated as unsafe); the
  VFS additionally checks the dentry ancestry.
- **Destination**: existing names return `EEXIST` - no overwrite, no merge.
- **Open files**: the VFS relocates the dentry instead of recreating it, so
  open descriptors stay valid across rename; moving an open directory is
  refused with `EBUSY`.
- **Tests**: same-dir file/dir rename, cross-dir file/dir moves, structural
  `..` verification, open-file survival, error cases, FAT12/16/32, injected
  flush failure. Init now renames a file created on the previous boot and the
  same-image reboot test checks it.

## M5 Stage 5 summary

- **Arbitrary truncation**: shrink to any size (cluster reclamation, EOC
  termination, size metadata, flush ordering) and growth through the write
  path with zero fill; `vfs_truncate` and `SYS_TRUNCATE = 16`.
- **Long names on the write path**: LFN creation (validated sequence,
  checksum, generated unique short names), deletion (whole run), rename;
  malformed sequences rejected.
- **Integrity checker**: `vfs_fsck` reports orphans, cross-links, invalid
  entries, bad clusters and FAT-copy mismatches - detection only, never
  repairs (verified the volume is unchanged).
- **VFS hardening**: duplicate creation rejected, unmount releases the dentry
  tree (verified zero heap growth over 10 mount cycles), mount rollback.
- **Stress test**: 30 mixed create/write/read/rename/truncate/delete cycles
  followed by a clean fsck.
- Documented in `docs/fat-filesystem.md`, `docs/vfs-architecture.md`,
  `docs/syscalls.md` and `docs/storage-architecture.md`.

## M6.1 summary

- **Executables from the VFS**: `process_spawn_path()` opens, size-checks,
  reads and validates an ELF64 file through the VFS, then reuses the existing
  loader/process path. Bounded 256 KiB allocation, `ENOEXEC` for malformed
  images, `EINVAL` for directories, `ENOMEM` for oversize files.
- The `init` command now runs `/INIT.ELF` from the mounted filesystem (the
  embedded init image was removed) and a `run <path>` shell command executes
  any ELF path.
- The FAT fixtures now carry `/HELLO.ELF` and `/INIT.ELF` for testing.
- **Tests**: real ELF from FAT executes in ring 3; missing/empty/garbage/
  truncated/bad-entry/directory/oversize rejected; 20 failed loads leave the
  PMM free-page count unchanged (62607 -> 62607) and no processes or files
  open. Same-image reboot persistence still passes with init loaded from VFS.

## M6.2 summary

- **Lifecycle states**: `NEW -> READY -> RUNNING <-> BLOCKED`, `RUNNING ->
  EXITED -> UNUSED` (reaped), with invalid transitions rejected.
- **Parent/child tracking**: monotonic (never reused) pids, `parent_pid` in
  the PCB, zombies retaining pid/status, orphan reparenting to pid 0 with
  automatic reclamation.
- **Wait**: `SYS_WAIT = 17` blocks the parent on the child's wait queue (atomic
  test-and-block), returns the child pid and status, `-ECHILD`/`-EINVAL`/
  `-EFAULT` for invalid waits, and a reaped child cannot be waited on again.
- **Resource ownership**: address space and page tables are released by the
  scheduler reaper only after the thread switched away; fds/VFS references,
  stacks, TCBs and PCB slots each have one documented release point.
- **Tests**: blocking and post-exit waits, wait-any, multiple children,
  fault-marked status, invalid waits, 10 cycles, parent exit with a live child,
  table exhaustion, and a zero-leak baseline check. Documented in
  `docs/process-lifecycle.md`.

## M6.3 summary

- **Process execution interface**: `process_spawn_path_args(path, name, argc,
  argv, envc, envp)` with documented limits (8 args, 8 env vars, 128 bytes per
  string, 1024 combined bytes), full validation before loading.
- **Initial user stack**: `argc`, `argv[]`, `envp[]`, strings and terminators,
  written through the process page tables with `RSP % 16 == 8`; verified
  structurally by the kernel.
- **Startup contract**: `user/start.h` (`ZX_START_ENTRY`) reads the block and
  calls `main(argc, argv, envp)`; used by `/ARGS.ELF`.
- **Environment**: `KEY=VALUE` validation, empty values allowed, copied onto
  the process stack (process lifetime), fixed shell list (`OS`, `ARCH`), no
  global mutable state.
- **Shell**: `run <elf> [args...]` with the existing tokenizer (double quotes
  supported, no escapes/pipes/redirection), mounting the root if needed.
- Documented in `docs/arguments-environment.md`.

## M6.4 summary

- **User-space runtime** (`user/runtime/`): crt startup, syscall wrappers
  (`zx.h`), strings/memory, a bounded 256 KiB heap, numeric conversion and a
  limited `printf`; declared in `zxlib.h` and linked statically into every app.
- `init` and `args` were migrated onto the runtime; `libtest` was added as a
  ring-3 library test.
- Build: runtime objects compiled once and linked into each application with
  `ld.lld`; all user code is freestanding with `-Wall -Wextra -Werror`.
- Verified in ring 3: string/memory/heap/numeric/format/syscall/file checks
  all pass; heap overflow and failure paths are exercised.
- Documented in `docs/user-runtime.md`.

## M6.5 summary

- **Ring-3 shell** (`/SHELL.ELF`, `user/shell.c`): command loop, tokenizer with
  double quotes, built-ins (`pwd cd ls cat mkdir touch rm rmdir mv stat clear
  echo help exit ps whoami uname`) and external ELF execution with wait and
  exit-status reporting.
- **Kernel support**: fd 0 blocking console input (`console_input`),
  `SYS_SPAWN = 18` and `SYS_PROCLIST = 19`, and a consolidated root-filesystem
  owner (`rootfs`) shared by the boot launcher and the tests.
- **Boot integration**: `/SHELL.ELF` is launched at boot and the kernel waits;
  on exit, crash or failed load the kernel recovery shell starts.
- Verified interactively over the console in all six configurations plus the
  same-image persistence test.

## M6.6 summary

- **IPC core** (`src/pipe.c`): anonymous pipes with a 4096-byte bounded buffer,
  independent read/write endpoint reference counts, scheduler wait queues for
  blocking readers/writers, EOF on last writer close, `EPIPE` on last reader
  close, and pool reclamation when both counts reach zero.
- **Descriptor kinds** (`src/fd.c`): console/file/pipe-read/pipe-write entries
  with per-entry ownership, `dup2`, cross-process copies for spawn stdio, and
  full release on process teardown.
- **Syscalls**: `pipe = 20`, `dup2 = 21`; `spawn` gained optional stdin/stdout
  descriptors. Existing numbers unchanged.
- **Ring-3 shell pipelines** (`user/shell.c`): `cmd1 | cmd2 | ...` (4 stages),
  quote-aware splitting, syntax checked before dispatch, parent closes its
  ends, waits for all stages, reports statuses.
- **/CAT.ELF** filter utility added for pipeline tests.
- Documented in `docs/ipc-pipes.md`.

## M6.7 summary

- Stabilization only: full integration audit of M0-M6.6.1.
- **Defect fixed**: duplicate root-filesystem mount owners (`rootfs_mount`
  vs the shell's `ensure_root_mounted`, which also mounted a different
  partition) and a duplicated partition-table declaration.
- Clean rebuild without warnings; complete suite green in all six
  configurations; same-image persistence green.
- Measurements (boot time, memory, heap, process, storage, pipe throughput)
  and the security review are recorded in `docs/release-readiness.md`.
- Assessment: ready for the next development milestone in QEMU/OVMF, not
  production or hardware-ready.

## M7.1.1 summary

- **Framebuffer manager** (`src/fb.c/.h`): `fb_t` context for the firmware GOP
  framebuffer or a RAM-backed buffer, 64-bit overflow-checked geometry
  validation (base, dimensions, bpp, pitch >= width*4, size >= pitch*height),
  validated channel masks, and bounds-checked pixel/rect access.
- **Pixel-format correction**: RGB and BGR packing were inverted in the old
  `gfx.c`; colors are now byte-exact per the GOP memory order. The captured
  QEMU screenshot confirms the background is now `0A 0F 1C` (previously
  `1C 0F 0A`).
- `gfx.c` renders through `fb_t` with its public interface unchanged;
  `console.c`, `kernel.c`, `boot.c` and `paging.c` were not modified.
- **Tests**: new `framebuffer manager + formats` suite (RAM-backed with
  sentinels, RGB/BGR/mask byte order, non-standard pitch, clipping, invalid
  configurations) plus a screenshot color check in the boot harness.
- Documented in `docs/graphics.md`.

## M7.1.2 summary

- **Context renderer** (`src/gfx.c/.h`): explicit `fb_t *` API for pixel,
  filled rectangle, horizontal/vertical/arbitrary lines (clipped with integer
  Cohen-Sutherland + Bresenham), rectangle outlines, blitting and alpha
  blending; the default-framebuffer compatibility interface is unchanged.
- **Blitting** handles different pitches, dimensions and formats, and copies
  overlapping same-format regions in memmove order.
- **Alpha** is an explicit 0..255 argument (never the reserved framebuffer
  byte): `out = (src*a + dst*(255-a) + 127)/255`, decoded/re-encoded through
  the destination format.
- `fb_unpack()` was added as the single inverse of the existing packing.
- **Tests**: new `rendering primitives` suite on a RAM-backed context with
  sentinels: exact pixel values for all primitives, every line octant,
  reversed endpoints, boundary-crossing lines, clipping at every edge, zero
  sizes, blits across pitches/dimensions/formats and overlapping in both
  directions, fully transparent/opaque/partial blending in RGB and BGR.
- Documented in `docs/graphics.md`.

## M7.1.3 summary

- **Back buffer** (`src/gfx.c`, `src/fb.c`): one PMM-backed 3.52 MiB buffer at
  1280x720 (900 pages, 16 MiB budget), allocated after `pmm_init`, seeded from
  the live screen, released back to the PMM. Direct mode remains when it
  cannot be allocated.
- **Presentation**: `gfx_present()` / `fb_present()` copy damage rectangles (or
  the full screen) with independent pitches, converting formats when needed;
  damage is only cleared after success.
- **Damage tracking**: bounded to 16 merged rectangles per context, clipped,
  with full-screen fallback on overflow; every renderer primitive records its
  region; only the back buffer tracks.
- **Console integration**: presentation after character cells and after bar,
  cursor and clear updates; no console redesign.
- **Panic path**: `con_write_fb_only` draws directly to the live framebuffer
  and never depends on the back buffer.
- **Tests**: new `back buffer + presentation + damage` kernel suite.
- Documented in `docs/graphics.md`.

## M7.1.4 summary

- **Terminal core** (`src/terminal.c/.h`): character-grid state and
  cursor/wrap/scroll/attribute policy behind a `terminal_backend_t` vtable;
  zero framebuffer access, inert without dimensions.
- **Rendering backend** (`src/console_backend.c/.h`): explicit
  `con_backend_t` context (target/display `fb_t`, origin, dimensions, bars,
  cursor, present hook, direct mode) drawing through the context renderer.
- **Console policy** (`src/console.c`): geometry, palette, serial mirroring
  and the unchanged public API over the terminal.
- `gfx` gained context glyph/scroll primitives and a live-context accessor;
  one glyph implementation serves default, live and explicit contexts.
- **Tests**: new `terminal core + console backend` suite (mock terminal +
  RAM-backed backend + integration).
- Documented in `docs/graphics.md`.

## M7.1.5 summary

- **Benchmark suite** (`src/gfx_bench.c/.h`, `gfxbench` command): fifteen
  validated operations over RAM-backed contexts, timed with the calibrated
  TSC (best of three). Not run at boot.
- **Measured bottlenecks**: blending dominated (six 64-bit divisions per
  pixel); fill, glyph spans and per-character presentation were investigated
  with paired measurements.
- **Kept**: 8-bit channel fast paths in `fb_pack`/`fb_unpack` (blend ~1.76 ms
  -> ~0.94-1.33 ms across runs).
- **Rejected and reverted**: four-pixel-store fill (measured slower: 152 us vs
  136 us) and glyph span fast paths (no measurable gain).
- **Low-resource audit**: 16 MiB budget (3.52 MiB at 720p, 900 pages), direct
  fallback on failure, 4K would fall back, repeated init/release leaves the PMM
  unchanged, damage overflow degrades to a full present.
- Documented in `docs/graphics.md`.

## M7.1.6 summary

- **Integration audit**: the pipeline interfaces are consistent (boot -> fb ->
  gfx -> terminal/backend -> console) and no subsystem bypasses validation.
  The one duplication found - `fb_put_pixel`/`fb_fill_rect` vs
  `gfx_ctx_put_pixel`/`gfx_ctx_fill_rect` - was consolidated onto the
  framebuffer manager (image shrank by 512 bytes).
- **Memory/lifecycle audit**: explicit ownership table documented; repeated
  back-buffer init/release leaves the PMM unchanged; failure paths return
  pages; the default and live contexts are stable statics, so no stale
  pointers.
- **Error-handling audit**: documented matrix; graphics allocation failure
  never blocks boot; a missing GOP remains a pre-existing fatal condition
  (serial diagnostic, then halt) because no console exists without it.
- **Tests**: added pack/unpack round-trips for every channel layout and
  bridging damage merges; no timing-threshold tests were introduced.
- **M7.1 is complete**: framebuffer manager, context renderer, back buffer,
  damage tracking, presentation, terminal core, console backend and benchmark
  infrastructure form a coherent, validated subsystem.
- Documented in `docs/graphics.md`.

## Desktop identity (architectural requirement, not implemented)

ZenoxOS keeps its own independent desktop identity. A Nothing-inspired visual
style is an optional, seamlessly supported style - it is not ZenoxOS's primary
UI. The eventual desktop must support a native ZenoxOS identity, optional
Nothing-inspired styling, additional styles, shared desktop functionality
across styles, consistent application compatibility and centralized
customization. Visual styles must never become dependencies of the kernel,
framebuffer manager or other foundational subsystems.

## M7.2.0 platform-readiness audit

Audit-only milestone (no source changes). Baseline `e9b3ac1`, clean tree.

- **Boot/platform**: UEFI PE32+ boot with GOP handoff, validated ACPI (FADT,
  MADT, HPET parsed), LAPIC/IOAPIC with 8259 fallback, APIC timer calibrated
  against the PIT. PCI enumeration exists; drivers cover virtio-blk, PS/2
  keyboard, serial and the CMOS RTC. APs are enumerated and parked - no SMP
  scheduling.
- **Memory/execution**: dynamic PMM bitmap, 4-level identity-mapped paging
  with W^X, slab+page heap, preemptive round-robin threads, processes with
  private address spaces, SYSCALL/SYSRET and ring 3.
- **Storage/filesystem**: four virtio-blk devices, GPT/MBR, VFS, FAT12/16/32
  read/write incl. LFN, mkdir, unlink/rmdir, rename, truncate, fsck,
  descriptors and file syscalls, same-image persistence.
- **Graphics**: M7.1 complete (framebuffer manager, context renderer, back
  buffer, damage tracking, presentation, terminal core, console backend,
  benchmarks).
- **Input (gap)**: only the PS/2 keyboard and serial input exist. There is no
  pointer/mouse driver - `keyboard.c` explicitly discards i8042 AUX bytes - and
  no unified input-event delivery or on-screen pointer.
- **System services (gap)**: user runtime, ring-3 shell, IPC pipes and process
  lifecycle exist; there is no service manager, device filesystem, signals,
  shared memory, sockets or dynamic linking.
- **Build/release**: `build.ps1` (clang/NASM/lld-link, `-O2`, `-Werror`),
  `make_iso.py`, `make_disk.py`, `make_fs_images.py`, `test_boot.py`,
  `test_persistence.py`, `validate_skills.py`.

**Measurements (verified, unchanged from M7.1.6)**: kernel image 277,504
bytes; ISO 8,720,384 bytes; 256 MiB guest 244.6 MiB free (62,634 pages) with
963 pages in use including the 900-page (3.52 MiB) back buffer; kernel heap 19
live allocations at the prompt; benchmark statics ~260 KiB (map file).

**Resource-efficiency observation**: the ISO is dominated by padding - the
El Torito FAT boot image is fixed at 8 MiB while the ESP contains only the
~278 KiB kernel. Sizing the FAT image to its contents would shrink the ISO by
roughly 90%. Recorded for a future build-efficiency change; not implemented in
this audit.

**Timer-accuracy test classification**: the intermittent `system timer +
accuracy` failure (e.g. 27 APIC vs 30 PIT ticks) is a **test-harness
sensitivity issue under QEMU/TCG**, not evidence of a kernel timer defect: it
re-validates the same closed-loop APIC-vs-PIT property the boot refinement
already controls, it occurs sporadically under host load, and no other timing
check shows systematic drift. Priority: low. A future corrective change should
use the best of several measurement windows in the test (not a widened
tolerance); timer behavior is unchanged.

**Next milestone selected**: M7.2.1 - Input Subsystem Foundation (pointer/mouse
input, unified input event delivery, on-screen pointer), because every later
interactive milestone depends on it and it directly follows the completed
graphics foundation. Compositor/window-system work (M7.2.2) follows it.

## M7.2.1 summary

- **ISO boot image right-sized**: `tools/make_iso.py` now sizes the El Torito
  FAT image to its contents instead of a fixed 8 MiB. The FAT type follows the
  specification's cluster-count rule (FAT12 below 4085 clusters, FAT16 above),
  root entries are sized from the actual directory content, and both FAT
  copies, the BPB and the El Torito catalog are unchanged in structure.
- **Measurements (verified)**: ISO 8,720,384 -> **624,640 bytes** (-8,095,744,
  -92.8%); boot image 8,388,608 -> **292,864 bytes** (572 sectors, FAT12, 566
  clusters, 16 root entries); kernel `BOOTX64.EFI` unchanged at 277,504 bytes
  (no kernel source change).
- **Validation**: El Torito catalog checksum, FAT BPB/type/copies, the boot
  file chain compared byte-for-byte with the ESP, ISO9660 tree contents, a
  real OVMF boot of the ISO (48/48 boot checks, 54/54 self-tests), the full
  six-configuration matrix, and the same-image persistence test.
- **Reproducibility**: two consecutive generations are byte-identical
  (SHA-256 match); the timestamp comes from `SOURCE_DATE_EPOCH` or the ESP
  file mtimes.
- Documented: the ISO9660 tree still carries a second copy of the ESP file
  (~278 KiB, now ~45% of the ISO) for mountability; removing it was rejected
  as a usability loss.

## M7.2.2 summary

- **PS/2 mouse** (`src/mouse.c/.h`): bounded i8042 initialization (config byte
  keeps keyboard IRQ1/translation, enables IRQ12 and the AUX clock), `0xF6`/
  `0xF4` with ACK/resend handling, and a pure unit-tested 3-byte packet decoder
  (sync, sign extension, overflow, buttons). Failure is never fatal.
- **AUX ownership**: `keyboard.c` no longer consumes mouse bytes; each byte is
  read once by its owner (IRQ1 vs IRQ12 on I/O APIC GSI 12).
- **Unified input** (`src/input.c/.h`): 36-byte event structure (key press/
  release, pointer movement, button press/release) shared with user space via
  static asserts, a bounded 64-entry ring, drop-newest overflow with a counter,
  and IRQ-context producers with no allocation.
- **Ring-3 delivery**: `SYS_INPUT = 22` (validated buffer, 1..32 events,
  non-blocking with 0 for an empty queue); `SYS_COUNT` pinned to 23 after a
  collision with `SYS_INPUT` was caught by the fuzz suite.
- **Pointer overlay** (`src/pointer.c/.h`): 8x12 bitmap arrow with exact
  background save/restore, clamping on every edge with 64-bit delta math, a
  worker-thread redraw outside IRQ context, and presentation hooks that keep
  the overlay coherent with the back buffer (no trails, no stale pixels).
- **Tests**: kernel suites `mouse packet decoding`, `input event ring`,
  `pointer overlay`; ring-3 `/INPTEST.ELF`; QEMU monitor injection of mouse
  movement/buttons and keyboard with screenshot centroid verification.
- **Measurements**: kernel 277,504 -> 286,720 bytes; ISO 624,640 -> 643,072
  bytes; ring 2.3 KiB static; no heap allocation or new dependency.
- Documented in `docs/input.md`.
- Validated under QEMU/OVMF only - no physical PS/2 hardware test.

## M7.3.0 windowing/compositor readiness audit

Audit only - no compositor, window manager or desktop code was written.
Findings and the proposed architecture are in `docs/compositor-architecture.md`.

- **Ready**: the kernel back buffer, damage tracking and presentation; the
  context renderer (testable against RAM-backed surfaces); ring-3 processes
  with private address spaces, preemptive threads, wait queues and pipes;
  `SYS_INPUT` for keyboard and pointer events.
- **Blockers**: no shared memory (applications cannot hand pixel buffers to a
  compositor without megabyte copies), no user-space display output, and no
  display geometry in the user ABI.
- **Recommendation**: a user-space compositor; applications own their surfaces
  (double buffered shared-memory objects); a framed protocol over existing
  pipes; damage-limited composition into a back buffer; the compositor is the
  focus and input-routing authority; kernel additions limited to `SYS_SHM`
  (create/map, refcounted and bounded) and `SYS_DISPLAY` (geometry + validated
  present), plus display fields in `SYS_INFO`.
- **Sequence**: M7.3.1 shared memory + display, M7.3.2 compositor core,
  M7.3.3 multi-window, M7.3.4 input routing, M7.3.5 decorations + desktop shell.
- **Roadmap**: the System Awakening boot presentation (deep black `#050505`,
  the exact `ZENOX OS` wordmark, geometric light animation with restrained
  dark-red illumination, segmented progress, four real status panels, native
  framebuffer rendering, static/reduced-motion fallback, smooth hand-off) is
  recorded as future work, separate from the desktop theme engine.
- Desktop identity: ZenoxOS keeps its own identity; Nothing-inspired styling
  remains an optional style, never a kernel or framebuffer dependency.

## M7.3.1 summary

- **Shared memory** (`src/shm.c/.h`, `SYS_SHM = 23`): bounded pool (8 objects,
  16 mappings, 8 MiB each) of contiguous PMM runs, generation-tagged capability
  handles (never zero), idempotent mapping, refcounted per mapping, released
  before address-space teardown, stale handles rejected after slot reuse.
- **Display output** (`src/display.c/.h`, `SYS_DISPLAY = 24`): display info,
  exclusive single-owner capability (pids never reused), validated bounded
  presentation from user buffers through the live framebuffer context, with
  the pointer overlay refreshed afterwards.
- **User ABI**: `zx_shm_result_t` (32 B), `zx_display_info_t` (36 B),
  `zx_display_blit_t` (32 B), mirrored in the kernel and user headers with
  static asserts; runtime wrappers `zx_shm`, `zx_display`,
  `zx_display_present`.
- **Tests**: kernel suite `shared memory + display` (cross-process visibility,
  exit cleanup, refs, pool bound, stale handles, PMM restoration, verified and
  restored on-screen present, invalid requests, ownership, throughput) and the
  ring-3 `/SHMTEST.ELF` (parent/child sharing, display info/acquire/present/
  release, invalid requests).
- **Measurements**: kernel 286,720 -> 294,400 bytes (+7,680, within the
  ~12 KiB target); ISO 643,072 -> 659,456 bytes; static RAM ~9 KiB (object and
  mapping tables, 8 KiB presentation bounce row); 16 KiB partial present
  measured at 224 us (~71 MiB/s) under QEMU/TCG; no new dependency.
- Documented in `docs/shared-memory-display.md`; the compositor architecture
  document marks these kernel mechanisms as implemented.

## M7.3.2 summary

- **First user-space compositor** (`/COMPOSITOR.ELF`, `user/compositor.c`):
  runs in ring 3, owns the display capability, serves one client over a pipe
  pair, maps the client's shared surface, validates and merges damage and
  forwards bounded `SYS_DISPLAY` presentations. No per-pixel work happens in
  the compositor (opaque pass-through for one surface).
- **Protocol** (`user/comp.h`, `docs/compositor-protocol.md`): versioned fixed
  136-byte messages (HELLO/WELCOME/CREATE/CREATED/COMMIT/RELEASE/DESTROY/
  DESTROYED/ERROR/SHUTDOWN), double-buffered surface with release acks, 1..4
  validated damage rectangles merged and bounded.
- **Client** (`/SURFTEST.ELF`, `user/surftest.c`): creates the shared surface,
  spawns the compositor, commits a full frame then a damage-limited update,
  verifies it cannot acquire the owned display, exercises invalid damage and
  destroys the surface cleanly (`abort` mode for crash recovery).
- **Tests**: harness-driven integration - the screenshot shows the client's
  shared-memory pixels on screen (base 0x60, damaged square 0xA0), the client
  completes, a second compositor starts cleanly, and a crashed client is
  followed by a successful run.
- **Measurements**: kernel unchanged at 294,400 bytes; ISO unchanged at
  659,456 bytes (the new programs live on the test disk, not the ISO);
  compositor and client 27,488 bytes each; surface 336,000 bytes (83 pages)
  per run; no new kernel code or dependency.
- Documented in `docs/compositor-protocol.md`.

## M7.3.2 summary

- **First user-space compositor** (`/COMPOSITOR.ELF`, `user/compositor.c`):
  runs in ring 3, owns the display capability, serves one client over a pipe
  pair, maps the client's shared surface, validates and merges damage and
  forwards bounded `SYS_DISPLAY` presentations. No per-pixel work happens in
  the compositor (opaque pass-through for one surface).
- **Protocol** (`user/comp.h`, `docs/compositor-protocol.md`): versioned fixed
  136-byte messages (HELLO/WELCOME/CREATE/CREATED/COMMIT/RELEASE/DESTROY/
  DESTROYED/ERROR/SHUTDOWN), double-buffered surface with release acks, 1..4
  validated damage rectangles merged and bounded.
- **Client** (`/SURFTEST.ELF`, `user/surftest.c`): creates the shared surface,
  spawns the compositor, commits a full frame then a damage-limited update,
  verifies it cannot acquire the owned display, exercises invalid damage and
  destroys the surface cleanly (`abort` mode for crash recovery).
- **Tests**: harness-driven integration - the screenshot shows the client's
  shared-memory pixels on screen (base 0x60, damaged square 0xA0), the client
  completes, a second compositor starts cleanly, and a crashed client is
  followed by a successful run.
- **Measurements**: kernel unchanged at 294,400 bytes; ISO unchanged at
  659,456 bytes (the new programs live on the test disk, not the ISO);
  compositor and client 27,488 bytes each; surface 336,000 bytes (83 pages)
  per run; no new kernel code or dependency.
- Documented in `docs/compositor-protocol.md`.

## M7.3.3 summary

- **Bounded multi-window compositor** (`user/compositor.c`): a fixed
  registry of four windows with generation-tagged ids, deterministic z-order
  (create at front, raise, lower, remove on destroy), and real opaque
  composition into a full-screen shared-memory composition buffer. Only
  damaged regions are presented through `SYS_DISPLAY`.
- **Damage**: bounded merged list (8 rectangles) fed by commits, creation,
  moves, z-order changes, visibility changes, destruction and client crashes;
  overflow degrades to one full-screen recomposition; damage is only cleared
  after a successful present.
- **Buffer synchronization**: one front (held) buffer per window; on commit
  the displaced front is released, so every accepted commit ends in exactly
  one outcome (release of the previous buffer, an error, or disconnection
  cleanup). The writable shared mapping is a documented protocol-discipline
  limitation, not kernel-enforced protection.
- **Protocol v2** (`user/comp.h`, `docs/compositor-protocol.md`): v1 layout
  preserved (the event field reuses padding), plus MOVE/RAISE/LOWER/SHOW/HIDE/
  ACK/EVENT and generation-tagged window ids.
- **Tests**: harness-driven multi-window demo with thirteen pixel-verified
  phases (overlap z-order, raise, lower, hide, show+move restoration, destroy,
  client crash, fourth window, capacity limit), plus the preserved
  single-client SURFTEST checks.
- **Measurements**: kernel 294,400 -> 294,912 bytes (+512; the only kernel
  change is the pipe pool 8 -> 16, +32 KiB static RAM, needed for two pipes per
  client); ISO unchanged at 659,456 bytes; compositor 36,704 bytes, surftest
  27,488, winclient 27,776; composition buffer 3.52 MiB; four window surfaces
  at most 960,000 bytes (240,000 per window, double buffered).
## M7.3.4 summary

- **Input routing** (`user/compositor.c`, `user/input` path): the compositor is
  the single consumer of `SYS_INPUT`, hit-tests the topmost visible window
  under the pointer, routes pointer moves and press/release pairs (press
  remembers the target), and implements click-to-focus with raise and
  deterministic focus fallback on hide/destroy/crash.
- **Protocol v3** (`user/comp.h`, `docs/compositor-protocol.md`): `INPUT`
  (window-local + global coordinates, deltas, buttons, key codes, ticks),
  `FOCUS_GAINED`, `FOCUS_LOST`; the v2 layout is preserved.
- **Demo client** (`user/winclient.c`): test-only indicator squares for pointer,
  key and focus state, with coalesced repaints when both buffers are held.
- **Tests**: the demo's 13 composition phases and 9 routing-state assertions
  (pointer/focus/z-order parsed from the compositor) plus the ring-3 input test
  with QEMU monitor injection; composition pixels verified from screenshots.
- **Measurements**: kernel 294,912 bytes (unchanged - no kernel change), ISO
  659,456 bytes (unchanged), compositor 41,128, surftest 27,488, winclient
  28,032 bytes; no new static kernel memory; event message 136 bytes; kernel
  input ring 64 events; per-client pipe 4 KiB.

## M7.3.5 summary

- **First native desktop** (`/DESKTOP.ELF`, ring 3): full-screen compositor
  surface at the back of the stack drawing a deep-black technical background
  (`#050505`, grid, dark-red edge), a compact panel (exact `ZENOX OS` wordmark,
  APPS launcher, uptime from real ticks, EXIT) and a launcher listing the
  installed window-capable applications; it asks the compositor to spawn apps
  and never touches the framebuffer.
- **Compositor desktop mode** (`--desktop`): the shell is client 0 at the back;
  the compositor owns the window registry, decorations (focused/unfocused title
  bar, dark-red close box), close-button handling, and a non-blocking
  multi-client event loop.
- **Kernel change (one, justified)**: `SYS_READ` accepts a `ZX_READ_NONBLOCK`
  flag for pipes (returns `EAGAIN` when empty) - a responsive desktop must
  multiplex several client pipes and input, which the blocking-only API made
  impossible. Backward compatible (the flag argument was previously ignored).
- **User-space text**: the kernel's font data is linked into the user runtime
  (`zxtext`) so there is still exactly one font implementation; apps gained
  `zx_text_draw`/`zx_surface_fill`/`zx_color_pack`.
- **Startup**: the desktop is launched from the user shell (`DESKTOP.ELF`), a
  controlled manual path; automatic session startup would need init/session
  management redesign (documented finding). Recovery: quitting the desktop
  returns to the shell; a compositor failure ends the session without a panic.
- **Screenshots**: ten runtime captures in `artifacts/M7.3.5/screenshots/`.
## Build status

- `.\build.ps1` - **passing**. Produces
  `build/esp/EFI/BOOT/BOOTX64.EFI` (225,280 bytes, PE32+, EFI application,
  entry `efi_entry`), `build/user/hello.elf` (13,040 bytes),
  `build/user/init.elf` (9,112 bytes) and `build/zenox.iso` (8,624,128 bytes).
- Toolchain: Clang 23.1.7, NASM 3.02, lld-link 23.1.7, QEMU 11.2.0, Python 3.15.

## Test results (verified)

| Configuration | Result |
|---|---|
| ESP, 256 MiB | **48/48 boot checks**, 54/54 self-tests |
| ISO, 256 MiB | **48/48 boot checks**, 54/54 self-tests |
| ESP, 2048 MiB | **48/48 boot checks**, 54/54 self-tests |
| ESP, 5120 MiB (RAM above 4 GiB) | **48/48 boot checks**, 54/54 self-tests |
| ESP, `-smp 2` | **48/48 boot checks**, 54/54 self-tests |
| ESP, `-cpu max` | **48/48 boot checks**, 54/54 self-tests |

The 54 kernel self-test suites include strings, framebuffer, PMM, heap
(slab/large/aligned/free/reuse/double-free), IDT (256 gates), timer rate
accuracy (APIC vs PIT), RTC, CPUID/TSC, COM1/i8042, paging, protection and
fault recovery, ACPI, APIC + vector registry, SMP topology, kernel threads,
preemptive round-robin, sleep/wake, mutex, wait queue/lost wakeup, process
isolation, TSS + IST privilege infrastructure, system calls + user pointers,
ELF64 loader + validation, ring-3 user mode + process lifecycle, simultaneous
user processes, syscall fuzzing, privilege/return-context validation, process
lifecycle stress, concurrency soak, block storage + virtio-blk, partition tables (GPT/MBR), VFS + FAT12/16/32,
file descriptors + file syscalls, file lifecycle + ENOSPC + fd limits, block flush +
write ordering, directories (mkdir + extension), unlink + rmdir, rename (file + directory), arbitrary truncation, long file names (write path),
filesystem integrity checker, VFS hardening, filesystem stress + integrity,
ELF execution from VFS, process lifecycle + wait, arguments + environment, user-space runtime, pipes + IPC, framebuffer manager + formats, rendering primitives, back buffer + presentation + damage, terminal core + console backend, rendering benchmarks, and the C++ runtime.

## Verified limitations

- **TSC-deadline**: implemented and detected, but QEMU TCG (even `-cpu max`)
  does not expose the CPUID feature, so only the periodic-LAPIC fallback could
  be exercised. Real hardware or KVM is required to test the deadline path.
- **Legacy PIC boot**: cannot be boot-tested under OVMF because the firmware
  itself requires the local APIC (`-cpu qemu64,-apic` and `-machine
  q35,acpi=off` both fail before reaching the kernel). The PIC registration
  path is unit-tested instead.
- HPET is discovered and validated but not yet used for timekeeping.
- x2APIC is detected but not enabled; no MSI/MSI-X, no IPIs.
- Secondary processors are parked; ZenoxOS executes on one CPU.

## Bugs found and fixed

**M0**: OVMF pflash hang on `pc`; GDT segment-selector bug; serial burst loss;
test assertion bugs.

**M1**: C++20 volatile increment warning.

**M2**: framebuffer and RAM mappings missing `PTE_WRITE`; writable kernel pages
missing `PTE_NX`; PMM bitmap placed at physical address 0 masquerading as NULL.

**M3**: none open. Improvements made during the milestone: calibration moved to
a polled PIT window (independent of interrupts and more accurate), and the
panic path de-duplicated on serial.

**M4 stages 1-4**:

- `thread_switch` preserved only six registers, but the Windows x64 ABI also
  treats RDI and RSI as callee-saved; a live local was corrupted into a
  trap-flag value, causing a #DB panic in `thread_sleep`.
- PIT channel 0 in mode 3 generated two IRQs per period through the I/O APIC,
  halving the measured TSC clock; mode 2 (rate generator) is now used.
- The APIC timer was calibrated in a busy-wait window but runs in the hlt
  regime under emulation; calibration now waits on PIT interrupts with `hlt`.
- A thread woken from sleep could wait up to a full time slice; the idle thread
  now reschedules immediately when something wakes.
- User mappings had no U/S bit on intermediate page-table entries, so no page
  would have been user-accessible; fixed in table creation and splitting.
- The process-isolation test's PMM baseline raced with the reaper freeing
  earlier threads' stacks; the test now waits for the system to quiesce.
- The periodic LAPIC period is now refined by counting LAPIC vs PIT interrupts
  over the same window instead of TSC deltas across `hlt`.
- `cpuid_leaf` did not preserve RBX. CPUID clobbers it and the Windows x64 ABI
  treats it as callee-saved, so the caller's vendor-string bytes became a bogus
  pointer and caused a page fault.
- The SYSCALL test helper clobbered RDI/RSI (also callee-saved) while passing
  syscall arguments, corrupting its caller.
- The timer accuracy self-test compared against the TSC while the LAPIC rate
  depends on vCPU scheduling under emulation; it now compares APIC ticks to
  PIT ticks, which are affected equally.
- User ELF segments shared a page between the RX and R segments, which the
  loader's no-shared-page policy rejects; `user/user.ld` now page-aligns
  segments.
- NASM's `sysret` encodes the 32-bit compatibility form, truncating RIP to
  ECX; the 64-bit form is emitted explicitly (REX.W).
- `STAR[63:48]` was set to 0x18, selecting the wrong CS/SS for SYSRET; the
  GDT layout requires 0x10.
- The ELF rollback assertion counted only data pages, but page tables remain
  allocated until process exit; it now verifies the mappings directly.

**M4 stage 6**:

- The user program's inline `syscall` wrapper did not declare the ABI-clobbered
  argument registers as clobbered; the compiler kept a live pointer in R8 and
  the program wrote through NULL. Fixed with read-write register operands.
- The kernel-controlled stop flag for the spinner processes was in the same
  word the spinner increments (check/write race); the flag now lives in a
  separate word of the private page.
- The simultaneous-execution test sampled before the new threads had entered
  their address spaces; it now settles one tick first.
- The soak initially spawned only microsecond-long processes and never proved
  ring-3 preemption; it now mixes in normal user programs that stay runnable.

**M5 stage 1**:

- 32-bit PCI BAR sizes were not truncated to 32 bits, producing absurd sizes
  and a failed BAR mapping (the 64-bit BAR was correct).
- The virtio capability walk tried to map the type-5 PCI-config-access
  capability's I/O BAR; only capability types 1-4 are MMIO regions.
- The block test detail labelled deliberately rejected requests as "errors";
  the block layer now accounts rejected requests separately from device errors.

**M5 stage 2**:

- The virtio driver was capped at two devices; raised to four so the raw,
  GPT, MBR and corruption-vector disks can all be attached.
- GPT header CRC32 was computed over the parsed struct copy instead of the
  sector buffer, so every valid GPT was rejected.
- Fixture bug: GPT entries were written through bytearray slices (copies), so
  the table was empty although its CRC was valid.
- Fixture bug: FAT32 BPB fields were overwritten by the FAT12/16 extended-BPB
  layout.
- Fixture bug: the "inconsistent backup" case was actually invalid; both GPT
  copies are now individually valid but disagree.
- Fixture bugs: short-name/LFN generation for `.`/`..` and LFN detection.
- Test bug: the VFS test expected the root mount to be unmountable.
- Test robustness: the soak's time-boxed loop was timing-sensitive; it now
  targets a spawn count with a generous bound.

**M5 stage 3**:

- `fd_alloc` takes an additional reference to the VFS file, but `SYS_OPEN`
  never released the opener's reference: every opened-and-closed file leaked
  one reference and its VFS slot. Found by the process-descriptor cleanup test.
- `close()` on an invalid descriptor returned `EINVAL` although the ABI
  documents `EBADF`; the syscall wrapper now maps it.
- The persistence assertion compared 9 bytes against a 10-byte marker (test
  bug; the filesystem write and remount read-back were correct).

**M6.5**:

- `sys_spawn` treated `copy_user_string`'s integer status as a boolean, so a
  *successful* string copy was rejected and external commands could never run.
- The user `printf` did not consume length modifiers (`%ld`, `%lu`, `%zu`) and
  printed them literally.
- The VFS test tried to mount `/` again after the boot launcher had already
  mounted it (expected ENOSYS, got EBUSY); it now uses a free path.

**M6.6**:

- The fd model change (0-2 are typed console entries) invalidated two fuzz
  expectations that assumed fd 0/2 were closed; the tests now use a closed fd
  for EBADF and expect EFAULT for a bad pointer on a console fd.
- The pipeline interpreter checked "built-in in pipeline" before validating
  every stage, so `echo hi |` reported the built-in error instead of the
  trailing-pipe syntax error. Syntax is now validated first.
- `strstr` was missing from the kernel string library and `ZX_EPIPE` from the
  user ABI header.

**M6.6.1 (IPC audit)**:

- `SYS_PIPE` leaked the pipe object when the read descriptor could not be
  allocated (descriptor-table exhaustion); it is now abandoned explicitly.
- Descriptor arguments were narrowed to 32 bits before validation, so a value
  like `0x100000003` acted on fd 3 for `close`, `read`, `write`, `seek`,
  `getdents` and `dup2`; all now return `EBADF` for wide values.
- `dup2(fd, fd)` was already correct; explicit kernel and ring-3 tests were
  added, together with pipe-pool reuse tests.

**M5 stage 4.2**:

- `__chkstk` was a no-op, so a large stack frame could skip over the guard page
  and silently corrupt memory below it (stack-clash). It now probes every page
  the frame spans. The first fix clobbered RAX, which the Windows ABI requires
  the probe to preserve; corrected.
- Test bugs in the small-FAT12 block: the filler was created after the root was
  already full; the ENOSPC rollback frees clusters so a later mkdir can succeed;
  and the expected root-full failures were treated as errors.

**M5 stage 4.3**:

- Two test-side reference leaks: after `fd_alloc` took its reference, the
  tests never released the opener's reference, so VFS file objects stayed
  open and `/f12` could not be unmounted. Both call sites now release it; the
  kernel's own reference handling was already correct.

## Other known limitations

- Identity-mapped kernel only; no per-process address spaces, user mode or
  copy-on-write.
- Empty slab pages are not reclaimed; the heap is not IRQ-safe.
- No 1 GiB pages, swap, page cache or demand paging.
- Fault recovery only for explicit probes; other kernel faults are fatal.
- Threads have no priorities, no per-thread FPU state, no console
  serialization and no explicit join (see `docs/scheduler.md`).
- Processes are address-space containers: no user mode, fork/exec, IPC, file
  descriptors or exit status yet (see `docs/processes.md`).
- Storage: one in-flight request, no flush/barrier, polled completions, modern
  virtio-pci only (see `docs/storage-architecture.md`, `docs/virtio-blk.md`).
- Partitions: no extended-MBR (EBR) chain, no table creation/resizing.
- VFS/FAT: read-only, no permissions/symlinks/timestamps, dentries are only
  reclaimed on unmount, no VFS lock (single-threaded use), FAT writes and file
  syscalls are not implemented yet (see `docs/vfs-architecture.md`,
  `docs/fat-filesystem.md`).
- Syscalls: no file-descriptor table, no blocking I/O, and user-pointer
  validation assumes the address space is not concurrently modified. No
  `swapgs` or per-CPU GS yet (see `docs/syscalls.md`, `docs/cpu-privileges.md`).
- User processes: one thread per process, no fork/exec, argv or environment,
  no fd table, signals or parent/child model; a fixed 4-page user stack; no
  demand paging, PIE, dynamic linking or TLS; XMM state is not cleared on
  ring-3 entry (the kernel never uses SSE, so no kernel XMM data exists to
  leak). See `docs/user-mode.md`.
- The `tools/ovmf` blobs are unused and can be removed after review.

## M4 Stage 6 summary

Verification and hardening only - no new subsystem. Added five self-tests
(simultaneous user processes, syscall fuzzing, privilege/return-context
validation, process lifecycle stress, concurrency soak), fixed test and user
program defects, and produced the release audit. Full evidence is in
`docs/stage6-verification.md`.

## M5 Stage 4.4 - proposed, awaiting authorization

Stages 4.1-4.3 are complete. Proposed Stage 4.4:

1. **Rename** and long-name (LFN) creation *and* deletion, plus arbitrary
   truncation.
2. **Deferred reclamation** so open files can be unlinked safely (reference
   counted inodes).
3. **Crash testing**: power-cut the guest mid-write and validate the
   documented recovery limits (leak detection, fsck-style checks); never claim
   journaled consistency.
4. **AHCI driver** as a second block backend on the same matrix.
5. **Ring-3 user shell** over the file syscalls, beside the kernel shell.

Exit criteria: the storage stack supports create/write/mkdir/remove/rename
with validated durability limits, two independent block drivers, and a user
shell.

## Dependencies

- LLVM/Clang + lld-link, NASM, QEMU (with its OVMF code image), Python 3, Git.

## Language policy

Existing kernel code is mostly C11 + NASM. Since M1, new kernel components may
be C++20 under the freestanding policy in `docs/cpp-freestanding-plan.md` (no
hosted library, exceptions or RTTI). `timer` is the verified pilot conversion;
migration is incremental and always tested.
