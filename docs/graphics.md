# ZenoxOS Graphics: Framebuffer Manager

Status: M7.1.1. Implemented in `src/fb.c/.h`, used by `src/gfx.c`.

## Framebuffer context

```c
typedef struct {
    uint8_t    *base;     /* pixel memory (MMIO or RAM) */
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

## Known limitations

- 32-bpp only; no 8/16-bpp or BltOnly modes.
- No back buffer, damage tracking, blitting, alpha blending or compositor yet
  (later M7.1 stages).
- The bitmask path is unit tested but no real hardware with a bitmask GOP has
  been available.
- Cache attributes of the framebuffer mapping still come from firmware MTRRs;
  write-combining is not explicitly configured or benchmarked yet.
