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
- **M1 - C++ freestanding foundation**: complete. C++20 flags, minimal runtime,
  `timer` pilot conversion, C++ self-test.
- **M2 - paging and memory protection**: **complete**.

## M2 summary

- **PMM**: the bitmap now covers the whole firmware-reported RAM extent (not
  just 4 GiB), is sized and hosted dynamically in conventional RAM, uses a
  rotating first-fit hint, reserves the firmware's live page tables, and has a
  documented static 4 GiB fallback.
- **Paging**: 4-level page tables, 4 KiB and 2 MiB pages, map/unmap/protect/
  query/translate, page-table allocation and reclamation, TLB invalidation.
- **Protection**: NX enabled, CR0.WP enabled, W^X enforced on the kernel image
  (RX text, R/NX rodata, RW/NX data and bss), all other RAM RW/NX, framebuffer
  RW/NX, stack guard page unmapped.
- **Heap**: slab caches for 16..1024 bytes plus page runs for large
  allocations, `kmalloc`/`kzalloc`/`kmalloc_aligned`/`kfree`, double-free and
  invalid-free detection, statistics, and C++ `new`/`delete` wired to it.
- **Faults**: detailed #PF diagnostics (CR2, decoded error bits, cause,
  guard-page hint, registers, CR3) and recoverable fault probes for tests.
- **Diagnostics**: new `memmap` shell command; `mem` reports the addressable
  limit, bitmap, firmware tables and heap state.

## Build status

- `.\build.ps1` - **passing**. Produces
  `build/esp/EFI/BOOT/BOOTX64.EFI` (57,344 bytes, PE32+, EFI application,
  entry `efi_entry`) and `build/zenox.iso` (8,499,200 bytes).
- Toolchain: Clang 23.1.7, NASM 3.02, lld-link 23.1.7, QEMU 11.2.0, Python 3.15.

## Test results (verified)

| Test | Result |
|---|---|
| `python tools\test_boot.py` (ESP, 256 MiB) | **17/17 checks passed** |
| `python tools\test_boot.py --iso` | **17/17 checks passed** |
| `python tools\test_boot.py --memory 2048` | **17/17 checks passed** |
| `python tools\test_boot.py --memory 5120` (RAM above 4 GiB) | **17/17 checks passed** |
| Kernel `selftest` | **12/12 suites passed** |
| `python tools\validate_skills.py` | 20 skills valid |

The kernel self-tests now cover: strings, framebuffer geometry, PMM, heap
(slab/large/aligned/free/reuse/double-free), IDT, PIT timer, RTC, CPUID/TSC,
COM1/i8042, virtual memory and page tables (map/query/translate/protect/unmap,
2 MiB split, table reclamation), memory protection and fault recovery (W^X
image, NX exec blocked, read-only write blocked, guard page), and the C++
freestanding runtime.

## Bugs found and fixed

**M0**

1. OVMF 4 MiB pflash hang on the default `pc` machine - fixed with `q35`.
2. `gdt_flush` loaded data segment registers with the code selector - fixed.
3. Serial burst loss (IRQ edge plus Windows stdio) - fixed with an IIR drain,
   polling fallback, ELCR configuration and a TCP serial harness.
4. Wrong RTC and keyboard test assertions.

**M1**

5. C++20 deprecation of `++` on a volatile object in `timer.cpp`.

**M2**

6. Framebuffer identity mapping lacked `PTE_WRITE` (found by the new panic
   diagnostics: CR2 in the framebuffer, error code 3).
7. RAM identity mapping lacked `PTE_WRITE` (found by the PMM self-test).
8. Writable kernel image pages were mapped without `PTE_NX`, violating W^X
   (found by the new protection self-test).
9. The PMM bitmap was placed at physical address 0, which is indistinguishable
   from NULL; the fallback silently clamped the allocator to 4 GiB while stats
   claimed a dynamic bitmap. Found by the 5 GiB boot test; fixed by skipping
   address 0 and by clearing the dynamic flag in the fallback.

## Known bugs / limitations

- Identity-mapped kernel only: no higher-half kernel, no per-process address
  spaces, user mode or copy-on-write.
- Empty slab pages are not returned to the PMM yet.
- The kernel heap is not IRQ-safe.
- No 1 GiB pages; no swap, page cache or demand paging.
- Fault recovery is available only to explicit probes; all other kernel faults
  are fatal by design.
- Serial bulk paste is bounded by the 128-event RX ring.
- The `tools/ovmf` firmware blobs are unused (QEMU's firmware is used) and can
  be removed after review.

## Next milestone (M3) - proposed, awaiting authorization

Platform and interrupt-controller modernization:

1. ACPI table parsing (MADT, FADT, HPET) with validated structures.
2. Local APIC + IOAPIC instead of the 8259 PIC; per-vector routing and EOI.
3. TSC-deadline or APIC timer and a tickless idle design.
4. SMP discovery and AP bring-up groundwork (no scheduler yet).
5. Keep the boot tests green on ESP, ISO, 2 GiB and above-4 GiB guests.
6. Document the vector registry and measured interrupt latency.

Later: processes and syscalls (M4), storage and VFS (M5), networking (M6),
desktop bridge.

## Dependencies

- LLVM/Clang + lld-link, NASM, QEMU (with its OVMF code image), Python 3, Git.

## Language policy

Existing kernel code is mostly C11 + NASM. Since M1, new kernel components may
be C++20 under the freestanding policy in `docs/cpp-freestanding-plan.md` (no
hosted library, exceptions or RTTI). `timer` is the verified pilot conversion;
migration is incremental and always tested, never a big-bang rewrite.
