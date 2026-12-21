---
name: memory-management
description: Physical and virtual memory engineering for ZenoxOS. Covers the PMM bitmap allocator, kernel heap, future buddy and slab allocators, 4-level paging, address-space layout, page faults, protection and the 2 GB hardware target. Use when changing src/memory.c, adding paging or allocators, or diagnosing out-of-memory and corruption.
---

# ZenoxOS Memory Management

Memory is the most cross-cutting subsystem in the kernel: every driver,
filesystem, scheduler and compatibility layer depends on it. In ZenoxOS, memory
correctness is a security property, not just a performance concern.

Project context: the 2 GB figure is a minimum hardware support target, not a
memory budget. The system must stay comfortable at 2 GB and scale up.

## Current implementation (kernel 0.1.0, M2 verified)

- PMM: dynamic bitmap sized from the firmware map (covers RAM above 4 GiB),
  hosted in conventional RAM, rotating first-fit hint, zeroed pages, firmware
  page tables reserved, static 4 GiB fallback. API in `src/memory.h`.
- Heap: slab caches 16..1024 bytes plus page runs, 16-byte header with magic,
  `kfree` with double/invalid-free detection, `kmalloc_aligned`, C++
  `new`/`delete`. Empty slabs are not reclaimed yet; the heap is interrupt-safe
  (M4) through interrupt-disabled critical sections.
- Paging: 4-level, 4 KiB/2 MiB pages, map/unmap/protect/query/translate,
  page-table reclaim, `invlpg`. Kernel identity map, W^X image, NX, CR0.WP,
  guard page below the 64 KiB kernel stack. See `docs/memory-layout.md`.
- Address spaces (M4 stage 3): each process owns a PML4 that shares the kernel
  entries and has a private 1 TiB user window at 64 TiB; `PTE_USER` is set at
  every level for user pages. See `docs/processes.md`.
- Tests: selftest suites for PMM, heap, paging and protection; boot matrix at
  256 MiB, 2 GiB and 5 GiB.

## Current implementation (M7.3.1: shared memory)

- `src/shm.c`: bounded pool of contiguous PMM runs, refcounted per mapping,
  mapped into the user window as writable user pages (`U/S=1`, `NX`).
- Handles are `(generation << 32) | slot` capabilities; the generation is
  preserved across slot reuse and is never zero.
- Shared pages are owned by the object: `shm_release_process()` must run
  **before** `paging_destroy_address_space()`, or the address-space teardown
  would free pages that belong to another process.
- Single CPU: state changes run with interrupts disabled.

## Engineering responsibilities

- Consume the firmware memory map safely and own all physical frames.
- Provide page allocation with zeroing, tracking and leak accounting.
- Provide kernel object allocation (bump allocator today; slab/buddy later).
- Build and maintain page tables: kernel identity/higher-half map, MMIO
  mappings with correct cache attributes, and future per-process address spaces.
- Handle page faults: diagnose kernel faults, and later implement demand
  paging, copy-on-write and stack growth for user processes.
- Enforce W^X, user/kernel separation, NX and guard pages.
- Expose statistics used by `mem`, the status bar and the low-resource budget.

## When this skill activates

- Changes to `src/memory.c` or `src/memory.h`.
- Introducing paging, virtual address spaces, user memory or `mmap`-like APIs.
- Adding a driver that needs DMA buffers or MMIO mappings.
- OOM handling, allocator statistics, fragmentation or leak investigations.
- Any page-fault panic or suspected memory corruption.

## Required technical knowledge

- UEFI memory types and their meaning; conventional memory vs loader memory vs
  runtime services vs MMIO.
- Bitmap, free-list, buddy and slab allocators; internal vs external
  fragmentation.
- x86-64 4-level paging: PML4, PDPT, PD, PT; 2 MiB and 1 GiB pages; CR3; NX;
  PAT; cache attributes (WB, WT, UC, UC-); TLB and `invlpg`.
- Address-space layout: kernel direct map, vmalloc-style region, per-process
  user ranges, guard gaps, stack/heap separation.
- Reference counting, copy-on-write, demand paging, swap and zram (Linux track).
- DMA: coherent vs streaming, IOMMU, bounce buffers.
- Memory safety: use-after-free, double free, uninitialized memory, integer
  overflow in size calculations.

## Recommended workflow

1. Read the current allocator invariants in `src/memory.c` before changing them.
2. Decide the layer: physical frames, virtual mapping, or object allocation.
3. Write a test in the `selftest` suite first when the behavior is testable.
4. Instrument counters (free, allocated, peak, failures) before optimizing.
5. Validate with several QEMU memory sizes: 2 GB (target), 512 MB (tight) and
   4 GB+ (map descriptors above 4 GiB).
6. Stress, then run the full boot integration test.

## Implementation standards

- Zero every page before handing it to a caller; never leak previous contents.
- Track ownership: a frame is freed exactly once, by its owner.
- Use overflow-checked arithmetic for `count * PAGE_SIZE`.
- Check `count == 0`, alignment and range before touching the bitmap.
- Never assume the allocator is callable from IRQ context unless documented.
- Map MMIO with device memory attributes, never as normal WB memory.
- Mark kernel code read+execute, rodata read-only, data no-execute.
- Fail closed: on inconsistency, report and halt rather than continue.
- Keep the heap's alignment contract explicit (currently 16 bytes).

## Testing and verification

- `selftest` alloc/free round trip with content checks and statistics restored.
- Allocation of the entire free memory in small chunks, then free, to detect
  leaks and bookkeeping errors.
- Double-free and invalid-free detection tests.
- Page-fault tests once paging exists: read, write, execute on NX, user access
  to kernel memory, stack overflow into a guard page.
- Run under 2 GB and 512 MB QEMU configurations.
- Compare `mem` counters before and after workloads for leaks.
- Long soak test (idle + shell activity) to catch slow leaks.

## Common engineering mistakes

- Releasing firmware-reserved regions (runtime services, ACPI NVS, MMIO).
- Off-by-one in bitmap indexing (PFN 0 is never allocatable).
- Forgetting to zero pages, or trusting a caller to do it.
- Freeing a page that was never allocated, corrupting the free count.
- Assuming all usable RAM is below 4 GiB.
- Reusing the boot identity map forever and calling it "paging".
- Mapping everything executable, or forgetting NX on the stack.
- Ignoring TLB invalidation after changing a mapping.
- Stack overflow in the kernel because there is no guard page.
- Unbounded caches, logs or heaps that break the 2 GB target.

## Security and performance considerations

- W^X, NX, SMEP, SMAP and KPTI are memory-management features; coordinate with
  `os-security-engineering`.
- Guard pages and IST stacks for exception handling.
- Poison freed memory in debug builds; canaries around heap chunks.
- Use huge pages where beneficial, but only with correct attributes.
- Per-CPU caches and locality matter later; measure before adding complexity.
- Watermarks and graceful OOM behavior instead of a panic when user processes
  exist.

## Integration with other ZenoxOS components

- `kernel-development` - init order (`pmm_init` before allocation).
- `interrupt-management` - page-fault handler, IST stacks.
- `process-scheduling` - address spaces, kernel stacks, copy-on-write.
- `device-driver-development` - MMIO mapping and DMA buffers.
- `filesystem-engineering` - page cache and buffers.
- `low-resource-optimization` - memory budgets and pressure handling.
- `qemu-kernel-testing` - memory-size matrix.

## Documentation requirements

- Maintain an address-space layout diagram in `docs/`.
- Document allocator invariants, alignment guarantees and context restrictions.
- Record every supported memory size tested and the observed behavior.
- Any paging change must update `os-architecture` and the boot handoff docs.
