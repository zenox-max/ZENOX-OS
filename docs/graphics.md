# ZenoxOS Graphics Foundation (M7.1)

Status: M7.1 complete (M7.1.6 finalization). Kernel-side graphics only: no
desktop, window manager, compositor or GPU driver is implemented.

## Final architecture

1. **Firmware framebuffer discovery** - `boot.c` `setup_gop()` scores GOP
   modes (32-bpp RGB/BGR/bitmask, 640x480..1920x1200, preferring 1280x720),
   calls `SetMode`, and stores base/size/width/height/stride/format/masks in
   `zx_framebuffer_t` inside `boot_info_t` before `ExitBootServices`.
2. **Framebuffer abstraction** - `fb_t` (`fb.c/.h`): validated geometry
   (base, dimensions, bpp 4, `pitch >= width*4`, `size >= pitch*height`), the
   single pack/unpack implementation, bounds-checked accessors, and a bounded
   damage list. Firmware facts (`zx_framebuffer_t`) stay separate.
3. **Rendering contexts** - every accessor takes an explicit `fb_t *`; tests
   use RAM-backed contexts, the system uses the live and default contexts.
4. **Drawing primitives** - `gfx_ctx_*`: pixel, filled rectangle, h/v line,
   arbitrary line (Cohen-Sutherland + Bresenham), rectangle outline, glyph.
5. **Back-buffer architecture** - one PMM-backed buffer with the display's
   geometry, allocated after `pmm_init` under a 16 MiB budget (3.52 MiB at
   1280x720 = 900 pages), seeded from the screen, released back to the PMM.
6. **Damage tracking** - at most 16 merged rectangles per tracking context,
   clipped, with full-screen fallback on overflow; only the back buffer
   tracks, so direct rendering records nothing.
7. **Presentation** - `gfx_present()`/`fb_present()` copy damage (or the whole
   visible area) with independent pitches and optional format conversion;
   damage is cleared only after success.
8. **Terminal core** - `terminal.c` owns the character grid, cursor, wrap,
   scroll policy and attributes behind a backend vtable, with no framebuffer
   access.
9. **Console backend** - `console_backend.c` renders cells, the cursor, clears
   and scrolling through `gfx_ctx_*`, draws the status bars and presents; its
   context is explicit so it can target live, back or RAM buffers.
10. **Panic and serial behavior** - `con_write_fb_only` switches the backend
    to direct mode on the live framebuffer (no cursor, no presentation); the
    panic handler writes serial first and never depends on the back buffer.
11. **Resource allocation** - see the ownership table below.
12. **Benchmark infrastructure** - `gfx_bench.c` with the `gfxbench` command;
    fifteen validated operations timed with the calibrated TSC (best of
    three), never run at boot.
13. **Failure handling** - see the table below.
14. **Known limitations** - see the final section.

## Resource ownership

| Resource | Owner | Released when |
|---|---|---|
| Back-buffer pages | `gfx.c` (`g_back_base`, `g_back_pages`) | `gfx_backbuffer_release()` or init failure |
| Live/default `fb_t` | `gfx.c` statics | never (system lifetime) |
| Console backend & terminal state | `console.c` statics | never |
| Benchmark buffers | `gfx_bench.c` statics | never |
| Damage rectangles | inside their `fb_t` | on present or explicit clear |

## Failure handling

