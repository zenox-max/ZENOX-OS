# ZenoxOS Memory Layout

Status: kernel 0.1.0 with M2 paging and protection. Describes the independent
kernel research track. Numbers are measured in QEMU 11.2 + OVMF (q35).

## Execution environment

- x86-64 long mode, ring 0, one CPU, one address space.
- **4-level paging** with the kernel's own PML4, built during boot.
- **Identity mapping**: virtual address == physical address for all mapped
  memory. There is no higher-half kernel and no per-process address space yet.
- `EFER.NXE` enabled, `CR0.WP` enabled.
- No user mode, no copy-on-write, no swap, no page cache.

## Address-space layout

Exact addresses vary per run (firmware decides where to load the image). The
model is:

```
high canonical
   ...
   [ kernel image          ]  loaded by OVMF (could even be above 4 GiB)
   [ kernel stack 64 KiB   ]  .bss, RW/NX
   [ guard page 4 KiB      ]  NOT PRESENT (stack overflow trap)
   [ other kernel .bss/.data]  RW/NX
   [ kernel .rodata        ]  R/NX
   [ kernel .text          ]  RX
   ...
   [ PCI MMIO hole         ]  mostly unmapped
   [ framebuffer @ 0x80000000 ] RW/NX (QEMU std VGA, 1280x720x4)
   [ low RAM               ]  RW/NX identity map
0x0
```

- Every RAM descriptor from the firmware map is identity-mapped read/write and
  non-executable. This includes memory above 4 GiB when the machine has it.
- The framebuffer is mapped read/write, non-executable. Its cache attributes
  come from the firmware's MTRR setup; no PAT override is applied.
- The LAPIC page (MADT base, normally `0xFEE00000`) and each I/O APIC page are
  mapped read/write, non-executable by `apic_init()` after paging is active.
  The HPET is discovered but not mapped (it is not used yet).
- The kernel image is re-protected page by page from the PE section table:
  executable sections are RX, writable sections RW/NX, everything else R/NX.
  W^X is enforced: a page that is both writable and executable in the PE
  metadata is forced read-only executable.
- The 4 KiB page below the kernel stack is unmapped as a guard page.
- Kernel mappings are shared by every address space; each process has a
  private 1 TiB user window at 64 TiB (`PAGING_USER_BASE`, PML4 entries
  128-129) with `PTE_USER` set at every level (`docs/processes.md`).
- In a user process the window holds the ELF segments (user RX / R / RW-NX),
  a 4-page user stack at the top and a per-process canary page below it. User
  pages are `U/S = 1`; kernel mappings are `U/S = 0` (`docs/user-mode.md`).
- Nothing else is mapped: no arbitrary MMIO, no device memory beyond the
  framebuffer, LAPIC and I/O APIC pages.

Page-table pages themselves live in ordinary RAM and are identity-mapped.

## Paging interface (`src/paging.h`)

| Function | Purpose |
|---|---|
| `paging_init(boot)` | Build the address space, protect the image, arm the guard, load CR3 |
| `paging_map(va, pa, size, flags)` | Map a range; uses 2 MiB pages when aligned, splits as needed |
| `paging_unmap(va, size)` | Unmap a range and reclaim empty page tables |
| `paging_protect(va, size, flags)` | Change permissions (splits 2 MiB pages when necessary) |
| `paging_query(va, &flags)` | Effective present/write/exec/huge/physical |
| `paging_translate(va, &pa)` | Virtual to physical |
| `paging_stats(&stats)` | Mapped pages, table pages, splits, unmaps |

Implementation notes:

- 4 levels: PML4, PDPT, PD, PT; 4 KiB and 2 MiB pages. 1 GiB pages are not
  created and are rejected if encountered in an upper level.
- Page tables come from the PMM, zeroed, and are returned to the PMM when an
  unmap leaves a table empty.
- TLB maintenance uses `invlpg` per changed page.
- Every mapping failure is explicit (returns false); nothing is silently
  ignored.

## Physical page allocator (PMM)

- One bit per 4 KiB page, 1 = used.
- The bitmap is **sized from the firmware map**, not fixed: it covers every
  RAM-like descriptor (conventional, loader, boot services, runtime services,
  ACPI), so machines with RAM above 4 GiB are fully managed. A 64 TiB sanity
  cap protects against absurd firmware values.
