#include "pointer.h"
#include "gfx.h"
#include "string.h"

/*
 * Pointer overlay with exact background save/restore.
 * The sprite is an 8x12 arrow: outline (black) plus fill (white).
 */

static const uint8_t k_outline[POINTER_H] = {
    0x80, 0xC0, 0xA0, 0x90, 0x88, 0x84, 0x82, 0x81, 0x82, 0x90, 0xA0, 0xC0,
};
static const uint8_t k_fill[POINTER_H] = {
    0x00, 0x00, 0x40, 0x60, 0x70, 0x78, 0x7C, 0x7E, 0x7C, 0x60, 0x40, 0x00,
};

#define POINTER_OUTLINE 0x000000u
#define POINTER_FILL    0xFFFFFFu

static void pointer_clamp(pointer_t *p, int x, int y)
{
    if (p->target == NULL || !p->target->valid) {
        p->x = 0;
        p->y = 0;
        return;
    }
    if (x < 0) {
        x = 0;
    }
    if (y < 0) {
        y = 0;
    }
    if ((uint32_t)x + POINTER_W > p->target->width) {
        x = (int)p->target->width - POINTER_W;
    }
    if ((uint32_t)y + POINTER_H > p->target->height) {
        y = (int)p->target->height - POINTER_H;
    }
    p->x = x < 0 ? 0 : x;
    p->y = y < 0 ? 0 : y;
}

void pointer_init(pointer_t *p, fb_t *target, int x, int y)
{
    memset(p, 0, sizeof(*p));
    p->target = target;
    pointer_clamp(p, x, y);
}

void pointer_set(pointer_t *p, int x, int y)
{
    pointer_clamp(p, x, y);
}

void pointer_move(pointer_t *p, int dx, int dy)
{
    /* 64-bit arithmetic so extreme deltas cannot overflow. */
    const int64_t nx = (int64_t)p->x + dx;
    const int64_t ny = (int64_t)p->y + dy;
    pointer_clamp(p, (int)nx, (int)ny);
}

static void save_background(pointer_t *p)
{
    for (int row = 0; row < POINTER_H; row++) {
        for (int col = 0; col < POINTER_W; col++) {
            uint32_t v = 0;
            (void)fb_get_pixel(p->target, p->x + col, p->y + row, &v);
            p->saved[row * POINTER_W + col] = v;
        }
    }
}

static void restore_background(pointer_t *p)
{
    for (int row = 0; row < POINTER_H; row++) {
        for (int col = 0; col < POINTER_W; col++) {
            (void)fb_write_raw(p->target, p->drawn_x + col, p->drawn_y + row,
                               p->saved[row * POINTER_W + col]);
        }
    }
}

static void draw_sprite(pointer_t *p)
{
    for (int row = 0; row < POINTER_H; row++) {
        for (int col = 0; col < POINTER_W; col++) {
            const uint8_t bit = (uint8_t)(0x80u >> col);
            if (k_outline[row] & bit) {
                (void)gfx_ctx_put_pixel(p->target, p->x + col, p->y + row, POINTER_OUTLINE);
            } else if (k_fill[row] & bit) {
                (void)gfx_ctx_put_pixel(p->target, p->x + col, p->y + row, POINTER_FILL);
            }
        }
    }
}

void pointer_composite(pointer_t *p)
{
    if (p->target == NULL || !p->target->valid) {
        return;
    }
    p->drawn_x = p->x;
    p->drawn_y = p->y;
    save_background(p);
    draw_sprite(p);
    p->drawn = true;
}

void pointer_redraw(pointer_t *p)
{
    if (p->drawn) {
        restore_background(p);
        p->drawn = false;
    }
    pointer_composite(p);
}

void pointer_hide(pointer_t *p)
{
    if (p->drawn) {
        restore_background(p);
        p->drawn = false;
    }
}

int pointer_x(const pointer_t *p)
{
    return p->x;
}

int pointer_y(const pointer_t *p)
{
    return p->y;
}
