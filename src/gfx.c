#include "gfx.h"
#include "font8x16.h"
#include "memory.h"
#include "string.h"

/*
 * Rendering: context-based software primitives over fb_t (fb.c) plus the
 * default-framebuffer compatibility interface used by console.c.
 */

static const zx_framebuffer_t *g_info;
static fb_t g_live;   /* the firmware framebuffer: the presentation target */
static fb_t g_fb;     /* the active render target (live or back buffer) */
static fb_t g_back;
static bool     g_back_active;
static uint64_t g_back_base;
static size_t   g_back_pages;

/* Explicit budget for the optional back buffer. */
#define GFX_BACKBUFFER_MAX_BYTES (16u * 1024u * 1024u)

bool gfx_init(const zx_framebuffer_t *fb)
{
    if (!fb_init(&g_live, fb)) {
        return false;
    }
    g_fb = g_live;
    g_back_active = false;
    g_info = fb;
    return true;
}

const zx_framebuffer_t *gfx_info(void)
{
    return g_info;
}

const fb_t *gfx_context(void)
{
    return &g_fb;
}

bool gfx_using_backbuffer(void)
{
    return g_back_active;
}

/* Allocates the back buffer from the PMM (kernel_main calls this after
 * pmm_init and paging_init), seeds it with the current screen and switches
 * the default render target. On any failure the direct path stays active. */
bool gfx_backbuffer_init(void)
{
    if (g_back_active) {
        return true;
    }
    if (!g_live.valid || g_live.base == NULL) {
        return false;
    }
    const uint64_t bytes = (uint64_t)g_live.pitch * g_live.height;
    if (bytes == 0 || bytes > GFX_BACKBUFFER_MAX_BYTES) {
        return false;
    }
    const size_t pages = (size_t)((bytes + PAGE_SIZE - 1u) / PAGE_SIZE);
    const uint64_t base = pmm_alloc_pages(pages);
    if (base == 0) {
        return false;
    }
    if (!fb_init_ram(&g_back, (void *)(uintptr_t)base, (uint64_t)pages * PAGE_SIZE,
                     g_live.width, g_live.height, g_live.pitch,
                     (fb_format_t)g_live.format, g_live.red_mask, g_live.green_mask,
                     g_live.blue_mask)) {
        pmm_free_pages(base, pages);
        return false;
    }
    /* Keep what early boot already drew. */
    if (!fb_copy_rect(&g_back, 0, 0, &g_live, 0, 0, (int)g_live.width, (int)g_live.height)) {
        pmm_free_pages(base, pages);
        fb_reset(&g_back);
        return false;
    }
    fb_damage_enable(&g_back, true);
    g_back_base = base;
    g_back_pages = pages;
    g_fb = g_back;
    g_back_active = true;
    return true;
}

void gfx_backbuffer_release(void)
{
    if (!g_back_active) {
        return;
    }
    g_fb = g_live;
    g_back_active = false;
    if (g_back_base != 0) {
        pmm_free_pages(g_back_base, g_back_pages);
        g_back_base = 0;
        g_back_pages = 0;
    }
    fb_reset(&g_back);
}

/* Presents pending damage (or the whole screen) to the live framebuffer. */
bool gfx_present(void)
{
    if (!g_back_active) {
        return true; /* direct mode: already on screen */
    }
    return fb_present(&g_live, &g_fb);
}

/* Draws a glyph straight to the live framebuffer (panic path). */
void gfx_draw_glyph_live(int x, int y, uint8_t ch, uint32_t fg, uint32_t bg)
{
    fb_t *saved = &g_fb;
    (void)saved;
    if (!g_live.valid || x < 0 || y < 0 ||
        x + ZENOX_FONT_WIDTH > (int)g_live.width ||
        y + ZENOX_FONT_HEIGHT > (int)g_live.height) {
        return;
    }
    const uint32_t f = fb_pack(&g_live, fg);
    const uint32_t b = fb_pack(&g_live, bg);
    const uint8_t *glyph = zenox_font8x16[ch];
    for (int row = 0; row < ZENOX_FONT_HEIGHT; row++) {
        const uint8_t bits = glyph[row];
        uint8_t *line = g_live.base + (uint64_t)(uint32_t)(y + row) * g_live.pitch +
                        (uint64_t)(uint32_t)x * g_live.bpp;
        for (int col = 0; col < ZENOX_FONT_WIDTH; col++) {
            const uint32_t px = (bits & (0x80u >> col)) ? f : b;
            memcpy(line + (uint64_t)(uint32_t)col * g_live.bpp, &px, sizeof(px));
        }
    }
}