- The bitmap is placed in the first suitable Conventional region that does not
  start at physical address 0, and is never handed out. If no region fits, a
  static 128 KiB bitmap manages the first 4 GiB and `mem` reports the fallback.
- Allocation: first-fit with a rotating hint, contiguous runs, pages zeroed
  before return. Freeing validates alignment and only clears allocated bits.
- The firmware's live page tables are walked through CR3 at init and reserved,
  so they cannot be recycled before the kernel switches address space.

## Kernel heap

- Slab caches for 16, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768 and 1024
  byte payloads; one page per slab, objects carved from it.
- Larger allocations get a run of pages.
- Each allocation has a 16-byte header (magic, kind, class/alignment, size,
  page count or offset) immediately before the payload. Payloads are 16-byte
  aligned; `kmalloc_aligned` supports larger power-of-two alignments.
- `kfree` validates the header, detects double frees and invalid frees, and
  returns slab objects to their cache or pages to the PMM.
- Empty slabs are not returned to the PMM yet (documented limitation).
- The heap is **not IRQ-safe**; allocate only from kernel/process context.
- C++ `operator new/delete` use `kmalloc`/`kfree`.

## Kernel stack

- Defined in `src/arch/entry.asm`: a 4 KiB guard page followed by a 64 KiB
  stack. `zenox_entry` switches from the firmware stack to this stack before
  entering C.
- The guard page is unmapped once paging is active; a stack overflow becomes a
  page fault at the guard address, reported with an explicit hint.
- Each kernel thread gets its own 32 KiB stack plus a 4 KiB guard page from the
  PMM (`docs/scheduler.md`); guard pages are registered so the panic path can
  name the overflowing thread.

## Measured memory

| Guest RAM | Conventional | Managed | Free | Addressable limit | PMM bitmap | Firmware tables |
|---|---|---|---|---|---|---|
| 256 MiB | 202.3 MiB | 249.3 MiB | 245.2 MiB | 256 MiB | 8 KiB | 1027 pages |
| 2048 MiB | 1994.3 MiB | 2041.3 MiB | 2037.2 MiB | 2048 MiB | 64 KiB | 1027 pages |
| 5120 MiB | 5066.3 MiB | 5113.3 MiB | - | 7168 MiB | 224 KiB | 1027 pages |

Notes:

- "Managed" includes Boot Services memory reclaimed after `ExitBootServices`.
- "Free" is taken at the prompt after the self-tests.
- The 5 GiB guest has RAM above 4 GiB and was verified to be managed (the
  addressable limit is 7 GiB because QEMU places the upper RAM window there).
- The kernel image is ~92 KiB and the static tables (IDT, font, kernel stack,
  IST stacks, TSS, bitmap fallback) are well under 400 KiB.

## The 2 GB target

The base system uses a small fraction of 2 GiB (about 4 MiB of firmware tables
plus the kernel image and a few heap pages). 2 GiB remains the supported
minimum, verified by the full boot test.

## M4 memory-baseline evidence

At 256 MiB the prompt baseline is 62,749 free pages on the default CPU
(63,773 with `-cpu max`, whose firmware reserves less). After 30 process
lifecycles the count was identical at the midpoint and the end
(`63770 -> 63770 -> 63770` in the `-cpu max` audit run), and after a 2-second
mixed soak it returned exactly to baseline. No progressive loss was observed;
see `docs/stage6-verification.md`. Compatibility runtimes, a browser or
an Android runtime will dominate future usage and must stay optional and
budgeted.

## Known limits

- Identity mapping only; no higher-half kernel or user address spaces.
- No copy-on-write, demand paging, swap or page cache.
- No 1 GiB pages.
- Empty slabs are not reclaimed.
- The heap is not IRQ-safe.
- Fault recovery is only available to the explicit probe mechanism; all other
  kernel faults are fatal.

## Roadmap

1. M3: APIC/IOAPIC, ACPI, SMP groundwork (proposed, not started).
2. Per-process address spaces with copy-on-write once user mode exists.
3. Slab reclamation and a reclaimable page cache.
