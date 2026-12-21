# ZenoxOS Input Subsystem

Status: M7.2.2. Implemented in `src/input.c/.h`, `src/mouse.c/.h`,
`src/pointer.c/.h` and `src/keyboard.c`, delivered to user space through
`SYS_INPUT`.

## Architecture

```
PS/2 controller (i8042)
   |  IRQ1: keyboard bytes        IRQ12: auxiliary (mouse) bytes
   v                              v
keyboard.c                     mouse.c
   |  char queue (shell stdin)     |  packet decoder (pure, unit tested)
   |  unified key events          |  relative movement + buttons
   v                              v
        input.c ring buffer (64 events, bounded)
             |                    |
             |                    +--> pointer.c overlay (8x12 sprite,
             |                         save/restore, present hooks)
             v
        SYS_INPUT (ring-3 consumers)
```

Keyboard characters keep flowing through the original character queue (the
shell's stdin); unified key events are produced in parallel by an IRQ-side
decoder with its own modifier state, so the two paths never interfere.

## i8042 initialization and AUX ownership

`mouse_init()` performs a bounded sequence (every controller wait is limited by
a TSC cycle deadline, roughly 20 ms):

1. Disable both device interfaces (`0xA7`, `0xAD`) and drain the output buffer.
2. Read the controller configuration byte (`0x20`), keep keyboard IRQ1 and
   translation, enable IRQ12 and the AUX clock (`| 0x03 & ~0x20`), write it back
   (`0x60`).
3. Re-enable both interfaces (`0xAE`, `0xA8`).
4. Send `0xF6` (defaults) and `0xF4` (enable reporting), waiting for each ACK
   (`0xFA`, up to three attempts on `0xFE` resend).

Any failure disables the AUX interface and returns false: boot continues with
keyboard and serial input only ("PS/2 mouse unavailable").

**Byte ownership:** `keyboard_on_irq` no longer consumes auxiliary bytes. If
the i8042 status register reports `AUX` (bit 5), the keyboard handler stops and
leaves the byte for `mouse_on_irq`, which reads only AUX bytes and stops at
keyboard bytes. Each byte is therefore read exactly once by its owner.

## IRQ12 routing

The mouse IRQ is ISA IRQ 12, registered through the existing interrupt
registry (`irq_attach_isa(12, "ps2-mouse", mouse_on_irq)`), which programs the
I/O APIC redirection entry (GSI 12) and unmasks it. No new interrupt
architecture was introduced.

## Packet decoding

Standard three-byte PS/2 packets, decoded by a pure state machine
(`mouse_decode`) that is unit tested with synthetic byte streams:

- byte 0: bit 3 is always set (synchronization); bit 4/5 = X/Y sign; bit 6/7 =
  X/Y overflow; bits 0/1/2 = left/right/middle buttons;
- bytes 1/2: signed 8-bit deltas (sign extended from the flag bits);
- a first byte without the sync bit is discarded and the decoder resynchronizes;
- overflow packets contribute no movement but still report buttons;
- Y is inverted once (`dy = -pkt.dy`) to match screen coordinates.

## Unified event structure

Shared with user space (`user/zx.h`); both sides static-assert the 36-byte size:

```c
typedef struct {
    uint32_t type;    /* INPUT_EV_KEY / INPUT_EV_POINTER / INPUT_EV_BUTTON */
    uint32_t code;    /* KEY: char or KEY_*; BUTTON: INPUT_BTN_* */
    int32_t  value;   /* KEY/BUTTON: 1 press, 0 release */
    int32_t  x, y;    /* pointer position */
    int32_t  dx, dy;  /* pointer movement */
    uint32_t buttons; /* current button mask */
    uint32_t ticks;   /* capture timestamp */
} input_event_t;
```

## Event ring

- 64 entries (`INPUT_RING_SIZE`), fixed static storage, no allocation in IRQ
  context.
- Producers run in interrupt context; the consumer disables interrupts while
  removing an entry (single-CPU atomicity).
- **Overflow policy:** when full, the *newest* event is dropped and
  `input_overflow_count()` grows. Queued events are never overwritten, so
  ordering is preserved and memory is never corrupted.

## Ring-3 delivery

`SYS_INPUT = 22`:

```
long input_read(zx_input_event_t *buf, unsigned long max);
```

- `buf` must be a writable user range of `max * 36` bytes (`-EFAULT`
  otherwise), `max` is 1..32 (`-EINVAL`), NULL is rejected.
- Returns the number of events copied, or **0 when the queue is empty**
  (non-blocking by design; a caller polls or sleeps).
- No kernel memory is exposed: only the fixed event structure is copied.
- Existing syscall numbers and ABI are unchanged.

## Pointer overlay

- Position lives in `pointer_t` (x, y, drawn position, saved background) and is
  clamped to `[0, width-8] x [0, height-12]`; movement uses 64-bit arithmetic
  so extreme deltas cannot overflow.
- The sprite is an 8x12 arrow stored as 24 bytes of bitmaps (outline + fill),
  drawn with the context renderer (`gfx_ctx_put_pixel`) on the live context -
  no separate raw framebuffer path.
- Background save/restore is exact: moving the pointer restores the previous
  pixels and saves the new ones.
- **Presentation integration:** the renderer calls a `before` hook (adds the
  pointer rectangle to the back buffer's damage so the console content under
  it is repainted) and an `after` hook (re-saves the fresh background and
  redraws the sprite). The pointer is thus always composited on top of the
  final image and never leaves trails or stale pixels.
- A kernel worker thread does the redraw outside IRQ context; the IRQ only
  decodes, updates the position and enqueues events. A `presenting` flag keeps
  the worker from restoring a background during a presentation.
- Concurrency is single-CPU only: short interrupt-disabled critical sections,
  with the documented analysis above. No SMP claim is made.

## Initialization order and failure behavior

`keyboard_init()` -> `input_init()` (ring, pointer, worker, present hooks) ->
`mouse_init()` -> attach/unmask IRQ12 only on success. Keyboard and serial
input work regardless of mouse success, and a failed mouse never stops boot.

## Tests

- Kernel unit: `mouse packet decoding`, `input event ring`, `pointer overlay`
  (RAM-backed, sentinels, exact pixel values, clamps at every edge, damage,
  non-standard pitch).
- Ring 3: `/INPTEST.ELF` reads events and validates the ABI and error paths.
- QEMU integration (boot harness): `mouse_move`, `mouse_button`, `sendkey`
  injected through the monitor while `/INPTEST.ELF` runs; the summary
  (`key=2 move=3 button=2 x=680 y=380 errors=0`) and a screenshot centroid
  comparison (`moved (40,20), expected (40,20)`) confirm delivery and visible
  pointer movement.

## Resource measurements

- Kernel image 277,504 -> 286,720 bytes (+9,216; three modules, the syscall and
  three test suites; the ~8 KiB budget was exceeded by 1 KiB and is justified by
  the added functionality).
- Static RAM: event ring 2.3 KiB, pointer state ~0.4 KiB, mouse decoder 4 B,
  keyboard unified state ~140 B; test buffers are `.bss` only.
- ISO 624,640 -> 643,072 bytes (the boot FAT image holds the larger kernel).
- No heap allocation at runtime, no new dependency.

## Known limitations

- PS/2 mouse only: no USB HID, touch or wheel (three-byte packets).
- 1:1 movement, no acceleration.
- `SYS_INPUT` is non-blocking; there is no `poll`/`select`-style wait.
- The pointer is a kernel-only overlay: user programs cannot draw, and there is
  no cursor theme or multi-pointer support.
- Overflow drops the newest events.
- Validated under QEMU only; no physical PS/2 hardware test has been performed.