/* ---------------------------------------------------------------- */
/* Context renderer                                                 */
/* ---------------------------------------------------------------- */
static inline bool ctx_ok(const fb_t *fb)
{
    return fb != NULL && fb->valid && fb->base != NULL;
}

/* Address of a pixel, or NULL when the coordinate is outside the display. */
static inline uint8_t *pixel_ptr(const fb_t *fb, int x, int y)
{
    if (x < 0 || y < 0 || (uint32_t)x >= fb->width || (uint32_t)y >= fb->height) {
        return NULL;
    }
    return fb->base + (uint64_t)(uint32_t)y * fb->pitch + (uint64_t)(uint32_t)x * fb->bpp;
}

/* Clips a rectangle to the display. Returns false when nothing remains. */
static bool clip_rect(const fb_t *fb, int *x, int *y, int *w, int *h)
{
    int64_t xa = *x;
    int64_t ya = *y;
    int64_t wa = *w;
    int64_t ha = *h;
    if (wa <= 0 || ha <= 0) {
        return false;
    }
    if (xa < 0) {
        wa += xa;
        xa = 0;
    }
    if (ya < 0) {
        ha += ya;
        ya = 0;
    }
    if (xa >= (int64_t)fb->width || ya >= (int64_t)fb->height) {
        return false;
    }
    if (xa + wa > (int64_t)fb->width) {
        wa = (int64_t)fb->width - xa;
    }
    if (ya + ha > (int64_t)fb->height) {
        ha = (int64_t)fb->height - ya;
    }
    if (wa <= 0 || ha <= 0) {
        return false;
    }
    *x = (int)xa;
    *y = (int)ya;
    *w = (int)wa;
    *h = (int)ha;
    return true;
}

bool gfx_ctx_put_pixel(fb_t *fb, int x, int y, uint32_t rgb)
{
    if (!ctx_ok(fb)) {
        return false;
    }
    uint8_t *px = pixel_ptr(fb, x, y);
    if (px == NULL) {
        return false;
    }
    const uint32_t v = fb_pack(fb, rgb);
    memcpy(px, &v, sizeof(v));
    fb_damage_add(fb, x, y, 1, 1);
    return true;
}

bool gfx_ctx_fill_rect(fb_t *fb, int x, int y, int w, int h, uint32_t rgb)
{
    if (!ctx_ok(fb) || !clip_rect(fb, &x, &y, &w, &h)) {
        return false;
    }
    const uint32_t px = fb_pack(fb, rgb);
    for (int row = 0; row < h; row++) {
        uint8_t *line = fb->base + (uint64_t)(uint32_t)(y + row) * fb->pitch +
                        (uint64_t)(uint32_t)x * fb->bpp;
        for (int col = 0; col < w; col++) {
            memcpy(line + (uint64_t)(uint32_t)col * fb->bpp, &px, sizeof(px));
        }
    }
    fb_damage_add(fb, x, y, w, h);
    return true;
}

bool gfx_ctx_hline(fb_t *fb, int x, int y, int len, uint32_t rgb)
{
    return gfx_ctx_fill_rect(fb, x, y, len, 1, rgb);
}

bool gfx_ctx_vline(fb_t *fb, int x, int y, int len, uint32_t rgb)
{
    return gfx_ctx_fill_rect(fb, x, y, 1, len, rgb);
}

/* Integer Cohen-Sutherland clipping against [0, w) x [0, h). */
static bool clip_line(int64_t *x0, int64_t *y0, int64_t *x1, int64_t *y1, int64_t w, int64_t h)
{
    enum { LEFT = 1, RIGHT = 2, BOTTOM = 4, TOP = 8 };
    int64_t xa = *x0;
    int64_t ya = *y0;
    int64_t xb = *x1;
    int64_t yb = *y1;
    for (int guard = 0; guard < 16; guard++) {
        const int oa = (xa < 0 ? LEFT : (xa >= w ? RIGHT : 0)) |
                       (ya < 0 ? BOTTOM : (ya >= h ? TOP : 0));
        const int ob = (xb < 0 ? LEFT : (xb >= w ? RIGHT : 0)) |
                       (yb < 0 ? BOTTOM : (yb >= h ? TOP : 0));
        if ((oa | ob) == 0) {
            *x0 = xa;
            *y0 = ya;
            *x1 = xb;
            *y1 = yb;
            return true;
        }
        if ((oa & ob) != 0) {
            return false;
        }
        const int o = oa ? oa : ob;
        int64_t nx = 0;
        int64_t ny = 0;
        if (o & TOP) {
            nx = xa + (xb - xa) * (h - 1 - ya) / (yb - ya);
            ny = h - 1;
        } else if (o & BOTTOM) {
            nx = xa + (xb - xa) * (0 - ya) / (yb - ya);
            ny = 0;
        } else if (o & RIGHT) {
            ny = ya + (yb - ya) * (w - 1 - xa) / (xb - xa);
            nx = w - 1;
        } else {
            ny = ya + (yb - ya) * (0 - xa) / (xb - xa);
            nx = 0;
        }
        if (o == oa) {
            xa = nx;
            ya = ny;
        } else {
            xb = nx;
            yb = ny;
        }
    }
    return false;
}

