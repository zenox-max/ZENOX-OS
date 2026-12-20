# ZenoxOS C++ Freestanding Plan

Status: **implemented in M1**. The decisions in this document are now project
policy; the implementation record at the end lists the verified evidence. The
kernel still contains mostly C11 code, migrated incrementally.

## Goal

Allow new kernel components to be written in C++ without a hosted runtime,
without exceptions or RTTI, without hidden allocations, and without breaking
the existing C code or the Microsoft x64 ABI that UEFI and NASM depend on.

## Constraints

- Freestanding (`-ffreestanding`): no hosted headers, no `main`, no C++
  standard library.
- Target `x86_64-unknown-windows-msvc` (PE/COFF, Microsoft x64 ABI).
- No red zone, no SSE/AVX in kernel code (`-mno-red-zone -mgeneral-regs-only`).
- Interrupt context rules still apply: no blocking, no allocation in IRQ.
- Existing C code compiles unchanged as C11.
- The boot test and self-tests must stay green.

## Compiler decisions

| Decision | Value | Reason |
|---|---|---|
| Driver | `clang` with `.cpp` files | file extension selects C++; the same LLVM toolchain is already installed |
| Standard | C++20 (proposed) | `constexpr`, `concepts` available without a library; revisit if the toolchain changes |
| Exceptions | `-fno-exceptions` | no unwinder or runtime; kernel must not throw |
| RTTI | `-fno-rtti` | no typeinfo runtime; `dynamic_cast`/`typeid` unavailable |
| Static guards | `-fno-threadsafe-statics` | avoids `__cxa_guard_*`; function-local statics are still discouraged |
| Destructors at exit | `-fno-use-cxa-atexit` | no `__cxa_atexit`; avoid static destructors entirely |
| Unwind tables | `-fno-unwind-tables -fno-asynchronous-unwind-tables` | no unwinder, smaller image |
| C++ headers | `-nostdinc++` | no libc++ |
| Stack protector | `-fno-stack-protector` | no `__stack_chk_fail` runtime yet |
| Builtins | `-fno-builtin` | use our own string/memory routines |

These are added to the existing flags from `build.ps1`, not substituted.

## Runtime symbols the compiler may emit

| Symbol | When | Plan |
|---|---|---|
| `operator new(size_t)` / `new[]` | any `new` | implement over `kmalloc` (16-byte aligned) |
| `operator delete(void*)` / `delete[]` | any `delete` | no-op or size-aware return to the heap once `kfree` exists |
| aligned `new`/`delete` (C++17) | over-aligned types | implement if needed; otherwise `static_assert` alignment limits |
| `__cxa_pure_virtual` | pure virtual call | provide a panic implementation |
| `__cxa_guard_acquire/release/abort` | function-local statics | avoid by policy; provide trivial guards only if the policy is relaxed |
| `.init_array` iteration | global constructors | **policy: no global constructors**; alternatively call `.init_array` explicitly in `zenox_entry` before first use |
| `__cxa_atexit`, `__dso_handle` | static destructors | avoid by policy |
| `_purecall` | MS ABI variant of pure virtual | check `llvm-nm` output and provide if emitted |
| `__chkstk` | large stack frames | already implemented in `src/arch/cpu.asm` |

The final list must be derived from the actual object files (`llvm-nm -u`), not
from assumptions.

## ABI decisions

- Microsoft x64 ABI everywhere. C++ member functions follow the same ABI; the
  C++ ABI on PE/COFF is the Microsoft C++ ABI (mangled names, vftables).
- Every symbol called from assembly or UEFI is declared `extern "C"`:
  `efi_entry`, `zenox_entry`, `isr_dispatch`, `interrupt_frame_t` callbacks.
- C headers shared with C++ get `#ifdef __cplusplus extern "C" { ... }`.
- Virtual dispatch is allowed inside the kernel, but RTTI is off and there is
  no dynamic loading, so vtables stay in the image.
- Namespaces: `zenox::` for new C++ code; no `using namespace` at file scope.

## Coding standards for kernel C++

- No exceptions, no RTTI, no iostream, no `std::` containers initially.
  Prefer explicit, allocation-aware types.
- No global objects with non-trivial constructors or destructors.
- No function-local statics in hot or IRQ-reachable code.
- `constexpr` and templates are encouraged for zero-cost abstractions; verify
  the generated size with the map file.
