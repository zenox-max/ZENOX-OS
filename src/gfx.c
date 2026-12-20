#include "gfx.h"
#include "font8x16.h"
#include "string.h"

static const zx_framebuffer_t *g_info;
static uint32_t *g_fb;       /* 32-bit pixels, physical == virtual */
static uint32_t  g_stride;   /* pixels per scan line */
static int       g_width;
static int       g_height;
static uint8_t   g_format;

/* Bit-field description used by ZX_PIXEL_MASK (and shared with 8-bit RGB/BGR). */
static uint8_t g_rshift, g_gshift, g_bshift;
static uint8_t g_rbits, g_gbits, g_bbits;

static void describe_mask(uint32_t mask, uint8_t *shift, uint8_t *bits)
{
    uint8_t s = 0, b = 0;
    if (mask == 0) {
        *shift = 0;
        *bits = 0;
        return;
    }
    while (((mask >> s) & 1u) == 0u) {
        s++;
    }
    while (((mask >> (s + b)) & 1u) != 0u) {
        b++;
    }
    *shift = s;
    *bits = b;
}

bool gfx_init(const zx_framebuffer_t *fb)
{
    if (!fb || !fb->valid || fb->base == 0 || fb->width == 0 || fb->height == 0) {
        return false;
    }
    if (fb->stride < fb->width) {
        return false;
    }
    g_info = fb;
    g_fb = (uint32_t *)(uintptr_t)fb->base;
    g_stride = fb->stride;
    g_width = (int)fb->width;
    g_height = (int)fb->height;
    g_format = (uint8_t)fb->pixel_format;

    if (g_format == ZX_PIXEL_MASK) {
        describe_mask(fb->red_mask, &g_rshift, &g_rbits);
        describe_mask(fb->green_mask, &g_gshift, &g_gbits);
        describe_mask(fb->blue_mask, &g_bshift, &g_bbits);
    }
    return true;
}

const zx_framebuffer_t *gfx_info(void)
{
    return g_info;
}

static inline uint32_t pack_color(uint32_t rgb)
{
    uint32_t r = (rgb >> 16) & 0xFFu;
    uint32_t g = (rgb >> 8) & 0xFFu;
    uint32_t b = rgb & 0xFFu;

    if (g_format == ZX_PIXEL_BGR) {
        return r | (g << 8) | (b << 16);
    }
    if (g_format == ZX_PIXEL_RGB) {
        return b | (g << 8) | (r << 16);
    }
    /* ZX_PIXEL_MASK */
    uint32_t rv = g_rbits ? (r >> (8 - g_rbits)) : 0;
    uint32_t gv = g_gbits ? (g >> (8 - g_gbits)) : 0;
    uint32_t bv = g_bbits ? (b >> (8 - g_bbits)) : 0;
    return (rv << g_rshift) | (gv << g_gshift) | (bv << g_bshift);
}

void gfx_fill_rect(int x, int y, int w, int h, uint32_t rgb)
{
    if (!g_fb) {
        return;
    }
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > g_width) {
        w = g_width - x;
    }
    if (y + h > g_height) {
        h = g_height - y;
    }
    if (w <= 0 || h <= 0) {
        return;
    }
    uint32_t px = pack_color(rgb);
    for (int row = 0; row < h; row++) {
        uint32_t *line = g_fb + (size_t)(y + row) * g_stride + x;
        for (int col = 0; col < w; col++) {
            line[col] = px;
        }
    }
}

void gfx_draw_glyph(int x, int y, uint8_t ch, uint32_t fg, uint32_t bg)
{
    if (!g_fb || x < 0 || y < 0 || x + ZENOX_FONT_WIDTH > g_width || y + ZENOX_FONT_HEIGHT > g_height) {
        return;
    }
    uint32_t f = pack_color(fg);
    uint32_t b = pack_color(bg);
    const uint8_t *glyph = zenox_font8x16[ch];

    for (int row = 0; row < ZENOX_FONT_HEIGHT; row++) {
        uint8_t bits = glyph[row];
        uint32_t *line = g_fb + (size_t)(y + row) * g_stride + x;
        if (bits == 0) {
            for (int col = 0; col < ZENOX_FONT_WIDTH; col++) {
                line[col] = b;
            }
        } else if (bits == 0xFF) {
            for (int col = 0; col < ZENOX_FONT_WIDTH; col++) {
                line[col] = f;
            }
        } else {
            for (int col = 0; col < ZENOX_FONT_WIDTH; col++) {
                line[col] = (bits & (0x80u >> col)) ? f : b;
            }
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
    if (!g_fb) {
        return;
    }
    int pixels = lines;
    if (pixels <= 0) {
        return;
    }
    if (pixels >= h) {
        gfx_fill_rect(x, y, w, h, bg);
        return;
    }
    size_t row_bytes = (size_t)w * sizeof(uint32_t);
    for (int row = 0; row < h - pixels; row++) {
        uint32_t *dst = g_fb + (size_t)(y + row) * g_stride + x;
        const uint32_t *src = g_fb + (size_t)(y + row + pixels) * g_stride + x;
        memcpy(dst, src, row_bytes);
    }
    gfx_fill_rect(x, y + h - pixels, w, pixels, bg);
}
