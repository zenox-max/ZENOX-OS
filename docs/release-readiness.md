# ZenoxOS Release Readiness - M6.7

Baseline: `16fb8b7` (M6.6.1). Scope: integration, regression, reliability and
release validation of M0-M6.6.1. No new operating-system features were added.

## 1. Integration audit

Inspected end to end: UEFI boot handoff, PMM/paging/heap, APIC/PIC and timer,
threads and scheduler, process creation/isolation/lifecycle, syscall dispatch
and user-access validation, ELF loading from the VFS, descriptor tables and
spawn inheritance, VFS/FAT, virtio-blk and the block layer, the user-space
runtime, the ring-3 shell, and pipes/pipelines.

**Defect found and fixed:** two competing root-filesystem mount
implementations existed - `rootfs_mount()` (boot launcher and tests, which
prefers partition 1) and `ensure_root_mounted()` in the kernel shell
(`init`/`run`, which took the first mountable partition, i.e. FAT12) - plus a
duplicated `g_init_table` declaration. All root mounting now goes through
`rootfs_mount()`; `ensure_root_mounted()` is a thin wrapper and the duplicate
table is gone.

**Integration limitations documented (not fixed, by design):**

- The VFS/FAT layer is not internally locked: concurrent filesystem access
  from several processes at once is not safe. Current tests do not exercise
  that pattern.
- The kernel `run` command spawns without waiting, so two shells can compete
  for console input.
- `SYS_SPAWN` performs disk I/O with interrupts disabled (long interrupt-off
  window), inherited from the synchronous block layer.
- Only one CPU executes code; secondary processors are parked.

## 2. Reliability and failure-path coverage

Exercised by the existing suites (all passing): invalid/corrupted ELF images
(magic, class, machine, truncated, bad entry, oversized, directory, missing),
failed process creation with page reclamation, invalid syscall numbers and
arguments, kernel and unmapped user pointers, descriptor exhaustion and
reuse, pipe exhaustion and pool recovery, filesystem errors (ENOSPC, injected
flush failures, cyclic/bad chains, malformed BPBs, corrupt GPT/MBR),
process termination with parent/child cleanup, shell recovery after failed
commands and pipelines, and clean reboot persistence.

Memory-allocation failure is tested where it is safely injectable
(oversized allocations, ENOSPC, flush errors, table exhaustion). Fault
injection inside the allocator itself is not supported - recorded as a
limitation.

## 3. Regression matrix

| Configuration | Boot checks | Kernel self-tests |
|---|---|---|
| ESP 256 MiB | 46/46 | 49/49 |
| ISO 256 MiB | 46/46 | 49/49 |
| ESP 2048 MiB | 46/46 | 49/49 |
| ESP 5120 MiB | 46/46 | 49/49 |
| SMP 2 (`-smp 2`) | 46/46 | 49/49 |
| CPU max (`-cpu max`) | 46/46 | 49/49 |

The `-smp 2` configuration only proves that a second processor does not break
boot; it is **not** proof of SMP scheduling (the APs are parked).

Same-image persistence test: PASS (create, verify, delete, rename, LFN,
truncate markers across two clean boots).

Clean rebuild from scratch (`build.ps1 -Clean`): PASS with no warnings.

## 4. Performance and resource measurements

Measured on QEMU 11.2 + OVMF (q35), 256 MiB guest, default CPU, TCG.

| Metric | Value |
|---|---|
| Kernel image `BOOTX64.EFI` | 231,936 bytes (~226 KiB) |
| Bootable ISO | 8,675,328 bytes |
| User programs | shell 32,064; libtest 35,496; init 23,208; args 23,176; cat 23,176; hello 13,040 bytes |
| Boot time to ring-3 shell | ~3.7 s |
| Boot time to kernel shell | ~5.1 s |
| Managed physical memory (256 MiB guest) | 248.7 MiB |
| Free at the shell prompt | 244.5 MiB (62,599 pages) |
| In use at the prompt | 4.2 MiB (1,083 pages, incl. firmware tables kept reserved) |
| Kernel heap at the prompt | 19 live allocations, 3 slab + 2 large backing pages |
| Process creation/teardown | 30 spawn/exit cycles, free pages 62,597 -> 62,597 -> 62,597 |
| Concurrency soak | 24 processes over 1,520 ms, 12 samples, ring-3 IRQs +127, free flat |
| Block storage workload | 16,384 sectors, 825 requests, 495,616 bytes, 8 rejected |
| Filesystem stress | 30 mixed cycles, fsck clean, heap flat |
| Pipe throughput | 64 KiB round trip in 1,647 us (~38 MiB/s, 512-byte synchronous pairs) |

The 2 GB minimum-memory target is unaffected: the system uses a few MiB at
the prompt, and the 2 GiB and 5 GiB configurations pass.

## 5. Security and correctness review

| Area | Status |
|---|---|
| Ring 0/3 boundary | User selectors, validated IRETQ entry, validated/sanitized SYSRET; ring-3 faults terminate the process, never the kernel |
| U/S page permissions | Set on every level for user pages, supervisor-only kernel mappings (tested) |
| ELF validation | Header/segment/entry/range/alignment/permission checks, rollback on failure (tested) |
| User-pointer validation | Window + live page tables + U/S + writable; **TOCTOU window remains** |
| Address-space isolation | Private PML4 per process, cross-process probes fault (tested) |
| W^X / NX | Enforced on the kernel image and ELF segments (tested) |
| Syscall argument validation | Bounded counts, lengths, descriptors; wide fd values rejected |
| Descriptor and pipe ownership | Typed entries, reference counts, pool-reuse tests |
| Filesystem bounds | BPB/chain/directory/GPT/MBR validation, corrupted fixtures rejected, fsck detects |
| Stack boundaries | Guard pages for kernel and thread stacks, `__chkstk` page probing |

This review finds no new security defect, but it is **not** a proof that the
OS is secure: there has been no formal verification, no sustained fuzzing
campaign, and no physical-hardware testing.

## 6. Known limitations

- Single CPU only; secondary processors parked; no SMP scheduling.
- No networking, graphics or desktop yet.
- VFS/FAT not reentrant under concurrent multi-process filesystem use.
- User-pointer TOCTOU window; no fault-fixup copies.
- Empty slab pages are never returned to the PMM; `malloc` is a slab + page
  run allocator without reclaim.
- FAT: no journaling (flush ordering only), LFN ASCII-only, 256 KiB executable
  limit, 8 process slots, 8 pipes of 4 KiB.
- Validated only under QEMU/OVMF; no claim of physical-hardware compatibility.
- No allocator fault injection.

## 7. Release-readiness assessment

**Ready for the next development milestone** (M7) in the QEMU/OVMF
environment: the complete M0-M6.6.1 suite passes in all six configurations,
the persistence test passes, a clean rebuild is warning-free, and the one
integration defect found (duplicate root-mount owners) is fixed and verified.

**Not ready for production or physical-hardware deployment**: single CPU, no
SMP, no networking/desktop, no hardware validation, and the documented
TOCTOU/VFS-concurrency limitations remain open. Those are M7+ items, not
regressions.