| Condition | Behavior |
|---|---|
| Missing/invalid GOP information | boot stops after a serial diagnostic (no console exists) - pre-existing design |
| Invalid framebuffer dimensions/pitch/size | `fb_init()` fails; `gfx_init()` fails; same boot stop |
| Unsupported pixel format | rejected during GOP mode scoring and by `fb_init` |
| Back-buffer allocation or validation failure | direct framebuffer mode, boot continues |
| Presentation failure | pending damage is retained |
| Damage overflow | the whole screen is presented next |
| TSC not calibrated | benchmark still runs; ns/op and MiB/s report 0 |
| Invalid drawing dimensions | primitives return false, nothing is written |
| Degenerate terminal dimensions | the terminal is inert |

 /* pixel memory (MMIO or RAM) */
    uint64_t    size;     /* buffer size in bytes */
    uint32_t    width;    /* visible pixels per line */
    uint32_t    height;
    uint32_t    pitch;    /* bytes per scan line (>= width * 4) */
    uint32_t    bpp;      /* bytes per pixel (4) */
    fb_format_t format;   /* RGB, BGR or MASK */
    uint32_t    red_mask, green_mask, blue_mask;
    uint8_t     red_shift, red_bits, green_shift, green_bits, blue_shift, blue_bits;
    bool        valid;
} fb_t;
```

`fb_init()` describes the firmware GOP framebuffer; `fb_init_ram()` wraps an
arbitrary memory buffer (used by tests). A context that fails validation is
marked invalid and every accessor refuses to operate on it.

Firmware information stays in `zx_framebuffer_t` (`bootinfo.h`); `fb_t` is
runtime state derived from it. No boot structure or syscall ABI changed.

## Pixel formats

Formats are named by their **memory byte order** on little-endian x86,
matching the UEFI GOP names:

| `fb_format_t` | GOP name | Memory bytes | 32-bit value |
|---|---|---|---|
| `FB_FORMAT_RGB` | RedGreenBlueReserved8BitPerColor | R, G, B, X | `R \| G<<8 \| B<<16` |
| `FB_FORMAT_BGR` | BlueGreenRedReserved8BitPerColor | B, G, R, X | `B \| G<<8 \| R<<16` |
| `FB_FORMAT_MASK` | BitMask | per mask | each channel `c << shift` |

`fb_pack(0xRRGGBB)` scales each 8-bit channel to the field width
(`(c * max + 127) / 255`), shifts it into place and ORs the channels. The same
generic path serves RGB, BGR and mask layouts - only the shifts differ.

Mask validation: each mask must be non-zero, one contiguous run of bits of at
most 16 bits, the three masks must not overlap, and an unsupported format is
rejected rather than guessed.

**Correction (M7.1.1):** the previous `gfx.c` packing had RGB and BGR
inverted, so every color was displayed with red and blue swapped (verified
against a captured framebuffer: `0x0A0F1C` appeared as bytes `1C 0F 0A`). The
boot harness now asserts the captured screenshot's dominant background color.

## Pitch and addressing

`offset = y * pitch + x * bpp`, computed in 64-bit with overflow-checked
multiply/add. `pitch` is `stride * 4` from GOP (stride is in pixels) and is
never assumed to equal `width * 4`: padding pixels at the end of a line are
supported and tested.

Validation before any access:

- base non-NULL, width and height non-zero, bpp == 4;
- `pitch >= width * bpp`;
- `size >= pitch * height` (checked multiplication);
- format supported and masks valid.

`fb_offset()` returns `~0` for negative or out-of-range coordinates, and
`fb_put_pixel`/`fb_get_pixel`/`fb_fill_rect` only touch bytes inside
`[base, base + size)`; rectangles are clipped to the visible area.

## Context-based rendering primitives (M7.1.2)

`gfx.h` exposes a renderer that takes an explicit `fb_t *`:

| Function | Behavior |
|---|---|
| `gfx_ctx_put_pixel` | one pixel, false outside the display |
| `gfx_ctx_fill_rect` | clipped filled rectangle, false when nothing remains |
| `gfx_ctx_hline` / `gfx_ctx_vline` | clipped single-row/column spans |
| `gfx_ctx_line` | integer Bresenham between two points |
| `gfx_ctx_rect_outline` | border only, corners drawn once |
| `gfx_ctx_blit` | rectangle copy between contexts |
| `gfx_ctx_blend_pixel` / `gfx_ctx_blend_rect` | source-over alpha blend |

All functions validate the context (`valid`, non-NULL base) and never write
outside `[base, base+size)`.

### Clipping

Rectangles are clipped to `[0, width) x [0, height)` in 64-bit arithmetic
(negative origins shrink the rectangle, over-size extents are clamped, zero or
fully outside rectangles are rejected). Lines are clipped first with integer
Cohen-Sutherland against the display, then rasterized with Bresenham, so
endpoints may lie far outside without millions of iterations; all octants,
reversed endpoints and steep slopes are handled. Rectangles and lines with
absurd coordinates are rejected rather than overflowing.

### Blitting semantics

`gfx_ctx_blit(dst, dx, dy, src, sx, sy, w, h)` clips the request against both
the source and the destination. Source and destination may have different
dimensions, pitches and formats:

- identical channel layout: raw 4-byte copies (fast path);
- different layout: each pixel is unpacked and repacked (overlapping regions
  across formats are not guaranteed; see limitations);
- overlapping regions in the same buffer are copied in `memmove` order: the
  row and column direction follows the address direction, so the result is
  exactly as if the source region had been copied to a temporary first
  (tested in both directions).

### Alpha representation and blending

Alpha is an explicit `uint8_t` argument: 0 = fully transparent, 255 = fully
opaque. It is never taken from the framebuffer's reserved byte (the 32-bit GOP
formats have no alpha channel). Per channel:

```
out = (src * a + dst * (255 - a) + 127) / 255
```

The destination pixel is decoded to RGB through its own masks, blended, and
re-encoded - so RGB and BGR destinations produce the same logical color.
Alpha 0 leaves the destination completely untouched; alpha 255 stores the
source exactly.

### Memory safety

Every accessor derives its address from the validated `fb_t` and bounds-checks
the coordinate; the test buffer is surrounded by sentinel bytes that remain
intact after every operation. Ordinary drawing performs no allocation and never
disables interrupts.

## Integration with the existing graphics code

`gfx.c` keeps its public interface (`gfx_init`, `gfx_info`, `gfx_fill_rect`,
`gfx_draw_glyph`, `gfx_draw_text`, `gfx_scroll_up`) and now renders through an
internal `fb_t`. `console.c`, `console.h`, `kernel.c`, `boot.c` and `paging.c`
were not modified. Serial mirroring and the panic fallback are untouched.

## Supported formats

GOP 32-bpp RGB, BGR and bitmask. PixelFormatBltOnly and non-32-bpp modes are
rejected at boot (unchanged behavior). 8/16-bpp modes are not supported.

## Test coverage

`framebuffer manager + formats` self-test (RAM-backed with sentinels around
the buffer):

- valid initialization; invalid base, zero width/height, short pitch,
  undersized buffer, unknown format;
- absurd geometry rejected through the 64-bit checks;
- mask validation: zero mask, overlapping masks, non-contiguous mask;
- byte-exact packing for black, white, red, green, blue and a mixed color in
  RGB, BGR and mask layouts;
- non-standard pitch: offset `y*pitch + x*4` verified byte for byte;
- out-of-range coordinates rejected for read and write, clipped fills;
- sentinel bytes before and after the buffer are untouched;
- the RAM test buffer is verified not to overlap the live framebuffer.

The boot harness additionally verifies the QEMU screenshot's dominant
background color is the correct RGB triple (and not the swapped one).

## Back buffer, presentation and damage tracking (M7.1.3)

### Architecture

`gfx.c` keeps two contexts: `g_live` (the firmware framebuffer - always the
presentation target) and the active default `g_fb`, which is a copy of
`g_live` until a back buffer is enabled. The back buffer is one RAM-backed
`fb_t` with the same width, height, pitch and pixel format as the display.

### Allocation lifecycle

- `gfx_backbuffer_init()` runs in `kernel_main()` **after** `pmm_init()` and
  `paging_init()`; the console has already drawn early boot output directly.
- Size = `pitch * height` (1280x720x4 = 3,686,400 bytes = 900 pages =
  3.52 MiB), bounded by an explicit 16 MiB budget.
- Pages come from `pmm_alloc_pages()` (zeroed, identity-mapped RAM) and are
  returned with `pmm_free_pages()` on release or on any failure.
- The current screen is copied into the back buffer before switching, so no
  early output is lost.
- On allocation/validation failure the direct-framebuffer path stays active
  and boot continues; serial diagnostics are unaffected.

### Presentation API

- `gfx_present()` copies pending damage (or the whole visible area on
  overflow) from the active back buffer to `g_live`; it is a no-op success in
  direct mode.
- `fb_present(dst, src)` copies rectangle by rectangle with independent source
  and destination pitches (`fb_copy_rect`), converting channel layouts when
  they differ.
- Damage is cleared only after a successful copy; a failed presentation keeps
  it for the next attempt.

### Damage tracking

- `fb_t` carries `track_damage`, `damage_overflow`, `damage_count` and a
  bounded list of `FB_DAMAGE_MAX = 16` rectangles.
- Every renderer primitive records its clipped region: pixels (1x1), fills,
  horizontal/vertical lines, arbitrary lines (bounding box), outlines, blits
  (destination rectangle), blending and glyph cells.
- Rectangles are clipped to the display, merged with every touching rectangle
  (repeatedly, until stable), and on capacity overflow the list is replaced by
  a full-screen damage marker.
- Tracking is enabled only on the back buffer; direct-to-live rendering (and
  RAM test contexts) records nothing.

### Console integration

`con_fb_putc` presents after each character cell (damage keeps the copy to the
touched cell), and `con_move_cursor`, `con_clear_eol`, `con_update_status` and
`console_clear` present after their logical updates. No console redesign was
needed.

### Panic and fallback

`con_write_fb_only` sets a console flag that routes glyphs through
`gfx_draw_glyph_live()` - straight to `g_live`, never through the back buffer -
and suppresses presentation. The panic path therefore works whether or not a
back buffer exists (serial output remains primary).

## Console architecture (M7.1.4)

Three layers, each with one job:

```
terminal (src/terminal.c)        character grid state: cursor, wrapping,
        |                        scrolling policy, attributes, clear ops
        v  terminal_backend_t vtable
