#pragma once
/*
 * User-space text rendering on raw pixel buffers (shared-memory surfaces).
 * Uses the same 8x16 font data as the kernel (src/font8x16.c is linked into
 * the user runtime), so there is exactly one font implementation.
 */
#include "zx.h"

#define ZX_FONT_W 8u
#define ZX_FONT_H 16u

/* Draws `text` at (x, y) into `buf` (pitch bytes per line, 32-bpp).
 * `fg`/`bg` are 0xRRGGBB. Returns the advance in pixels. */
zx_u32 zx_text_draw(zx_u8 *buf, zx_u32 pitch, zx_i32 x, zx_i32 y,
                    zx_u32 fg, zx_u32 bg, const char *text);

/* Packs 0xRRGGBB into the display format described by the info structure. */
zx_u32 zx_color_pack(const zx_display_info_t *info, zx_u32 rgb);

/* Fills a rectangle in a 32-bpp surface. */
void zx_surface_fill(zx_u8 *buf, zx_u32 pitch, zx_u32 buf_w, zx_u32 buf_h,
                     zx_i32 x, zx_i32 y, zx_i32 w, zx_i32 h, zx_u32 rgb);
