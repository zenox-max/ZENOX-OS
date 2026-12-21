#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "bootinfo.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Framebuffer manager.
 *
 * A fb_t describes one pixel buffer: the firmware GOP framebuffer or a
 * RAM-backed buffer used by tests. All geometry is validated before use and
 * every accessor is bounds checked; nothing here assumes pitch == width * 4.
 *
 * Pixel layouts are named by their memory byte order (little-endian x86):
 *   FB_FORMAT_RGB   memory bytes R, G, B, X   (GOP RedGreenBlueReserved)
 *   FB_FORMAT_BGR   memory bytes B, G, R, X   (GOP BlueGreenRedReserved)
 *   FB_FORMAT_MASK  channel positions given by validated masks
 */

typedef enum {
    FB_FORMAT_RGB = 0,
    FB_FORMAT_BGR = 1,
    FB_FORMAT_MASK = 2
} fb_format_t;

#define FB_BPP 4u

/* Bounded damage tracking: at most FB_DAMAGE_MAX merged rectangles; an
 * overflow means "the whole screen is dirty". */
#define FB_DAMAGE_MAX 16

typedef struct {
    int x, y, w, h;
} fb_rect_t;

typedef struct {
    uint8_t    *base;      /* pixel memory */
    uint64_t    size;      /* buffer size in bytes */
    uint32_t    width;     /* pixels per visible line */
    uint32_t    height;
    uint32_t    pitch;     /* bytes per scan line (>= width * bpp) */
    uint32_t    bpp;       /* bytes per pixel (4) */
    fb_format_t format;
    uint32_t    red_mask;
    uint32_t    green_mask;
    uint32_t    blue_mask;
    uint8_t     red_shift;
    uint8_t     red_bits;
    uint8_t     green_shift;
    uint8_t     green_bits;
    uint8_t     blue_shift;
    uint8_t     blue_bits;
    bool        valid;
    /* Damage tracking (only enabled on render targets that need it). */
    bool        track_damage;
    bool        damage_overflow;
    uint32_t    damage_count;
    fb_rect_t   damage[FB_DAMAGE_MAX];
} fb_t;

/* Describes the firmware framebuffer (GOP information). */
bool fb_init(fb_t *fb, const zx_framebuffer_t *info);

/* Wraps an arbitrary memory buffer. Masks are only used for FB_FORMAT_MASK. */
bool fb_init_ram(fb_t *fb, void *buffer, uint64_t size, uint32_t width, uint32_t height,
                 uint32_t pitch, fb_format_t format,
                 uint32_t red_mask, uint32_t green_mask, uint32_t blue_mask);

void fb_reset(fb_t *fb);

/* Packs a 0xRRGGBB color into the pixel representation of this framebuffer. */
uint32_t fb_pack(const fb_t *fb, uint32_t rgb);
/* Inverse of fb_pack: a framebuffer pixel back to 0xRRGGBB. */
uint32_t fb_unpack(const fb_t *fb, uint32_t pixel);

/* Byte offset of (x, y), or ~0 when out of range or the context is invalid. */
uint64_t fb_offset(const fb_t *fb, int x, int y);

bool fb_put_pixel(fb_t *fb, int x, int y, uint32_t rgb);
bool fb_get_pixel(const fb_t *fb, int x, int y, uint32_t *rgb_out);
/* Writes an already-encoded pixel value (save/restore paths). */
bool fb_write_raw(fb_t *fb, int x, int y, uint32_t pixel);
bool fb_fill_rect(fb_t *fb, int x, int y, int w, int h, uint32_t rgb);

/* Damage tracking. Disabled by default; enabling on a context makes every
 * write record (and merge) the touched regions, clipped to the display. */
void fb_damage_enable(fb_t *fb, bool enable);
void fb_damage_add(fb_t *fb, int x, int y, int w, int h);
void fb_damage_clear(fb_t *fb);
bool fb_damage_pending(const fb_t *fb);

/* Copies a rectangle between two valid contexts (clipped against both).
 * Handles independent pitches and different channel layouts; the regions
 * must not overlap (see gfx_ctx_blit for the overlapping case). */
bool fb_copy_rect(fb_t *dst, int dx, int dy, const fb_t *src, int sx, int sy, int w, int h);

/* Presents src onto dst: only the damaged regions when tracking is enabled,
 * the whole visible area otherwise. Damage is cleared only after success. */
bool fb_present(fb_t *dst, fb_t *src);

#ifdef __cplusplus
}
#endif
