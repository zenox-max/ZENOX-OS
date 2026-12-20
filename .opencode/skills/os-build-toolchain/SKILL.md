---
name: os-build-toolchain
description: ZenoxOS build system engineering. Covers Clang/LLVM freestanding targets, NASM, lld-link PE32+ EFI output, CMake or PowerShell build scripts, ISO/ESP generation, code signing and reproducible CI builds. Use when changing build scripts, adding sources, or diagnosing compile and link errors.
---

# ZenoxOS Build Toolchain

The build system is the contract that turns source into a bootable image.
ZenoxOS targets x86-64 UEFI first, so the toolchain must produce a valid
PE32+ EFI application with freestanding C/C++ and assembly objects.

## Engineering responsibilities

- Maintain `build.ps1` (current) and any future CMake/Ninja setup.
- Compile freestanding C and C++ for `x86_64-unknown-windows-msvc` (PE/COFF)
  or `x86_64-elf` (ELF) depending on the track.
- Assemble with NASM (`-f win64` for UEFI, `-f elf64` for ELF kernels).
- Link with lld-link (`/subsystem:efi_application /entry:efi_entry
  /nodefaultlib /machine:x64`) or ld.lld for ELF.
- Generate the FAT ESP tree, bootable ISO and installer media.
- Sign EFI binaries when Secure Boot integration is required.
- Keep builds reproducible and CI-friendly.

## When this skill activates

- Adding/removing source files or changing include paths.
- Compiler, linker or NASM flag changes.
- Link errors: unresolved symbols, `__chkstk`, `memset`, stack protector.
- ISO/ESP generation, signing or CI work.
- Cross-compilation or a second toolchain (MSVC, MinGW, WSL) is involved.

## Required technical knowledge

- Clang targets and triples; freestanding flags: `-ffreestanding`,
  `-fno-stack-protector`, `-mno-red-zone`, `-mgeneral-regs-only`,
  `-fno-builtin`, `-fno-exceptions`, `-fno-rtti`, `-fno-unwind-tables`.
- C++ freestanding constraints: no standard library, no exceptions/RTTI,
  global constructors require explicit invocation, `operator new` must be
  provided.
- PE/COFF: sections, relocations, subsystem, entry point, ImageBase,
  `IMAGE_SUBSYSTEM_EFI_APPLICATION`, `/nodefaultlib`.
- ELF: linker scripts, `ld.lld`, section layout, multiboot or Limine protocols
  if the ELF track uses them.
- NASM object formats and calling conventions.
- ISO creation (xorriso, El Torito), FAT images (mtools or QEMU `fat:`),
  file layout `EFI/BOOT/BOOTX64.EFI`.
- Code signing: `signtool`, `osslsigncode`, Secure Boot keys.
- Dependency tracking and incremental builds.

## Recommended workflow

1. Reproduce from a clean build directory.
2. Read the exact failing command and error, not the summary.
3. Fix the source or flag; never paper over an error with `/force` or
   `/ignore`.
4. Verify the artifact: file size, `llvm-readobj` subsystem and entry point.
5. Boot it in QEMU; a successful link is not a successful build.
6. Record tool versions and flags in the build documentation.

## Implementation standards

- One command builds the bootable artifact.
- Fail loudly on any error; no partial artifacts silently left behind.
- No absolute machine-specific paths in the build scripts.
- Toolchain binaries are never committed to the repository.
- Warnings are errors in release builds.
- Separate debug and release configurations.
- Keep the linker map file for symbol debugging.
- Pin tool versions in documentation and CI.
- Keep generated files out of version control.

## Testing and verification

- Clean build from scratch on a fresh checkout.
- Incremental build correctness (touch one file, rebuild, boot).
- Build with a path containing spaces.
- Missing-tool error message is actionable.
- Artifact inspection: PE machine AMD64, subsystem EFI application, entry point
  `efi_entry`, no unexpected imports.
- Boot smoke test always follows a build.
- Binary size tracked over time.

## Common engineering mistakes

- Mixing the Windows MSVC ABI with ELF objects.
- Forgetting `-ffreestanding` and pulling in host libc headers.
- Missing `__chkstk` or compiler-generated `memset`/`memcpy` at link time.
- Stack protector enabled without a runtime.
- C++ global constructors never invoked.
- Wrong subsystem so firmware refuses to load the image.
- Stale object files after header changes.
- Unquoted paths with spaces.
- Assuming a Unix shell on Windows or vice versa.

## Security and performance considerations

- Sign release EFI binaries; verify signatures in the boot chain.
- Reproducible builds (SOURCE_DATE_EPOCH; avoid `__DATE__` in release builds).
- Pin and verify third-party tool downloads; maintain an SBOM.
- No secrets in build scripts or artifacts.
- Parallel builds and caching for developer productivity; measure build time.

## Integration with other ZenoxOS components

- `kernel-development` - sources and flags.
- `x86-64-assembly` - NASM objects and ABI.
- `uefi-boot-development` - PE/EFI layout and ESP.
- `qemu-kernel-testing` - artifact under test.
- `system-integration-testing` - CI entry point.

## Documentation requirements

- Prerequisites and install instructions for Windows and Linux hosts.
- Exact commands for build, test and ISO creation.
- Tool version matrix.
- Directory layout and artifact descriptions.
- Troubleshooting section for common link errors.
