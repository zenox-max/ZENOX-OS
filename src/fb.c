#include "fb.h"
#include "string.h"

/*
 * Framebuffer manager: geometry validation, pixel packing and bounds-checked
 * access. See fb.h for the format naming rules.
 */

static bool describe_mask(uint32_t mask, uint8_t *shift, uint8_t *bits)
{
    if (mask == 0) {
        return false;
    }
    uint8_t s = 0;
    while (((mask >> s) & 1u) == 0u) {
        s++;
    }
    uint8_t b = 0;
    while (((mask >> (s + b)) & 1u) != 0u) {
        b++;
    }
    /* The bits must be one contiguous run. */
    if ((mask >> (s + b)) != 0u) {
        return false;
    }
    if (b > 16) {
        return false;
    }
    *shift = s;
    *bits = b;
    return true;
}

static bool setup_channels(fb_t *fb)
{
    if (fb->format == FB_FORMAT_RGB) {
        fb->red_mask = 0x000000FFu;   /* memory R, G, B, X */
        fb->green_mask = 0x0000FF00u;
        fb->blue_mask = 0x00FF0000u;
    } else if (fb->format == FB_FORMAT_BGR) {
        fb->red_mask = 0x00FF0000u;   /* memory B, G, R, X */
        fb->green_mask = 0x0000FF00u;
        fb->blue_mask = 0x000000FFu;
    }
    if ((fb->red_mask & fb->green_mask) != 0 ||
        (fb->red_mask & fb->blue_mask) != 0 ||
        (fb->green_mask & fb->blue_mask) != 0) {
        return false;
    }
    return describe_mask(fb->red_mask, &fb->red_shift, &fb->red_bits) &&
           describe_mask(fb->green_mask, &fb->green_shift, &fb->green_bits) &&
           describe_mask(fb->blue_mask, &fb->blue_shift, &fb->blue_bits);
}

static bool fb_validate(fb_t *fb)
{
    if (fb->base == NULL || fb->width == 0 || fb->height == 0) {
        return false;
    }
    if (fb->bpp != FB_BPP) {
        return false;
    }
    uint64_t row;
    if (__builtin_mul_overflow((uint64_t)fb->width, (uint64_t)fb->bpp, &row)) {
        return false;
    }
    if ((uint64_t)fb->pitch < row) {
        return false; /* pitch must cover the visible line */
    }
    uint64_t needed;
    if (__builtin_mul_overflow((uint64_t)fb->pitch, (uint64_t)fb->height, &needed)) {
        return false;
    }
    if (fb->size < needed) {
        return false;
    }
    if (fb->format != FB_FORMAT_RGB && fb->format != FB_FORMAT_BGR &&
        fb->format != FB_FORMAT_MASK) {
        return false;
    }
    return setup_channels(fb);
}

void fb_reset(fb_t *fb)
{
    if (fb != NULL) {
        memset(fb, 0, sizeof(*fb));
    }
}

bool fb_init(fb_t *fb, const zx_framebuffer_t *info)
{
    if (fb == NULL) {
        return false;
    }
    fb_reset(fb);
    if (info == NULL || !info->valid || info->base == 0 ||
        info->width == 0 || info->height == 0 || info->stride < info->width) {
        return false;
    }
    fb->base = (uint8_t *)(uintptr_t)info->base;
    fb->size = info->size;
    fb->width = info->width;
    fb->height = info->height;
    fb->bpp = FB_BPP;
    uint64_t pitch;
    if (__builtin_mul_overflow((uint64_t)info->stride, (uint64_t)FB_BPP, &pitch)) {
        return false;
    }
    fb->pitch = (uint32_t)pitch;
    switch (info->pixel_format) {
    case ZX_PIXEL_RGB:
        fb->format = FB_FORMAT_RGB;
        break;
    case ZX_PIXEL_BGR:
        fb->format = FB_FORMAT_BGR;
        break;
    case ZX_PIXEL_MASK:
        fb->format = FB_FORMAT_MASK;
        fb->red_mask = info->red_mask;
        fb->green_mask = info->green_mask;
        fb->blue_mask = info->blue_mask;
        break;
    default:
        return false;
    }
    fb->valid = fb_validate(fb);
    return fb->valid;
}

bool fb_init_ram(fb_t *fb, void *buffer, uint64_t size, uint32_t width, uint32_t height,
                 uint32_t pitch, fb_format_t format,
                 uint32_t red_mask, uint32_t green_mask, uint32_t blue_mask)
{
    if (fb == NULL) {
        return false;
    }
    fb_reset(fb);
    fb->base = (uint8_t *)buffer;
    fb->size = size;
    fb->width = width;
    fb->height = height;
    fb->pitch = pitch;
    fb->bpp = FB_BPP;
    fb->format = format;
    if (format == FB_FORMAT_MASK) {
        fb->red_mask = red_mask;
        fb->green_mask = green_mask;
        fb->blue_mask = blue_mask;
    }
    fb->valid = fb_validate(fb);
    return fb->valid;
}

