#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "fb.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Software pointer overlay.
 *
 * The pointer is composited on top of the final display image: its pixels are
 * written directly into the target context, and the content underneath is
 * saved so it can be restored exactly when the pointer moves. Callers must
 * serialize access (the input subsystem does it with interrupts disabled).
 */
#define POINTER_W 8
#define POINTER_H 12

typedef struct {
    fb_t *target;     /* context the pointer is drawn on (the live framebuffer) */
    int   x;
    int   y;
    int   drawn_x;
    int   drawn_y;
    bool  drawn;      /* the sprite is currently on screen */
    uint32_t saved[POINTER_W * POINTER_H];
} pointer_t;

void pointer_init(pointer_t *p, fb_t *target, int x, int y);
/* Moves by a relative delta, clamped to the target. */
void pointer_move(pointer_t *p, int dx, int dy);
/* Sets an absolute position, clamped to the target. */
void pointer_set(pointer_t *p, int x, int y);
/* Re-saves the background under the pointer and draws the sprite. */
void pointer_composite(pointer_t *p);
/* Restores the background and redraws at the current position. */
void pointer_redraw(pointer_t *p);
void pointer_hide(pointer_t *p);

int  pointer_x(const pointer_t *p);
int  pointer_y(const pointer_t *p);

#ifdef __cplusplus
}
#endif