bool gfx_ctx_line(fb_t *fb, int x0, int y0, int x1, int y1, uint32_t rgb)
{
    if (!ctx_ok(fb)) {
        return false;
    }
    int64_t xa = x0;
    int64_t ya = y0;
    int64_t xb = x1;
    int64_t yb = y1;
    if (!clip_line(&xa, &ya, &xb, &yb, fb->width, fb->height)) {
        return false;
    }

    const uint32_t px = fb_pack(fb, rgb);
    const int64_t dx = xb > xa ? xb - xa : xa - xb;
    const int64_t dy = yb > ya ? yb - ya : ya - yb;
    const int sx = xa < xb ? 1 : -1;
    const int sy = ya < yb ? 1 : -1;
    int64_t err = dx - dy;
    for (;;) {
        uint8_t *p = pixel_ptr(fb, (int)xa, (int)ya);
        if (p != NULL) {
            memcpy(p, &px, sizeof(px));
        }
        if (xa == xb && ya == yb) {
            break;
        }
        const int64_t e2 = 2 * err;
        if (e2 > -dy) {
            err -= dy;
            xa += sx;
        }
        if (e2 < dx) {
            err += dx;
            ya += sy;
        }
    }
    const int bx = (int)(xa < xb ? xa : xb);
    const int by = (int)(ya < yb ? ya : yb);
    const int bw = (int)(xa < xb ? xb - xa : xa - xb) + 1;
    const int bh = (int)(ya < yb ? yb - ya : ya - yb) + 1;
    fb_damage_add(fb, bx, by, bw, bh);
    return true;
}

bool gfx_ctx_rect_outline(fb_t *fb, int x, int y, int w, int h, uint32_t rgb)
{
    if (!ctx_ok(fb) || w <= 0 || h <= 0) {
        return false;
    }
    if ((int64_t)x >= (int64_t)fb->width || (int64_t)y >= (int64_t)fb->height) {
        return false;
    }
    const int64_t yb = (int64_t)y + h - 1;
    const int64_t xr = (int64_t)x + w - 1;
    bool any = false;
    any |= gfx_ctx_hline(fb, x, y, w, rgb);
    if (h > 1 && yb <= 0x7FFFFFFF) {
        any |= gfx_ctx_hline(fb, x, (int)yb, w, rgb);
    }
    if (h > 2) {
        any |= gfx_ctx_vline(fb, x, y + 1, h - 2, rgb);
        if (w > 1 && xr <= 0x7FFFFFFF) {
            any |= gfx_ctx_vline(fb, (int)xr, y + 1, h - 2, rgb);
        }
    }
    return any;
}

