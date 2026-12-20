# ZenoxOS Skills Library

The project ships its engineering knowledge as OpenCode skills so that every
session works with the same standards, invariants and verification rules.

## Layout and format

```
.opencode/skills/<skill-id>/SKILL.md
```

Each `SKILL.md` starts with YAML frontmatter:

```yaml
---
name: <skill-id>
description: <what the skill covers and when it should activate>
---
```

The `name` must match the directory name (lowercase kebab-case) and the
`description` is what OpenCode uses to decide when to load the skill
automatically. The two original skills also carry a `skill.json` metadata file;
those files were preserved untouched.

## Skills

| # | Skill ID | Focus | Status |
|---|---|---|---|
| 1 | `os-architecture` | System architecture, boot flow, handoff contract, subsystem boundaries | Preserved (pre-existing) |
| 2 | `uefi-boot-development` | UEFI boot chain, GOP handover, memory map, ExitBootServices, Secure Boot | Added |
| 3 | `kernel-development` | C/C++ freestanding kernel engineering, init order, kernel APIs | Preserved (pre-existing) |
| 4 | `x86-64-assembly` | NASM, ISR stubs, GDT/IDT/TSS, context switch, MSRs, ABI | Added |
| 5 | `memory-management` | PMM, heap, paging, address spaces, page faults, protection | Added |
| 6 | `interrupt-management` | IDT, exceptions, PIC/APIC, IRQ routing, EOI, latency | Added |
| 7 | `process-scheduling` | Tasks, scheduler, context switch, syscalls, user mode, SMP | Added |
| 8 | `device-driver-development` | PCI/PCIe, MMIO, DMA, IOMMU, MSI-X, USB, storage, audio, power | Added |
| 9 | `filesystem-engineering` | Block layer, VFS, FAT, journaling, permissions, installer media | Added |
| 10 | `graphics-display-engineering` | Framebuffer, pixel formats, fonts, compositing, GPU, HiDPI | Added |
| 11 | `network-stack-development` | NICs, Ethernet, IP, UDP/TCP, DHCP, DNS, sockets, firewall | Added |
| 12 | `os-security-engineering` | Threat model, mitigations, Secure Boot, capabilities, sandboxing, fuzzing | Added |
| 13 | `desktop-environment-development` | Compositor, window manager, shell UI, session, accessibility | Added |
| 14 | `universal-customization-engine` | Design tokens, theme engine, live preview, marketplace, sandboxing | Added |
| 15 | `app-compatibility-engineering` | Linux, Windows (Wine/Proton), Android (Waydroid), web/PWA | Added |
| 16 | `low-resource-optimization` | 2 GB target, memory/CPU/storage budgets, profiling, low-resource mode | Added |
| 17 | `qemu-kernel-testing` | Headless QEMU + OVMF, serial, monitor automation, screenshots, GDB | Added |
| 18 | `os-build-toolchain` | Clang/LLVM, NASM, lld-link, ESP/ISO, signing, reproducible CI builds | Added |
| 19 | `system-integration-testing` | Test pyramid, E2E matrix, artifacts, CI gating, regression thresholds | Added |
| 20 | `os-documentation` | Architecture docs, API reference, ADRs, status reports, evidence labels | Added |

## Project standards embedded in every skill

- ZenoxOS is a PC operating system for x86-64, UEFI-first, tested in QEMU.
- 2 GB is the minimum supported hardware target, not a memory budget.
- The kernel research track and the practical Linux-based distribution track
  are always kept distinct; compatibility is never claimed because a directory
  exists.
- No fake implementations, no hardcoded statistics, no simulation presented
  as a working feature.
- Every claim is labeled **verified**, **proposed**, **experimental** or
  **simulated**.
- Existing kernel languages are C11 and NASM. The long-term directive names
  C++ and Assembly; introducing C++ requires explicit authorization and
  freestanding constraints (`-fno-exceptions`, `-fno-rtti`, explicit global
  constructor handling).
- Every change is built, tested and documented before it is called complete.

## Invoking a skill

- **Automatically:** just describe the task. OpenCode matches it against each
  skill's description (for example "debug the OVMF boot hang" activates
  `qemu-kernel-testing` and `uefi-boot-development`).
- **Manually:** name the skill in your request, for example
  `Use the memory-management skill to review the PMM bitmap allocator.`
  There is no separate slash command per skill.
- **Discoverability depends on the project root:** OpenCode loads
  `.opencode/skills` from the directory it runs in. Start OpenCode (or a
  session) in `zenox-os` or a subdirectory of it. When run from a parent
  directory such as `C:\Users\LENOVO`, the repository's `.opencode` is not in
  the configuration path and its skills are not loaded.
- Config and skill changes reload live; use `/reload` if a newly added skill
  does not appear in the next request.

## Validation

```powershell
python tools\validate_skills.py          # frontmatter, ids, template sections
python tools\validate_skills.py --strict # template gaps become failures
```

The validator checks that every skill directory has a `SKILL.md`, that the
frontmatter contains a non-empty `name` and `description`, that the name matches
the directory and is unique, and that the required engineering sections are
present.
