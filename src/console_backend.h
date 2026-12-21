#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "terminal.h"
#include "fb.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Framebuffer rendering backend for the terminal core.
 *
 * The context is explicit so it can be pointed at the live framebuffer, at a
 * back buffer, or at a RAM-backed buffer in tests. Rendering-related work
 * (glyphs, cursor, clearing, scrolling, status bars, presentation) lives here;
 * terminal state lives in terminal.c; policy (geometry, serial, public API)
 * lives in console.c.
 */
typedef struct {
    fb_t *target;    /* where cells are drawn (default context or live) */
    fb_t *display;   /* the presentation destination (live framebuffer) */
    int term_x;      /* terminal origin in pixels */
    int term_y;
    int cols;
    int rows;
    int top_bar_h;
    int bottom_bar_h;
    bool direct;     /* panic path: draw to target, no cursor, no present */
    bool cursor_drawn;
    int cursor_row;
    int cursor_col;
    void (*present_hook)(void *ctx);
} con_backend_t;

extern const terminal_backend_t g_con_backend_ops;

void con_backend_init(con_backend_t *b, fb_t *target, fb_t *display,
                      int term_x, int term_y, int cols, int rows,
                      int top_bar_h, int bottom_bar_h,
                      void (*present_hook)(void *ctx));
void con_backend_draw_bars(con_backend_t *b);
void con_backend_update_status(con_backend_t *b, uint64_t uptime_seconds, uint64_t free_mib);

#ifdef __cplusplus
}
#endif