static uint32_t scale_channel(uint32_t c, uint8_t bits)
{
    if (bits == 0) {
        return 0;
    }
    if (bits == 8) {
        return c; /* 8-bit channels need no scaling (avoids a division) */
    }
    const uint32_t max = (1u << bits) - 1u;
    return (uint32_t)(((uint64_t)c * max + 127u) / 255u);
}

uint32_t fb_pack(const fb_t *fb, uint32_t rgb)
{
    if (fb == NULL || !fb->valid) {
        return 0;
    }
    const uint32_t r = (rgb >> 16) & 0xFFu;
    const uint32_t g = (rgb >> 8) & 0xFFu;
    const uint32_t b = rgb & 0xFFu;
    return (scale_channel(r, fb->red_bits) << fb->red_shift) |
           (scale_channel(g, fb->green_bits) << fb->green_shift) |
           (scale_channel(b, fb->blue_bits) << fb->blue_shift);
}

uint32_t fb_unpack(const fb_t *fb, uint32_t pixel)
{
    if (fb == NULL || !fb->valid) {
        return 0;
    }
    const uint32_t rmax = (1u << fb->red_bits) - 1u;
    const uint32_t gmax = (1u << fb->green_bits) - 1u;
    const uint32_t bmax = (1u << fb->blue_bits) - 1u;
    const uint32_t r = (pixel >> fb->red_shift) & rmax;
    const uint32_t g = (pixel >> fb->green_shift) & gmax;
    const uint32_t b = (pixel >> fb->blue_shift) & bmax;
    const uint32_t r8 = fb->red_bits == 8 ? r : (rmax ? (r * 255u) / rmax : 0);
    const uint32_t g8 = fb->green_bits == 8 ? g : (gmax ? (g * 255u) / gmax : 0);
    const uint32_t b8 = fb->blue_bits == 8 ? b : (bmax ? (b * 255u) / bmax : 0);
    return (r8 << 16) | (g8 << 8) | b8;
}

uint64_t fb_offset(const fb_t *fb, int x, int y)
{
    if (fb == NULL || !fb->valid || x < 0 || y < 0 ||
        (uint32_t)x >= fb->width || (uint32_t)y >= fb->height) {
        return ~0ull;
    }
    uint64_t off;
    if (__builtin_mul_overflow((uint64_t)(uint32_t)y, (uint64_t)fb->pitch, &off) ||
        __builtin_add_overflow(off, (uint64_t)(uint32_t)x * (uint64_t)fb->bpp, &off) ||
        __builtin_add_overflow(off, (uint64_t)fb->bpp, &off) || off > fb->size) {
        return ~0ull;
    }
    return off - fb->bpp;
}

bool fb_put_pixel(fb_t *fb, int x, int y, uint32_t rgb)
{
    const uint64_t off = fb_offset(fb, x, y);
    if (off == ~0ull) {
        return false;
    }
    const uint32_t px = fb_pack(fb, rgb);
    memcpy(fb->base + off, &px, sizeof(px));
    fb_damage_add(fb, x, y, 1, 1);
    return true;
}

bool fb_get_pixel(const fb_t *fb, int x, int y, uint32_t *rgb_out)
{
    const uint64_t off = fb_offset(fb, x, y);
    if (off == ~0ull || rgb_out == NULL) {
        return false;
    }
    uint32_t px = 0;
    memcpy(&px, fb->base + off, sizeof(px));
    *rgb_out = px;
    return true;
}

bool fb_write_raw(fb_t *fb, int x, int y, uint32_t pixel)
{
    const uint64_t off = fb_offset(fb, x, y);
    if (off == ~0ull) {
        return false;
    }
    memcpy(fb->base + off, &pixel, fb->bpp);
    fb_damage_add(fb, x, y, 1, 1);
    return true;
}

