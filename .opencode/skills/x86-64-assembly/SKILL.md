---
name: x86-64-assembly
description: x86-64 assembly engineering for ZenoxOS using NASM and the Microsoft x64 ABI. Covers ISR and IRQ stubs, GDT/IDT/TSS, context switching, MSRs, port I/O, CPU feature detection and inline assembly. Use when editing src/arch/*.asm, adding interrupt stubs, writing context-switch code or debugging low-level CPU state.
---

# ZenoxOS x86-64 Assembly

Assembly in ZenoxOS is deliberately small and heavily commented. It exists for
things C cannot express safely: interrupt entry frames, descriptor-table
loading, CPU state manipulation and eventually context switching and user-mode
transitions.

## Engineering responsibilities

- Maintain exception and IRQ stubs and the `interrupt_frame_t` layout contract.
- Implement GDT/IDT/TSS loading, segment reloading and (future) `swapgs`.
- Provide CPU primitives: `cpuid`, `rdtsc`, `rdmsr`/`wrmsr`, `cr*` access,
  `invlpg`, `lfence`/`mfence`/`sfence`, port I/O.
- Implement the context switch and the first user-mode transition when the
  scheduler and syscalls arrive.
- Keep assembly ABI-correct for both the Windows x64 ABI (kernel and UEFI) and,
  later, the chosen user-space syscall ABI.
- Own the stack layout for every transition: interrupt, syscall, context switch.

## When this skill activates

- Any change under `src/arch/`.
- Inline `__asm__` in headers such as `src/io.h`.
- Crashes with a register dump, triple faults, or an `iretq` that returns to a
  bogus RIP.
- New interrupt vectors, IST stacks, or exception error-code handling.
- Introducing syscall instructions (`syscall`/`sysret` or `int 0x80`-style).

## Required technical knowledge

- NASM syntax, sections, alignment, `default rel`, `bits 64`, macros.
- Windows x64 ABI: argument registers, volatile vs callee-saved registers,
  shadow space, 16-byte stack alignment before `call`.
- Interrupt stack frame format: `SS:RSP:RFLAGS:CS:RIP`, optional error code,
  and hardware vs software-pushed fields.
- IDT gate descriptor fields, interrupt vs trap gates, DPL, IST indices.
- TSS layout and `rsp0` for privilege transitions.
- Segment selectors in long mode (mostly flat; CS/SS matter, DS/ES/FS/GS).
- `swapgs` and per-CPU `GS_BASE`/`KERNEL_GS_BASE` conventions.
- Control registers, `EFER`, PAT, and MSRs used for syscalls.

## Recommended workflow

1. Write the smallest stub that preserves all state and can be inspected.
2. Draw or update the stack-frame diagram in a comment before writing pushes.
3. Mirror the frame in a C struct and add a static assert on offsets if possible.
4. Build, boot in QEMU and trigger the path deliberately (for example a divide
   by zero, or IRQ0 with a counter).
5. Disassemble with `llvm-objdump -d` to confirm encoding and order.
6. Run the kernel self-tests and the full boot integration test.

## Implementation standards

- Declare every global with `global name` and annotate its C signature.
- Preserve all callee-saved registers required by the ABI; document clobbers for
  inline assembly.
- Use `cld` on entry paths that run C code and never assume the direction flag.
- Do not use the red zone in kernel code; it is not safe under interrupts.
- Keep `interrupt_frame_t` (C) byte-for-byte in sync with the push order (asm).
- Always push a dummy error code for vectors that do not provide one.
- Use IST for double fault, NMI and machine check once a TSS exists.
- Prefer C for logic; keep assembly to the mechanism.

## Testing and verification

- Boot QEMU and confirm the normal path still works after every stub change.
- Force exceptions on purpose in a test build and verify the panic dump shows
  the expected vector, error code, RIP and registers.
- Verify IRQ delivery with the PIT tick counter and serial/keyboard input.
- Disassemble the resulting object when changing GDT/IDT/TSS structures.
- For context-switch work, test with two kernel threads that yield and sleep.
- Run `python tools\test_boot.py` and require a full pass.

## Existing assembly contracts

- `interrupt_frame_t` (`src/cpu.h`) mirrors the push order in
  `src/arch/isr.asm`; never change one without the other.
- `fault_ctx_t` (`src/fault.c`) mirrors the offsets used by
  `src/arch/fault.asm`; static asserts enforce them.
- `thread_switch` (`src/arch/thread.asm`) must preserve every Windows x64
  callee-saved register: RBX, RBP, RDI, RSI, R12-R15. Omitting RDI/RSI once
  corrupted a live local into a trap-flag value.
- Any assembly that executes `CPUID` must save/restore RBX: CPUID writes it
  and RBX is callee-saved.
- A helper that loads argument registers for a `SYSCALL` must still preserve
  its own caller's callee-saved registers (save RDI/RSI around the call).
- `SYSRET` must be emitted in its 64-bit form (REX.W). Plain `sysret` in NASM
  is the 32-bit compatibility form and truncates RIP to ECX.
- `STAR[63:48]` is the base for SYSRET selectors: CS = base + 16, SS = base + 8.
  With the ZenoxOS GDT (user data 0x18, user code 0x20) the base must be 0x10.
- `IRETQ` frames are always five qwords in long mode (RIP, CS, RFLAGS, RSP, SS),
  even when returning to the same privilege level.
- `src/arch/entry.asm` owns `zenox_entry`: it switches to the guarded kernel
  stack and tail-jumps to `kernel_main`, keeping RCX (the boot info pointer).
- Keep RSP 16-byte aligned before every `call` into C.

## Common engineering mistakes

- Mismatched push/pop counts, or forgetting `add rsp, 16` for vector/error code.
- Stack misalignment before `call` into C (shadow space and 16-byte alignment).
- Clobbering RBX/RBP/RDI/RSI/R12-R15 in a function that must preserve them.
- Forgetting to reload segment registers after `lgdt`.
- Far-return tricks with the wrong selector order, or missing `iretq`.
- Using `ret` where `iretq` is required (or vice versa).
- Forgetting `swapgs` on the syscall path, or doing it twice.
- Assuming all exceptions push an error code.
- Using the red zone or relying on the direction flag being clear.

## Security and performance considerations

- Stack overflow in an ISR is a security issue: use IST and guard pages.
- Keep the interrupt entry path short; measure latency once the tick is active.
- Use `lfence`/`swapgs` carefully around syscall entry to avoid speculation
  leaks (KPTI, SMEP, SMAP are kernel-wide decisions).
- Never return to a user context with kernel data still reachable without the
  proper CR3 switch (once paging and user mode exist).
- Validate all values loaded into CR/MSR from untrusted sources.

## Integration with other ZenoxOS components

- `interrupt-management` - vector ownership, EOI and handler rules.
- `kernel-development` - ABI and frame contracts with C.
- `process-scheduling` - context switch, TSS, syscall entry.
- `memory-management` - CR3 switching, TLB flushes, page-fault frame.
- `os-build-toolchain` - NASM `-f win64` objects linked by lld-link.

## Documentation requirements

- Every stub gets a comment showing the frame layout at entry and at the call.
- Document ABI expectations for hand-written functions in the C header.
- Record any CPU-feature dependency (for example `syscall`, `xsave`, `fsgsbase`)
  and where it is checked.
