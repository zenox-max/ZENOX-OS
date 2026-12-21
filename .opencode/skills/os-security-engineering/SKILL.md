---
name: os-security-engineering
description: Security engineering across ZenoxOS. Covers threat modeling, privilege boundaries, input validation, mitigations (W^X, NX, SMEP/SMAP, KASLR, KPTI, CET), Secure Boot and signed updates, capabilities, sandboxing and fuzzing. Use whenever touching privileged code, parsing untrusted input or designing a security feature.
---

# ZenoxOS Security Engineering

Security is not a feature module; it is a property of every subsystem. This
skill defines how ZenoxOS reasons about trust boundaries and how claims of
security are verified rather than asserted.

## Current implementation (M7.3.1: capabilities)

- Shared memory uses capability-by-possession handles (like descriptors):
  no enumeration call, transfer over private pipes, generation-tagged so a
  reused slot cannot revive an old handle.
- Display output is an exclusive single-owner capability; pids are never
  reused, so ownership checks cannot be confused by a recycled id.
- User pointers are validated against live page tables (TOCTOU window
  documented); no kernel memory is ever exposed.

## Engineering responsibilities

- Maintain the threat model: assets, adversaries, trust boundaries, assumptions.
- Review every kernel entry point that consumes external input (firmware,
  devices, disks, network, syscalls, themes, apps).
- Define and enforce privilege boundaries: kernel/user, process/process,
  app/app, system/extension.
- Track mitigation status per build: which are enabled, which are verified.
- Own Secure Boot integration, code signing, update verification and rollback
  protection.
- Own sandboxing and capability design for applications and extensions.
- Drive fuzzing, static analysis, negative testing and vulnerability response.

## When this skill activates

- Any parser for untrusted data (filesystems, network, USB, EFI tables, themes).
- Syscall or user-mode introduction.
- Secure Boot, signing, updates, encryption or authentication work.
- Permission prompts, sandbox policy, marketplace extensions.
- A crash, leak or privilege-boundary question.
- Before claiming any security property in documentation.

## Required technical knowledge

- Threat modeling and attack trees; assume-breach thinking.
- Memory safety: buffer overflows, use-after-free, double free, uninitialized
  memory, integer overflow, type confusion, race conditions.
- x86-64 mitigations: NX, W^X, ASLR/KASLR, stack canaries, CET shadow stack,
  SMEP, SMAP, UMIP, KPTI, IOMMU, TPM measured boot.
- Secure Boot: PE signing, key hierarchy (PK/KEK/db/dbx), shim/verification,
  revocation, rollback protection.
- Cryptography usage, not invention: signature verification, hashing,
  authenticated encryption, key storage, constant-time comparison.
- Capability models, seccomp-style filters, namespaces, sandboxing.
- Fuzzing (libFuzzer, AFL++), sanitizers, static analysis, code review.
- Supply chain: dependencies, provenance, reproducible builds, SBOM.

## Recommended workflow

1. Name the trust boundary and the data crossing it.
2. Enumerate assumptions (firmware trusted? device trusted? user trusted?).
3. Validate input at the boundary, then re-check invariants deeper.
4. Write negative tests and a fuzz harness before declaring the parser safe.
5. Enable applicable mitigations and verify they are actually active.
6. Record the result: verified, partial, or not implemented.

## Implementation standards

- Validate length, range, alignment and canonicality before use.
- User pointers cross the boundary only through `copy_from_user` /
  `copy_to_user` (`src/uaccess.c`): the range must be inside the user window
  **and** every page must be mapped with U/S = 1 in the live address space
  (writable for output). Never trust a pointer because it looks like a user
  address.
- For user-accessible mappings, U/S must be set on every page-table level, not
  just the leaf entry.
- Ring-3 faults terminate the offending process with a recorded status; they
  must never panic the kernel. Ring-3 entry clears GPRs, and SYSRET targets are
  validated (RIP/RSP in the user window, RFLAGS sanitized) or refused.
- A process address space is only destroyed after its owning thread has
  switched away; check the active CR3 and every thread's CR3 first.
- Fail closed on errors; never fall back to a weaker mode silently.
- No kernel pointer leaked to user space; no user pointer dereferenced without
  validation and SMAP-aware copies.
- Zero sensitive buffers; never log secrets or personal data.
- Use reviewed crypto libraries; constant-time comparisons for secrets.
- Enforce least privilege and explicit permission prompts.
- Sign updates and verify before applying; keep a rollback path.
- Avoid homegrown security mechanisms presented as complete.

## Testing and verification

- Unit tests for validators with boundary values.
- Fuzzing for every untrusted-input parser, with corpus seeds.
- Static analysis (`clang --analyze`, clang-tidy) and warnings-as-errors.
- Privilege-escalation attempts from user mode once it exists.
- Secure Boot on/off boot tests; signature failure must refuse to boot.
- Update tampering tests: bad signature, downgrade, corrupted payload.
- Sandbox escape attempts against the extension and app sandboxes.
- Document every claimed mitigation with the evidence that it is active.

## Common engineering mistakes

- Checking a length after using it.
- Signed/unsigned mix leading to huge allocations.
- Assuming firmware or a device is trustworthy.
- Disabling a mitigation for convenience without documenting the tradeoff.
- Rolling custom crypto or ignoring constant-time issues.
- Logging passwords, keys or personal data.
- Granting broad capabilities to make a demo work.
- Claiming "secure" because a directory or option exists.
- Ignoring denial-of-service panics from malformed input.

## Security and performance considerations

- Measure mitigation cost (KPTI, SMAP, shadow stack) and document tradeoffs.
- Prefer hardware features when available, with safe fallbacks.
- Security prompts must be understandable; defaults secure but usable.
- Avoid constant background integrity scans; verify at defined events.

## Integration with other ZenoxOS components

- All skills. Highest coupling with `memory-management`, `process-scheduling`,
  `filesystem-engineering`, `network-stack-development`, `uefi-boot-development`,
  `app-compatibility-engineering` and `universal-customization-engine`.

## Documentation requirements

- Threat model document.
- Mitigation matrix: feature, status, verification method, hardware requirement.
- Vulnerability disclosure policy.
- Secure boot and update signing procedure.
- Permission and sandbox policy reference.
