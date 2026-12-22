#include "zxtext.h"
#include "zxlib.h"
#include "../../src/font8x16.h"

/*
 * Text and rectangle drawing on raw 32-bpp user surfaces.
 * The channel layout of the display is supplied by zx_display_info_t; colors
 * are written in that layout so the same code works for RGB and BGR.
 */

static zx_u8 channel_shift(zx_u32 mask)
{
    zx_u8 s = 0;
    if (mask == 0) {
        return 0;
    }
    while (((mask >> s) & 1u) == 0) {
        s++;
    }
    return s;
}

zx_u32 zx_color_pack(const zx_display_info_t *info, zx_u32 rgb)
{
    if (info == 0) {
        return rgb;
    }
    const zx_u32 r = (rgb >> 16) & 0xFFu;
    const zx_u32 g = (rgb >> 8) & 0xFFu;
    const zx_u32 b = rgb & 0xFFu;
    if (info->format == 2) { /* bitmask */
        return (r << channel_shift(info->red_mask)) |
               (g << channel_shift(info->green_mask)) |
               (b << channel_shift(info->blue_mask));
    }
    if (info->format == 0) { /* memory R, G, B, X */
        return r | (g << 8) | (b << 16);
    }
    return b | (g << 8) | (r << 16); /* memory B, G, R, X */
}

void zx_surface_fill(zx_u8 *buf, zx_u32 pitch, zx_u32 buf_w, zx_u32 buf_h,
                     zx_i32 x, zx_i32 y, zx_i32 w, zx_i32 h, zx_u32 rgb)
{
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (w <= 0 || h <= 0 || x >= (zx_i32)buf_w || y >= (zx_i32)buf_h) {
        return;
    }
    if ((zx_u32)x + (zx_u32)w > buf_w) {
        w = (zx_i32)buf_w - x;
    }
    if ((zx_u32)y + (zx_u32)h > buf_h) {
        h = (zx_i32)buf_h - y;
    }
    for (zx_i32 row = 0; row < h; row++) {
        zx_u8 *line = buf + (zx_u64)(y + row) * pitch + (zx_u64)x * 4u;
        for (zx_i32 col = 0; col < w; col++) {
            line[(zx_u64)col * 4u + 0] = (zx_u8)(rgb & 0xFFu);
            line[(zx_u64)col * 4u + 1] = (zx_u8)((rgb >> 8) & 0xFFu);
            line[(zx_u64)col * 4u + 2] = (zx_u8)((rgb >> 16) & 0xFFu);
            line[(zx_u64)col * 4u + 3] = 0;
        }
    }
}

zx_u32 zx_text_draw(zx_u8 *buf, zx_u32 pitch, zx_i32 x, zx_i32 y,
                    zx_u32 fg, zx_u32 bg, const char *text)
{
    zx_i32 cx = x;
    for (const char *s = text; s != 0 && *s != 0; s++) {
        const zx_u8 ch = (zx_u8)*s;
        for (zx_u32 row = 0; row < ZX_FONT_H; row++) {
            const zx_u8 bits = zenox_font8x16[ch][row];
            zx_u8 *line = buf + (zx_u64)(y + (zx_i32)row) * pitch + (zx_u64)cx * 4u;
            for (zx_u32 col = 0; col < ZX_FONT_W; col++) {
                const zx_u32 color = (bits & (0x80u >> col)) ? fg : bg;
                line[(zx_u64)col * 4u + 0] = (zx_u8)(color & 0xFFu);
                line[(zx_u64)col * 4u + 1] = (zx_u8)((color >> 8) & 0xFFu);
                line[(zx_u64)col * 4u + 2] = (zx_u8)((color >> 16) & 0xFFu);
                line[(zx_u64)col * 4u + 3] = 0;
            }
        }
        cx += (zx_i32)ZX_FONT_W;
    }
    return (zx_u32)(cx - x);
}
