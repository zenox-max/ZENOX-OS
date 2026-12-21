#include "gfx.h"
#include "fb.h"
#include "font8x16.h"
#include "string.h"

/*
 * Rendering primitives on top of the framebuffer manager (fb.c).
 * The public interface is unchanged; console.c keeps using it as before.
 */

static const zx_framebuffer_t *g_info;
static fb_t g_fb;

bool gfx_init(const zx_framebuffer_t *fb)
{
    if (!fb_init(&g_fb, fb)) {
        return false;
    }
    g_info = fb;
    return true;
}

const zx_framebuffer_t *gfx_info(void)
{
    return g_info;
}

void gfx_fill_rect(int x, int y, int w, int h, uint32_t rgb)
{
    (void)fb_fill_rect(&g_fb, x, y, w, h, rgb);
}

void gfx_draw_glyph(int x, int y, uint8_t ch, uint32_t fg, uint32_t bg)
{
    if (!g_fb.valid || x < 0 || y < 0 ||
        x + ZENOX_FONT_WIDTH > (int)g_fb.width ||
        y + ZENOX_FONT_HEIGHT > (int)g_fb.height) {
        return;
    }
    const uint32_t f = fb_pack(&g_fb, fg);
    const uint32_t b = fb_pack(&g_fb, bg);
    const uint8_t *glyph = zenox_font8x16[ch];

    for (int row = 0; row < ZENOX_FONT_HEIGHT; row++) {
        const uint8_t bits = glyph[row];
        uint8_t *line = g_fb.base + (uint64_t)(uint32_t)(y + row) * g_fb.pitch +
                        (uint64_t)(uint32_t)x * g_fb.bpp;
        for (int col = 0; col < ZENOX_FONT_WIDTH; col++) {
            const uint32_t px = (bits & (0x80u >> col)) ? f : b;
            memcpy(line + (uint64_t)(uint32_t)col * g_fb.bpp, &px, sizeof(px));
        }
    }
}

void gfx_draw_text(int x, int y, const char *s, uint32_t fg, uint32_t bg)
{
    while (*s) {
        unsigned char c = (unsigned char)*s++;
        if (c == '\n') {
            x = 0;
            y += ZENOX_FONT_HEIGHT;
            continue;
        }
        gfx_draw_glyph(x, y, c, fg, bg);
        x += ZENOX_FONT_WIDTH;
    }
}

void gfx_scroll_up(int x, int y, int w, int h, int lines, uint32_t bg)
{
    if (!g_fb.valid) {
        return;
    }
    const int pixels = lines;
    if (pixels <= 0) {
        return;
    }
    if (pixels >= h) {
        gfx_fill_rect(x, y, w, h, bg);
        return;
    }
    const size_t row_bytes = (size_t)w * g_fb.bpp;
    for (int row = 0; row < h - pixels; row++) {
        uint8_t *dst = g_fb.base + (uint64_t)(uint32_t)(y + row) * g_fb.pitch +
                       (uint64_t)(uint32_t)x * g_fb.bpp;
        const uint8_t *src = g_fb.base + (uint64_t)(uint32_t)(y + row + pixels) * g_fb.pitch +
                            (uint64_t)(uint32_t)x * g_fb.bpp;
        memcpy(dst, src, row_bytes);
    }
    gfx_fill_rect(x, y + h - pixels, w, pixels, bg);
}
