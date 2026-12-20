# ZenoxOS Memory Layout

Status: kernel 0.1.0. All numbers are measured on QEMU 11.2 + OVMF (q35) unless
marked as a design limit.

## Execution environment

- No paging changes are made. The firmware's identity map remains active, so
  every pointer in the kernel is a physical address (`phys == virt`).
- Physical RAM above 4 GiB is not managed yet (the PMM bitmap covers 4 GiB).
- One address space, ring 0 only. There is no user/kernel split or protection.

## Address space sketch (example run, 256 MiB guest)

Exact addresses vary with firmware version and guest RAM. Never hardcode them.

```
0x00000000'00000000
    low firmware / option ROM / EBDA
   ... kernel image, stack and static data are allocated by OVMF ...
    e.g. image base 0x0DA64000, firmware stack around 0x0FB47000
0x00000000'80000000  QEMU std VGA framebuffer (MMIO, 1280x720x4 ~ 3.6 MiB)
   ... PCI MMIO hole ...
   top of RAM, then the OVMF code region below 4 GiB
0x00000001'00000000  end of the PMM's managed range (4 GiB)
```

The framebuffer is memory-mapped I/O, not usable RAM. It must never be handed
to the page allocator.

## From UEFI memory map to the page allocator

`pmm_init()` starts with every page marked used and releases only:

| UEFI type | Policy |
|---|---|
| `EfiConventionalMemory` | released to the PMM |
| `EfiBootServicesCode` | released (no Boot Services remain) |
| `EfiBootServicesData` | released (no Boot Services remain) |
| `EfiLoaderCode` / `EfiLoaderData` | retained - holds the kernel image, stack and static buffers |
| `EfiRuntimeServicesCode/Data` | retained - firmware may still need them |
| `EfiACPIReclaimMemory` / `EfiACPIMemoryNVS` | retained - ACPI tables are kept |
| `EfiReservedMemoryType` | retained |
| `EfiMemoryMappedIO` / `MMIO_Port` | retained |

Pages beyond 4 GiB are counted in the firmware-map statistics but cannot be
released because they are outside the bitmap.

## Physical page allocator (PMM)

- One bit per 4 KiB page, 1 = used, 0 = free.
- Bitmap: `PMM_MAX_PAGES = 1 << 20` pages = 4 GiB -> **128 KiB** static array.
- PFN 0 is never allocated.
- First-fit contiguous allocation; every returned page is zeroed.
- `pmm_free_pages` validates alignment and only frees pages that were allocated.
- Statistics: managed, free, in use, live allocations, peak, failures.

## Kernel heap

- `kmalloc` is a bump allocator: 16-byte aligned, never freed, no `kfree`.
- It requests page chunks from the PMM on demand and never returns them.
- Suitable for long-lived kernel objects only. A real allocator (slab/buddy) and
  a reclaim path are future work.

## Static footprint (kernel)

| Item | Size |
|---|---|
| EFI image on disk | 44,032 bytes (~43 KiB) |
| PMM bitmap | 128 KiB |
| IDT | 4 KiB (256 gates, 48 populated) |
| 8x16 font | 4 KiB |
| GDT | 5 descriptors |
| Serial RX ring | 128 events |
| Keyboard queue | 64 bytes |
| UEFI memory-map buffer (`boot.c`) | 128 KiB |

The kernel stack is the firmware-provided stack; there is no guard page yet.

## Measured usage

At **2048 MiB** guest RAM:

```
Conventional RAM   : 1994.5 MiB   (510592 pages)
Managed by ZENOX   : 2041.4 MiB   (522618 pages, incl. reclaimed boot services)
Free               : 2041.4 MiB
In use             :    0.0 MiB   (no PMM allocations at the prompt)
```

At **256 MiB** guest RAM: 249.4 MiB managed, 63,867 pages free.

Notes:

- "In use" counts PMM allocations only. The kernel image and stack live in
  LoaderCode memory, which is outside the managed set, so it does not appear
  there.
- The "Firmware map total" reported by `mem` (about 14.6 GiB at 2 GiB RAM) is
  the sum of *all* descriptor ranges, including the PCI MMIO hole and reserved
  regions. It is not usable RAM; conventional RAM is the meaningful number.

## The 2 GB target

The base kernel uses well under 50 MiB of actual RAM (the image plus static
tables plus a few heap pages), and OVMF reserves roughly 40-50 MiB during boot.
2 GiB is comfortably supported and was verified end to end by the boot test.
The hard part comes later: a browser engine, Wine prefixes and an Android
runtime can each consume hundreds of MiB to a GiB. They must remain optional,
lazily loaded components with per-component budgets (`docs/` and the
`low-resource-optimization` skill).

## Known limits

- 4 GiB physical ceiling for allocation.
- No virtual memory, no page protection, no copy-on-write, no swap.
- No page cache, no slab, no per-process address spaces.
- No NUMA or memory hotplug support.

## Roadmap

1. Build kernel page tables and a higher-half mapping with W^X.
2. Move the heap to a slab allocator and add guard pages.
3. Per-process address spaces and copy-on-write.
4. Reclaimable caches, then swap/zram on the distribution track.