- RAII is fine for locks only with an explicit IRQ-state policy (the current
  `irq_save`/`irq_restore` pair must not be hidden behind a destructor that
  restores interrupts at the wrong time).
- Keep the C boundary small and documented; one language per translation unit.
- Avoid virtual destructors, `typeid`, `dynamic_cast`, `thread_local`, and
  global `new`/`delete` in interrupt context.

## Linker and build integration

- `lld-link` links mixed C and C++ objects: same command, `/nodefaultlib`,
  `/subsystem:efi_application`, `/entry:efi_entry`.
- `build.ps1` selects C flags for `.c` and C++ flags for `.cpp`; assembly is
  unchanged.
- Keep the map file and check it for unexpected runtime symbols.
- No MSVC STL, no libc++, no import library.

## Migration policy

1. Keep every existing `.c` file compiling as C11; no big-bang rewrite.
2. Add the freestanding runtime and a single C++ translation unit as a pilot
   (candidate: a console or memory helper with existing tests).
3. Verify the boot test, self-tests, symbol list and image size.
4. Only then allow new components to choose C++.
5. The shell, drivers and interrupt stubs stay in C/asm until individually
   migrated with tests.

## Verification for M1

- `.\build.ps1` links C and C++ together with no undefined symbols
  (`llvm-nm -u` on each object and on the final image).
- `python tools\test_boot.py` passes (ESP and ISO).
- `selftest` passes; add a C++-specific self-test (a class with a vtable, a
  template instantiation, `operator new`).
- Image size delta recorded in the map and in `docs/`.
- No `.init_array` entries unless the policy is explicitly changed.
- Confirm there is no exception/unwind data in the C++ objects.

## Risks

- Hidden runtime calls that only appear at link time.
- Code bloat from templates and vtables in a 44 KiB image.
- Subtle ABI mismatches at the C/assembly boundary.
- Global constructor ordering and static destruction.
- Overuse of C++ features that require a runtime we do not have.

## Decisions requested before M1 starts

1. Approve C++20 and the flag set above.
2. Approve "no global constructors" (recommended) versus explicit
   `.init_array` invocation.
3. Approve Microsoft x64 ABI only (no syscall/other ABI work in M1).
4. Choose the pilot module.

## M1 implementation record (approved and completed)

Decisions: C++20, no global constructors, Microsoft x64 ABI only, pilot module
`timer`.

Implemented:

- `build.ps1` compiles `.c` files as C11 and `.cpp` files as C++20 with the
  agreed flags (`-fno-exceptions -fno-rtti -fno-threadsafe-statics
  -fno-use-cxa-atexit -nostdinc++`), linked by the same `lld-link` invocation.
- `src/cpp_runtime.cpp`: global `operator new/new[]/delete/delete[]` (sized and
  unsized) over `kmalloc`, `__cxa_pure_virtual` (panic), and single-threaded
  `__cxa_guard_acquire/release/abort`.
- `src/timer.cpp`: the pilot conversion. Public C ABI preserved via
  `extern "C"` guards in `timer.h`; internal state in an anonymous namespace
  with `constexpr` constants.
- `src/cpp_selftest.cpp`: vtable/virtual dispatch, template instantiation,
  `constexpr`/`static_assert`, scalar and array `new`/`delete`.
- `cpp_selftest` is part of the shell's `selftest` command.

Verification evidence:

| Check | Result |
|---|---|
| `.\build.ps1` | passes, image 44,032 -> **44,544 bytes (+512)** |
| `llvm-nm -u` on C++ objects | only `kmalloc`, `kprintf`, and global operator new/delete |
| PE sections | `.text`, `.rdata`, `.data` only - no `.pdata`, `.xdata`, `.init_array` |
| `python tools\test_boot.py` | 16/16 checks passed |
| `python tools\test_boot.py --iso` | 16/16 checks passed |
| Kernel `selftest` | **10/10 suites passed** (was 9) |

Open items for later milestones:

- `operator delete` is a no-op until the heap gains `kfree`.
- Guard functions assume a single thread; revisit when the scheduler lands (M4).
- Aligned/nothrow `new` overloads are not provided until code needs them.
- Global constructors remain forbidden; if that policy changes, `.init_array`
  must be invoked explicitly in `zenox_entry`.