bool gfx_ctx_blit(fb_t *dst, int dx, int dy, const fb_t *src, int sx, int sy, int w, int h)
{
    if (!ctx_ok(dst) || !ctx_ok(src) || w <= 0 || h <= 0) {
        return false;
    }
    int64_t sxa = sx;
    int64_t sya = sy;
    int64_t dxa = dx;
    int64_t dya = dy;
    int64_t ww = w;
    int64_t hh = h;
    if (sxa < 0) { dxa -= sxa; ww += sxa; sxa = 0; }
    if (sya < 0) { dya -= sya; hh += sya; sya = 0; }
    if (sxa + ww > (int64_t)src->width)  { ww = (int64_t)src->width - sxa; }
    if (sya + hh > (int64_t)src->height) { hh = (int64_t)src->height - sya; }
    if (dxa < 0) { sxa -= dxa; ww += dxa; dxa = 0; }
    if (dya < 0) { sya -= dya; hh += dya; dya = 0; }
    if (dxa + ww > (int64_t)dst->width)  { ww = (int64_t)dst->width - dxa; }
    if (dya + hh > (int64_t)dst->height) { hh = (int64_t)dst->height - dya; }
    if (ww <= 0 || hh <= 0) {
        return false;
    }

    if (dst != src) {
        /* Distinct contexts: the framebuffer region copy does the work. */
        if (!fb_copy_rect(dst, (int)dxa, (int)dya, src, (int)sxa, (int)sya, (int)ww, (int)hh)) {
            return false;
        }
    } else {
        /* Same context: memmove order keeps overlapping regions correct. */
        const bool backward = (dya > sya) || (dya == sya && dxa > sxa);
        for (int64_t i = 0; i < hh; i++) {
            const int64_t row = backward ? (hh - 1 - i) : i;
            uint8_t *drow = dst->base + (uint64_t)(dya + row) * dst->pitch + (uint64_t)dxa * dst->bpp;
            const uint8_t *srow = src->base + (uint64_t)(sya + row) * src->pitch + (uint64_t)sxa * src->bpp;
            if (backward) {
                for (int64_t c = ww - 1; c >= 0; c--) {
                    memcpy(drow + (uint64_t)c * 4u, srow + (uint64_t)c * 4u, 4);
                }
            } else {
                for (int64_t c = 0; c < ww; c++) {
                    memcpy(drow + (uint64_t)c * 4u, srow + (uint64_t)c * 4u, 4);
                }
            }
        }
    }
    fb_damage_add(dst, (int)dxa, (int)dya, (int)ww, (int)hh);
    return true;
}

/* Blends one pixel in place; ptr must be a valid pixel address. */
static inline void blend_at(fb_t *fb, uint8_t *px, uint32_t rgb, uint8_t alpha)
{
    if (alpha == 0) {
        return; /* fully transparent: leave the destination untouched */
    }
    uint32_t v = fb_pack(fb, rgb);
    if (alpha != 255) {
        uint32_t dv = 0;
        memcpy(&dv, px, 4);
        const uint32_t d = fb_unpack(fb, dv);
        const uint32_t sr = (rgb >> 16) & 0xFFu;
        const uint32_t sg = (rgb >> 8) & 0xFFu;
        const uint32_t sb = rgb & 0xFFu;
        const uint32_t dr = (d >> 16) & 0xFFu;
        const uint32_t dg = (d >> 8) & 0xFFu;
        const uint32_t db = d & 0xFFu;
        const uint32_t a = alpha;
        const uint32_t ia = 255u - alpha;
        const uint32_t r = (sr * a + dr * ia + 127u) / 255u;
        const uint32_t g = (sg * a + dg * ia + 127u) / 255u;
        const uint32_t b = (sb * a + db * ia + 127u) / 255u;
        v = fb_pack(fb, (r << 16) | (g << 8) | b);
    }
    memcpy(px, &v, 4);
}

bool gfx_ctx_blend_pixel(fb_t *fb, int x, int y, uint32_t rgb, uint8_t alpha)
{
    if (!ctx_ok(fb)) {
        return false;
    }
    uint8_t *px = pixel_ptr(fb, x, y);
    if (px == NULL) {
        return false;
    }
    blend_at(fb, px, rgb, alpha);
    fb_damage_add(fb, x, y, 1, 1);
    return true;
}

bool gfx_ctx_blend_rect(fb_t *fb, int x, int y, int w, int h, uint32_t rgb, uint8_t alpha)
{
    if (!ctx_ok(fb) || !clip_rect(fb, &x, &y, &w, &h)) {
        return false;
    }
    for (int row = 0; row < h; row++) {
        uint8_t *line = fb->base + (uint64_t)(uint32_t)(y + row) * fb->pitch +
                        (uint64_t)(uint32_t)x * fb->bpp;
        for (int col = 0; col < w; col++) {
            blend_at(fb, line + (uint64_t)(uint32_t)col * fb->bpp, rgb, alpha);
        }
    }
    fb_damage_add(fb, x, y, w, h);
    return true;
}

/* ---------------------------------------------------------------- */
/* Default framebuffer compatibility interface                      */
/* ---------------------------------------------------------------- */
void gfx_fill_rect(int x, int y, int w, int h, uint32_t rgb)
{
    (void)gfx_ctx_fill_rect(&g_fb, x, y, w, h, rgb);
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
    fb_damage_add(&g_fb, x, y, ZENOX_FONT_WIDTH, ZENOX_FONT_HEIGHT);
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
