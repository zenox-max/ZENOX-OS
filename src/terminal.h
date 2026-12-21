#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Terminal core: character grid state and cursor/wrap/scroll policy.
 *
 * It never touches framebuffer memory. Every visible effect goes through the
 * backend vtable, which a framebuffer renderer (console_backend.c) or a test
 * mock implements. One terminal_t describes one character grid.
 */

typedef struct {
    /* Draws one character cell. The backend owns cursor-hiding details. */
    void (*draw_cell)(void *ctx, int row, int col, char ch, uint32_t fg, uint32_t bg);
    /* Fills `count` cells of a row with the background starting at col. */
    void (*clear_cells)(void *ctx, int row, int col, int count, uint32_t bg);
    /* Moves the whole grid up by `lines` and blanks the bottom. */
    void (*scroll_up)(void *ctx, int lines, uint32_t bg);
    /* Blanks the entire grid. */
    void (*clear_screen)(void *ctx, uint32_t bg);
    /* Presents the cursor at (row, col). */
    void (*cursor)(void *ctx, int row, int col);
    /* Pushes pending rendering to the display. */
    void (*present)(void *ctx);
} terminal_backend_t;

typedef struct {
    int cols;
    int rows;
    int cur_row;
    int cur_col;
    uint32_t fg;
    uint32_t bg;
    const terminal_backend_t *backend;
    void *backend_ctx;
} terminal_t;

void terminal_init(terminal_t *t, const terminal_backend_t *backend, void *ctx,
                   int cols, int rows);
void terminal_putc(terminal_t *t, char c);
void terminal_putc_attr(terminal_t *t, char c, uint32_t fg);
void terminal_write(terminal_t *t, const char *s);
void terminal_clear(terminal_t *t);
void terminal_clear_line(terminal_t *t);
void terminal_move_cursor(terminal_t *t, int row, int col);
void terminal_set_color(terminal_t *t, uint32_t rgb);
void terminal_set_background(terminal_t *t, uint32_t rgb);
uint32_t terminal_color(const terminal_t *t);

#ifdef __cplusplus
}
#endif
