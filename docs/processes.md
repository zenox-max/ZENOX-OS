# ZenoxOS Processes and Address Spaces

Status: M4 Stage 3 complete. Processes are kernel-mode address-space
containers; user mode, syscalls and ELF loading are Stages 4-5 (not started).

## Model

- A process owns a private 4-level address space (PML4) with a shared kernel
  half and a private user half.
- `PROCESS_MAX` = 8 process slots in a static table (`src/process.c`).
- Process 0 is the kernel process: it uses the master PML4 created at boot and
  is never destroyed.
- Threads, not processes, are the scheduling unit. A thread carries a `cr3`
  field naming the address space it runs in. Stage 3 does not yet create
  threads inside processes; the shell thread switches address spaces
  explicitly while running the process tests.

## Address-space layout

```
0x0000000000000000  identity-mapped kernel/physical address space (shared)
   ...              RAM descriptors, framebuffer, LAPIC/IOAPIC, image W^X
0x0000400000000000  private user window, 1 TiB (PML4 entries 128-129)
   ...              per-process mappings, PTE_USER
0x0000800000000000  non-canonical / unused
```

- 64 TiB was chosen because it is above the PMM's 64 TiB physical sanity cap,
  so the user window can never collide with the identity map, and it is well
  inside the 128 TiB lower canonical half.
- The kernel PML4 entries are copied into every process PML4; the user window
  entries are zeroed. Kernel page tables are therefore shared, not duplicated.

## Privilege bits

- Kernel mappings have U/S = 0 at every level.
- Process mappings set `PTE_USER` on the leaf **and** on every intermediate
  table entry (x86 requires U/S = 1 at all levels for user access). This was
  caught by the process self-test.
- Today the kernel runs in ring 0, so U/S does not yet restrict the kernel.
  It becomes an isolation boundary when user mode arrives in Stage 5. The
  self-test verifies the bits are correct now: process pages report
  `user=1`, kernel text reports `user=0`.

## Creation

`process_create(name)`:

1. Take an interrupt-disabled critical section.
2. Find a free PCB slot.
3. `paging_create_address_space()` allocates a zeroed PML4 page and copies
   every master PML4 entry except the user window.
4. Assign a pid, name and READY state.

Failure leaves the slot free (the PML4 is not allocated if the PMM is out).

## Mapping

`process_map_page(p, va, flags)`:

- Rejects addresses outside the user window or unaligned.
- Allocates one zeroed page from the PMM.
- Maps it at `va` with `flags | PTE_USER` in the process PML4.
- Tracks `mapped_pages` in the PCB.

Page tables for the user window are allocated from the PMM on demand and are
owned by the process.

## Switching

- `process_enter(p)` sets the calling thread's address space
  (`thread_set_address_space`) and loads CR3 (immediate TLB flush).
- The scheduler switches CR3 whenever the next thread's `cr3` differs from the
  active one, so preemption can never resume a thread in the wrong address
  space.
- CR3 switching is safe because the kernel half is shared: code, stacks, the
  PMM bitmap, the heap and the interrupt tables stay mapped in every space.

## Termination and ownership

`process_exit(p)`:

- Refuses the kernel process.
- If the calling thread is running in `p`'s address space, it first switches
  back to the kernel process.
- `paging_destroy_address_space()` walks only the user window: every mapped
  leaf page (4 KiB, 2 MiB or 1 GiB, defensively) is returned to the PMM, then
  the page tables, then the PML4 itself.
- The PCB is cleared and the slot becomes reusable.

There is no page sharing between processes in Stage 3, so every page in the
window is owned by exactly one process. If sharing is introduced later
(copy-on-write, shared memory), the destruction path must gain reference
counts first.

## Isolation evidence

The `process isolation` self-test:

- Maps the same virtual address in two processes and writes different values;
  switching address spaces returns each process's own value.
- Maps a page only in process A; reading that address in process B raises a
  page fault at the expected address, which is recovered and reported.
- Verifies user pages are `user=1, write=1, exec=0` and kernel text is
  `user=0, exec=1` in a process address space.
- Rejects a mapping outside the user window.
- Verifies the PMM free-page count returns to its baseline after both
  processes are destroyed.

## Known limitations

- No user mode yet: a ring-0 kernel thread can still access every address
  space, so "cannot access kernel memory" is only enforced bit-wise, not by
  privilege, until Stage 5.
- Processes are not scheduled as units; there is no process scheduler, no
  thread ownership inside a process and no `fork`/`exec`.
- No file descriptors, IPC, signals or exit status (Stage 5 adds termination
  and status).
- Address-space destruction assumes the process is not concurrently running
  on another thread/CPU; SMP is parked.
- No page sharing or copy-on-write.

## Next

Stage 4: TSS/IST, SYSCALL/SYSRET, a documented syscall ABI, registration and
dispatch, user-pointer validation and privilege transitions - awaiting
authorization.