console backend (src/console_backend.c)  framebuffer rendering: glyph cells,
        |                        cursor underline, line/screen clears, scroll,
        |                        status bars, presentation
        v
console policy (src/console.c)   geometry, palette, serial mirroring, public API
```

- **Terminal core**: no framebuffer access at all - it only calls the vtable
  (`draw_cell`, `clear_cells`, `scroll_up`, `clear_screen`, `cursor`,
  `present`). It owns `cols`, `rows`, `cur_row`, `cur_col`, `fg`, `bg` and the
  newline/wrap/scroll rules. Degenerate dimensions (0x0) make it inert.
- **Backend**: owns a `con_backend_t` context (target `fb_t`, display `fb_t`,
  terminal origin, dimensions, bar heights, cursor state, present hook,
  direct-mode flag). All drawing goes through the context renderer
  (`gfx_ctx_*`), so it works on the live framebuffer, the back buffer or a
  RAM-backed test buffer. The cursor is erased before a cell is redrawn and
  re-drawn afterwards, exactly as before.
- **Policy** (`console.c`): computes geometry from the framebuffer, sets the
  palette, mirrors text to serial, exposes the unchanged public API.
- **Presentation**: the backend's `present` hook calls `gfx_present()`
  (damage-only, back buffer when active). The panic path sets the backend's
  `direct` flag, re-points its target at the live framebuffer, and draws
  glyphs there with no cursor and no presentation.
- **Initialization**: the terminal initializes with no framebuffer dependency
  (only a vtable); `console_init` wires it to the backend after `gfx_init`.
  Backend or back-buffer failures never corrupt terminal state and boot
  continues on the direct path.
- **Serial independence**: `con_putc` mirrors to COM1 before terminal
  rendering; `serial_write` has no graphics dependency, and the panic handler
  writes serial first.

Tests (`terminal core + console backend` suite) cover the terminal state
machine with a mock backend (advance, newline, wrap, scroll, tab stops, clear,
clear-line, cursor clamping, attributes, degenerate dimensions) and the backend
on a RAM framebuffer (glyph placement against the font bitmap, cursor
draw/erase, line clearing, direct mode without presentation, status-bar rows
untouched by terminal output, sentinels).

## Rendering benchmarks and optimization (M7.1.5)

### Methodology

`src/gfx_bench.c` runs fifteen operations on RAM-backed 256x128 contexts and
validates each result (pixel values, boundaries, damage state, sentinels). The
`gfxbench` shell command runs the full suite; the `rendering benchmarks`
self-test runs it at quarter scale. Nothing runs at boot.

Timing uses `rdtsc()` with the boot-calibrated frequency (`timer_tsc_khz()`):
1-cycle resolution, calibrated against the PIT over ~40 ms. Each operation is
repeated three times and the minimum cycle count is kept; under QEMU/TCG the
host load still moves results by 20-40%, so the ns/op figures are relative
costs, not hardware guarantees. If the TSC is unavailable the suite still runs
and reports cycles; the ns/op and MiB/s conversions return 0.

### Representative results (TSC 2310 MHz, best of 3, low-load sample)

| Operation | ns/op | MiB/s |
|---|---|---|
| pixel | ~320 | |
| fill 64x64 | ~144,000 (35 ns/pixel) | 108 |
| hline 128 | ~4,900 | 99 |
| vline 128 | ~5,300 | 91 |
| line diagonal | ~11,700 | 83 |
| outline 128x64 | ~14,900 | 98 |
| blit 64x64 | ~31,200 (7.6 ns/pixel) | 488 |
| blend 64x64 (a=128) | ~939,000 (229 ns/pixel) | 16 |
| glyph | ~5,000 (39 ns/pixel) | 96 |
| terminal character | ~16,400 | |
| present partial (16 KiB) | ~31,600 | 495 |
| present full (128 KiB) | ~229,500 | 544 |
| damage merge | ~110 | |
| damage overflow | ~630 | |
| live framebuffer fill 32x32 | ~38,600 (37 ns/pixel) | 101 |

The live-framebuffer fill is timed with the 32x32 region saved and restored;
under TCG it is as fast as RAM (MMIO latency is not modelled).

### Bottlenecks and decisions

- **Blending was the worst per-pixel cost** because `fb_pack`/`fb_unpack`
  performed six 64-bit divisions per blended pixel (channel scaling). For
  8-bit channels - every supported format - scaling is the identity.
  **Kept:** fast paths that skip the division; blend dropped from ~1.73-1.79 ms
  to ~0.94-1.33 ms across runs (every post-change sample is below every
  pre-change sample).
- **Fill was suspected** (35 ns/pixel vs 7.6 for the memcpy-based blit). A
  four-pixel-store version was measured against the per-pixel loop in the same
  boot: 152 us vs 136 us - **slower, rejected and reverted** (the compiler
  already emits a single store per pixel).
- **Glyph span fast paths** for uniform rows showed no measurable gain
  (within noise) - **rejected and reverted**.
- Terminal output (~16 us per character) is dominated by one glyph cell, the
  cursor underline, damage merging and a damage-bounded presentation per
  character; batching presentation per line would change console semantics
  and was rejected for this stage.

### Low-resource behavior

The back buffer stays bounded by the 16 MiB budget: 3.52 MiB (900 PMM pages)
at 1280x720, 8.3 MiB at 1920x1080, while a 4K mode (about 33 MiB) would exceed
it and fall back to direct rendering. Allocation failure keeps the direct path
and boot continues. Four repeated init/release cycles leave the PMM allocation
count unchanged. Damage overflow degrades to one full-screen present.

### Memory

Benchmark storage is static: two 128 KiB framebuffers plus a 4 KiB live-fill
save area (about 260 KiB of `.bss`). The kernel image grew by ~12 KiB for the
suite and tests. No heap allocation is used by benchmarks or optimizations.

## Known limitations

- Converting (different-format) blits into an overlapping region are best
  effort; same-format overlaps are exact.
- Lines are clipped and drawn one pixel at a time (no thick/antialiased lines).
- Blending is per pixel with an explicit alpha argument; there is no RGBA
  source surface yet.

- 32-bpp only; no 8/16-bpp or BltOnly modes.
- No back buffer, damage tracking, blitting, alpha blending or compositor yet
  (later M7.1 stages).
- The bitmask path is unit tested but no real hardware with a bitmask GOP has
  been available.
- Cache attributes of the framebuffer mapping still come from firmware MTRRs;
  write-combining is not explicitly configured or benchmarked yet.
