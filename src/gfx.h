#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "bootinfo.h"
#include "fb.h"

#define ZX_RGB(r, g, b) (((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

bool gfx_init(const zx_framebuffer_t *fb);
const zx_framebuffer_t *gfx_info(void);

/* Default framebuffer compatibility interface (console.c uses this). */
const fb_t *gfx_context(void);
const fb_t *gfx_live_context(void);
void gfx_fill_rect(int x, int y, int w, int h, uint32_t rgb);
void gfx_draw_glyph(int x, int y, uint8_t ch, uint32_t fg, uint32_t bg);
void gfx_draw_text(int x, int y, const char *s, uint32_t fg, uint32_t bg);
void gfx_scroll_up(int x, int y, int w, int h, int lines, uint32_t bg);

/* Back buffer: allocated from the PMM after pmm_init(), same geometry as the
 * live framebuffer. When active, the default render target is the back buffer
 * and gfx_present() copies damage to the live framebuffer. */
bool gfx_backbuffer_init(void);
void gfx_backbuffer_release(void);
bool gfx_using_backbuffer(void);
bool gfx_present(void);
/* Hooks around presentation: `before` may add damage to the render target,
 * `after` runs once the display is up to date (used by the pointer overlay). */
void gfx_set_present_hooks(void (*before)(fb_t *target), void (*after)(void));
/* Notifies overlays after something wrote to the live framebuffer directly. */
void gfx_live_modified(void);

/* Draws straight to the live framebuffer (used by the panic path, which must
 * never depend on the back buffer). */
void gfx_draw_glyph_live(int x, int y, uint8_t ch, uint32_t fg, uint32_t bg);

/*
 * Context-based software renderer. Every function takes an explicit
 * framebuffer context (the live display or a RAM-backed test buffer),
 * validates it, clips to the visible area and never writes outside the
 * buffer. Colors are 0xRRGGBB and are converted through the single packing
 * implementation in fb.c.
 */
bool gfx_ctx_put_pixel(fb_t *fb, int x, int y, uint32_t rgb);
bool gfx_ctx_fill_rect(fb_t *fb, int x, int y, int w, int h, uint32_t rgb);
bool gfx_ctx_hline(fb_t *fb, int x, int y, int len, uint32_t rgb);
bool gfx_ctx_vline(fb_t *fb, int x, int y, int len, uint32_t rgb);
bool gfx_ctx_line(fb_t *fb, int x0, int y0, int x1, int y1, uint32_t rgb);
bool gfx_ctx_rect_outline(fb_t *fb, int x, int y, int w, int h, uint32_t rgb);

/* Copies a rectangle between contexts (possibly the same one). Handles
 * different pitches, dimensions and overlapping memory. */
bool gfx_ctx_blit(fb_t *dst, int dx, int dy, const fb_t *src, int sx, int sy, int w, int h);

/* Source-over blending: alpha is 0 (transparent) .. 255 (opaque),
 * out = (src * a + dst * (255 - a) + 127) / 255 per channel. */
bool gfx_ctx_blend_pixel(fb_t *fb, int x, int y, uint32_t rgb, uint8_t alpha);
bool gfx_ctx_blend_rect(fb_t *fb, int x, int y, int w, int h, uint32_t rgb, uint8_t alpha);
bool gfx_ctx_draw_glyph(fb_t *fb, int x, int y, uint8_t ch, uint32_t fg, uint32_t bg);
bool gfx_ctx_scroll_up(fb_t *fb, int x, int y, int w, int h, int lines, uint32_t bg);