bool fb_fill_rect(fb_t *fb, int x, int y, int w, int h, uint32_t rgb)
{
    if (fb == NULL || !fb->valid) {
        return false;
    }
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (w <= 0 || h <= 0) {
        return false;
    }
    if ((uint64_t)x + (uint64_t)w > fb->width) {
        w = (int)fb->width - x;
    }
    if ((uint64_t)y + (uint64_t)h > fb->height) {
        h = (int)fb->height - y;
    }
    if (w <= 0 || h <= 0) {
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

/* ---------------------------------------------------------------- */
/* Damage tracking and presentation                                 */
/* ---------------------------------------------------------------- */
static bool rect_touches(const fb_rect_t *r, int x, int y, int w, int h)
{
    return x <= r->x + r->w && r->x <= x + w && y <= r->y + r->h && r->y <= y + h;
}

void fb_damage_enable(fb_t *fb, bool enable)
{
    if (fb == NULL) {
        return;
    }
    fb->track_damage = enable;
    if (!enable) {
        fb->damage_count = 0;
        fb->damage_overflow = false;
    }
}

void fb_damage_add(fb_t *fb, int x, int y, int w, int h)
{
    if (fb == NULL || !fb->track_damage || fb->damage_overflow || w <= 0 || h <= 0) {
        return;
    }
    int64_t xa = x;
    int64_t ya = y;
    int64_t wa = w;
    int64_t ha = h;
    if (xa < 0) { wa += xa; xa = 0; }
    if (ya < 0) { ha += ya; ya = 0; }
    if (xa >= (int64_t)fb->width || ya >= (int64_t)fb->height) {
        return;
    }
    if (xa + wa > (int64_t)fb->width)  { wa = (int64_t)fb->width - xa; }
    if (ya + ha > (int64_t)fb->height) { ha = (int64_t)fb->height - ya; }
    if (wa <= 0 || ha <= 0) {
        return;
    }
    x = (int)xa;
    y = (int)ya;
    w = (int)wa;
    h = (int)ha;

    /* Merge with every touching rectangle until stable. */
    bool merged = true;
    while (merged) {
        merged = false;
        for (uint32_t i = 0; i < fb->damage_count; i++) {
            fb_rect_t *r = &fb->damage[i];
            if (!rect_touches(r, x, y, w, h)) {
                continue;
            }
            const int nx = r->x < x ? r->x : x;
            const int ny = r->y < y ? r->y : y;
            const int nr = (r->x + r->w > x + w) ? r->x + r->w : x + w;
            const int nb = (r->y + r->h > y + h) ? r->y + r->h : y + h;
            x = nx;
            y = ny;
            w = nr - nx;
            h = nb - ny;
            fb->damage[i] = fb->damage[--fb->damage_count]; /* unordered removal */
            merged = true;
            break;
        }
    }
    if (fb->damage_count < FB_DAMAGE_MAX) {
        fb->damage[fb->damage_count].x = x;
        fb->damage[fb->damage_count].y = y;
        fb->damage[fb->damage_count].w = w;
        fb->damage[fb->damage_count].h = h;
        fb->damage_count++;
    } else {
        /* Capacity exceeded: degrade to full-screen damage. */
        fb->damage_overflow = true;
        fb->damage_count = 0;
    }
}

void fb_damage_clear(fb_t *fb)
{
    if (fb != NULL) {
        fb->damage_count = 0;
        fb->damage_overflow = false;
    }
}

bool fb_damage_pending(const fb_t *fb)
{
    return fb != NULL && fb->track_damage && (fb->damage_count > 0 || fb->damage_overflow);
}

bool fb_copy_rect(fb_t *dst, int dx, int dy, const fb_t *src, int sx, int sy, int w, int h)
{
    if (dst == NULL || src == NULL || !dst->valid || !src->valid || w <= 0 || h <= 0 ||
        dx < 0 || dy < 0 || sx < 0 || sy < 0) {
        return false;
    }
    if ((uint64_t)dx + (uint64_t)w > dst->width || (uint64_t)dy + (uint64_t)h > dst->height ||
        (uint64_t)sx + (uint64_t)w > src->width || (uint64_t)sy + (uint64_t)h > src->height) {
        return false;
    }
    const bool same_layout = dst->format == src->format &&
        dst->red_mask == src->red_mask && dst->green_mask == src->green_mask &&
        dst->blue_mask == src->blue_mask;
    for (int row = 0; row < h; row++) {
        uint8_t *d = dst->base + (uint64_t)(uint32_t)(dy + row) * dst->pitch +
                     (uint64_t)(uint32_t)dx * dst->bpp;
        const uint8_t *s = src->base + (uint64_t)(uint32_t)(sy + row) * src->pitch +
                           (uint64_t)(uint32_t)sx * src->bpp;
        if (same_layout) {
            memcpy(d, s, (size_t)w * dst->bpp);
        } else {
            for (int col = 0; col < w; col++) {
                uint32_t sp = 0;
                memcpy(&sp, s + (uint64_t)(uint32_t)col * 4u, 4);
                const uint32_t v = fb_pack(dst, fb_unpack(src, sp));
                memcpy(d + (uint64_t)(uint32_t)col * 4u, &v, 4);
            }
        }
    }
    return true;
}

bool fb_present(fb_t *dst, fb_t *src)
{
    if (dst == NULL || src == NULL || !dst->valid || !src->valid) {
        return false;
    }
    const int w = (int)(dst->width < src->width ? dst->width : src->width);
    const int h = (int)(dst->height < src->height ? dst->height : src->height);

    if (!src->track_damage) {
        return fb_copy_rect(dst, 0, 0, src, 0, 0, w, h);
    }
    if (src->damage_overflow) {
        if (!fb_copy_rect(dst, 0, 0, src, 0, 0, w, h)) {
            return false; /* keep the pending damage */
        }
        fb_damage_clear(src);
        return true;
    }
    if (src->damage_count == 0) {
        return true;
    }
    for (uint32_t i = 0; i < src->damage_count; i++) {
        const fb_rect_t *r = &src->damage[i];
        if (!fb_copy_rect(dst, r->x, r->y, src, r->x, r->y, r->w, r->h)) {
            return false; /* damage is retained for the next attempt */
        }
    }
    fb_damage_clear(src);
    return true;
}