---
name: interrupt-management
description: Interrupt and exception engineering for ZenoxOS. Covers IDT vectors, CPU exceptions, 8259 PIC and future APIC/IOAPIC, IRQ routing, EOI rules, interrupt-context locking, timers and latency. Use when adding interrupt vectors or handlers, debugging faults and IRQ storms, or writing drivers that rely on interrupts.
---

# ZenoxOS Interrupt Management

Interrupts are the boundary between hardware and the kernel. In ZenoxOS every
handler must be short, reentrancy-aware and safe to interrupt the code it
interrupts. The current kernel uses the 8259 PIC with vectors 32-47 and has no
scheduler, so interrupt context is still the same stack and address space as
the shell.

## Current implementation (kernel 0.1.0, M3 verified)

- ACPI (`src/acpi.c`): validated RSDP/XSDT/RSDT plus FADT, MADT and HPET
  parsing. No AML interpreter.
- Interrupts: LAPIC + I/O APIC are primary; the 8259 PIC is a documented
  fallback. Vector registry in `src/irq.c` (one owner per vector, EOI policy,
  spurious handling, wake latency). 256 IDT gates.
- Timer: APIC periodic tick, TSC-deadline when the CPU exposes it, PIT
  fallback; TSC/APIC calibration against a polled PIT window.
- SMP: MADT processor discovery, per-CPU data, prepared AP stacks, APs parked.
- Docs: `docs/acpi.md`, `docs/interrupts.md`, `docs/smp.md`.
- Context switches run in a post-EOI hook: the interrupt is acknowledged
  before the scheduler may switch away.
- The TSS/IST infrastructure (`docs/cpu-privileges.md`) gives #DF/NMI/#MC their
  own stacks; SYSCALL entry (`docs/syscalls.md`) keeps interrupts masked until
  the kernel stack and frame are established.

## Engineering responsibilities

- Own the IDT vector registry and the exception/IRQ stub tables.
- Route IRQs to drivers, send EOI at the right time, and mask/unmask safely.
- Define what is allowed in interrupt context and enforce it in review.
- Maintain the timer tick, deferred-work mechanism and (later) IPIs.
- Build the exception panic path with trustworthy register dumps.
- Track spurious IRQs, unhandled vectors and interrupt latency.
- Plan the transition from 8259 PIC to APIC/IOAPIC/MSI when SMP arrives.

## When this skill activates

- Adding or changing anything in `src/cpu.c`, `src/arch/isr.asm` or vector tables.
- A driver needs an IRQ, MSI or a polling fallback.
- Panics, double faults, unexpected IRQ counts or frozen input.
- Timer changes (PIT, HPET, APIC timer, TSC deadline).
- Enabling interrupts around a critical section.

## Required technical knowledge

- IDT gate descriptors: offset, selector, IST, type, DPL, present bit.
- Exception vectors 0-31, which ones push an error code, and the semantics of
  page fault, general protection, double fault, NMI and machine check.
- 8259 PIC: master/slave cascade, ICW sequence, mask register, EOI, spurious
  IRQ7/IRQ15, edge vs level triggering.
- APIC/IOAPIC: LAPIC registers, redirection entries, MSI/MSI-X, IPIs, priority.
- Interrupt vs trap gates and interrupt enable behavior.
- Locking: spinlock with `irq_save`/`irq_restore`, lock ordering, no sleeping
  with interrupts disabled, no blocking allocation in IRQ context.
- Deferred work models: softirq, tasklets, workqueues, threaded IRQs.
- Stack alignment on entry and ABI requirements into C.

## Recommended workflow

1. Decide the source: exception, legacy IRQ, MSI, timer or software vector.
2. Allocate a vector, add the stub, gate, dispatch case and EOI policy.
3. Keep the handler minimal: acknowledge hardware, move data, return.
4. Implement the real work in a deferred path (a ring buffer or task).
5. Test with a counter and QEMU monitor `info irq`, then with the real device.
6. Verify no interrupt storm and no lost events under stress.

## Implementation standards

- Interrupts stay disabled until every handler for an unmasked IRQ is ready.
- Save and restore the interrupt flag around critical sections; never enable
  interrupts unconditionally inside a handler.
- Send EOI for the correct IRQ (slave first, then master cascade) after the
  device source is acknowledged.
- Never `kprintf` from a hot IRQ path; use a ring buffer and drain in the shell.
- Never allocate, block, take a sleeping lock or wait in IRQ context.
- Use per-source buffers with head/tail indices and explicit memory ordering.
- Handle spurious IRQ7/IRQ15 without sending a bogus EOI to the slave.
- Keep `interrupt_frame_t` in sync between C and assembly.
- Give double fault, NMI and machine check dedicated IST stacks once a TSS exists.

## Testing and verification

- PIT tick counter advances at ~100 Hz and the boot test still passes.
- PS/2 keyboard and serial input both deliver events (IRQ1 and IRQ4).
- Deliberately trigger exceptions (divide by zero, breakpoint, bad pointer) and
  verify the panic dump is correct.
- QEMU monitor `info irq` shows the expected IRQ distribution.
- Stress input (QEMU `sendkey`, serial paste) and confirm no lost characters.
- Check for spurious IRQ counters after idle periods.
- Measure latency once a benchmark exists; record max time interrupts disabled.

## Common engineering mistakes

- Forgetting the EOI, or sending it before the device is acknowledged.
- Unmasking an IRQ before its handler and buffers are initialized.
- Racing on shared buffers without disabling interrupts.
- Doing long work or taking a lock in the handler.
- Wrong vector offset after PIC remap (IRQ0 must not be vector 8).
- Assuming the error code is always present (or always absent).
- Enabling interrupts while holding a spinlock used by an IRQ handler.
- Recursing into the same exception stack without IST.
- Ignoring the NMI and machine-check paths.
- Assuming IRQ numbers equal PCI INTx without routing checks.

## Security and performance considerations

- An attacker-triggerable panic is a denial of service: validate every vector
  and every device input.
- Interrupt storms must be rate-limited and recoverable.
- Keep critical sections short; measure with a cycle counter.
- Consider MSI affinity, coalescing and batching later, but only after a
  working baseline.
- Stack overflow from nested interrupts is a real risk; use IST and guard pages.

## Integration with other ZenoxOS components

- `x86-64-assembly` - stubs, frames, `iretq`, `swapgs`.
- `device-driver-development` - IRQ ownership, MSI, shared lines.
- `memory-management` - page fault, IST stacks, DMA.
- `process-scheduling` - timer preemption, IPIs, wakeups.
- `timer`/`qemu-kernel-testing` - tick validation and harness input injection.
- `os-security-engineering` - exception handling as a security boundary.

## Documentation requirements

- Maintain a vector registry table: vector, owner, trigger, EOI policy, IST.
- Document which handlers are IRQ-safe and what locks they may take.
- Record measured interrupt latency and tick rate in `docs/`.
