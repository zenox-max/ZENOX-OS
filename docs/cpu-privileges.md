# ZenoxOS CPU Privilege Infrastructure

Status: M4 Stage 4. Ring-0 infrastructure complete; ring-3 execution arrives in
Stage 5.

## GDT layout

| Selector | Index | Entry | Notes |
|---|---|---|---|
| `0x00` | 0 | null | |
| `0x08` | 1 | kernel code | 64-bit (L=1), DPL 0, RX |
| `0x10` | 2 | kernel data | DPL 0, RW |
| `0x18` | 3 | user data | DPL 3, RW |
| `0x20` | 4 | user code | DPL 3, 64-bit |
| `0x28` | 5-6 | TSS | 16-byte system descriptor, type 9/0xB |

The order is dictated by SYSCALL/SYSRET: with `STAR[47:32] = 0x08`, SYSCALL
loads `CS = 0x08`, `SS = 0x10`; with `STAR[63:48] = 0x18`, SYSRET loads
`CS = STAR[63:48] + 16 | 3 = 0x23` and `SS = STAR[63:48] + 8 | 3 = 0x1B`.

## TSS

64-bit TSS (104 bytes, `src/cpu.c`):

- `rsp0` is the ring-0 stack used by privilege-changing interrupts. The
  scheduler updates it on every context switch (`tss_set_rsp0(next->stack_top)`),
  and the same value is exported as `g_kernel_entry_stack` for the SYSCALL
  entry.
- `ist[0..2]` point at dedicated 8 KiB stacks for `#DF` (IST1), NMI (IST2) and
  `#MC` (IST3). The IDT gates for vectors 8, 2 and 18 reference them.
- `iomap_base = sizeof(tss)`, so there is no I/O permission bitmap: user mode
  will have no port access (IOPL is 0).
- Loaded with `ltr 0x28` after `lgdt`.

## SYSCALL/SYSRET

MSRs (`syscall_init` in `src/syscall.c`):

| MSR | Value |
|---|---|
| `EFER` (`0xC0000080`) | SCE = 1 |
| `STAR` (`0xC0000081`) | `(0x18 << 48) | (0x08 << 32)` |
| `LSTAR` (`0xC0000082`) | address of `syscall_entry` |
| `FMASK` (`0xC0000084`) | `IF | TF | DF | NT | AC` (`0x44700`) |

Entry (`src/arch/syscall.asm`):

1. `RCX = return RIP`, `R11 = return RFLAGS` are set by the CPU; IF is cleared
   by FMASK, so no interrupt can observe a half-saved state.
2. The caller RSP is saved. If it lies inside the user window, RSP is switched
   to `g_kernel_entry_stack`; kernel-originated calls keep their stack aligned
   to 16 bytes instead, so nested frames are never overwritten.
3. `user RSP`, `RFLAGS`, `RIP` are pushed, then the six ABI arguments are
   marshalled into the Windows x64 C ABI and `syscall_dispatch` is called.
4. Interrupts remain masked for the whole kernel-side path unless a call
   blocks (sleep/yield), which switches threads through the scheduler.

Return:

- If the saved RSP is outside the user window, the kernel returns with
  `IRETQ` to the saved RIP/RSP/RFLAGS (used by the ring-0 self-tests).
- If it is a user context, the RIP is validated against the user window,
  RFLAGS is sanitized (IOPL/TF/NT/RF/VM cleared, IF set) and `SYSRET` is used.
- An invalid user RIP is never returned to: the kernel halts through
  `syscall_bad_return()` (fail closed).

## Verification

- `str` reports the task register as `0x28`.
- `tss_get_rsp0()` is non-zero, 16-byte aligned and equals the current
  thread's stack top.
- IDT IST indices are 1/2/3 for #DF/NMI/#MC and 0 elsewhere.
- IST delivery is tested at runtime: a spare vector is given IST1, a handler
  records RSP, `int` is executed, and RSP is verified inside the IST stack.
- A real SYSCALL from ring 0 round-trips and returns through IRETQ with all
  callee-saved registers preserved.

## Known limitations

- No `swapgs`/per-CPU GS yet: the kernel stack comes from a global maintained
  by the scheduler. This is safe on one CPU with interrupts masked, and must be
  replaced by GS-based per-CPU access before SMP.
- x2APIC is not enabled.
- The SYSRET path is implemented and validated but cannot execute until ring 3
  exists (Stage 5).
- No I/O permission bitmap (all user port I/O denied).
