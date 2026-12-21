#include "terminal.h"
#include <stddef.h>

/*
 * Terminal core: pure text-grid state. No framebuffer access, no hardware.
 */

void terminal_init(terminal_t *t, const terminal_backend_t *backend, void *ctx,
                   int cols, int rows)
{
    if (t == NULL) {
        return;
    }
    t->cols = cols > 0 ? cols : 0;
    t->rows = rows > 0 ? rows : 0;
    t->cur_row = 0;
    t->cur_col = 0;
    t->fg = 0xFFFFFFFFu; /* the console sets its palette before use */
    t->bg = 0;
    t->backend = backend;
    t->backend_ctx = ctx;
}

static bool terminal_ready(const terminal_t *t)
{
    return t != NULL && t->backend != NULL && t->cols > 0 && t->rows > 0;
}

/* Advance to the next line; scrolls when already on the last row. */
static void terminal_newline(terminal_t *t)
{
    t->cur_col = 0;
    if (t->cur_row + 1 < t->rows) {
        t->cur_row++;
    } else if (t->rows > 0) {
        t->backend->scroll_up(t->backend_ctx, 1, t->bg);
    }
}

void terminal_putc_attr(terminal_t *t, char c, uint32_t fg)
{
    if (!terminal_ready(t)) {
        return;
    }
    if (c == '\t') {
        int n = 8 - (t->cur_col & 7);
        while (n-- > 0) {
            terminal_putc_attr(t, ' ', fg);
        }
        return;
    }
    switch (c) {
    case '\n':
        terminal_newline(t);
        break;
    case '\r':
        t->cur_col = 0;
        break;
    case '\b':
        if (t->cur_col > 0) {
            t->cur_col--;
        }
        break;
    default:
        t->backend->draw_cell(t->backend_ctx, t->cur_row, t->cur_col, c, fg, t->bg);
        t->cur_col++;
        if (t->cur_col >= t->cols) {
            terminal_newline(t);
        }
        break;
    }
    t->backend->cursor(t->backend_ctx, t->cur_row, t->cur_col);
    t->backend->present(t->backend_ctx);
}

void terminal_putc(terminal_t *t, char c)
{
    if (t == NULL) {
        return;
    }
    terminal_putc_attr(t, c, t->fg);
}

void terminal_write(terminal_t *t, const char *s)
{
    while (s != NULL && *s) {
        terminal_putc(t, *s++);
    }
}

void terminal_clear(terminal_t *t)
{
    if (!terminal_ready(t)) {
        return;
    }
    t->backend->clear_screen(t->backend_ctx, t->bg);
    t->cur_row = 0;
    t->cur_col = 0;
    t->backend->cursor(t->backend_ctx, 0, 0);
    t->backend->present(t->backend_ctx);
}

void terminal_clear_line(terminal_t *t)
{
    if (!terminal_ready(t)) {
        return;
    }
    t->backend->clear_cells(t->backend_ctx, t->cur_row, t->cur_col, t->cols - t->cur_col, t->bg);
    t->backend->cursor(t->backend_ctx, t->cur_row, t->cur_col);
    t->backend->present(t->backend_ctx);
}

void terminal_move_cursor(terminal_t *t, int row, int col)
{
    if (!terminal_ready(t)) {
        return;
    }
    if (row < 0) row = 0;
    if (row >= t->rows) row = t->rows - 1;
    if (col < 0) col = 0;
    if (col >= t->cols) col = t->cols - 1;
    t->cur_row = row;
    t->cur_col = col;
    t->backend->cursor(t->backend_ctx, row, col);
    t->backend->present(t->backend_ctx);
}

void terminal_set_color(terminal_t *t, uint32_t rgb)
{
    if (t != NULL) {
        t->fg = rgb;
    }
}

void terminal_set_background(terminal_t *t, uint32_t rgb)
{
    if (t != NULL) {
        t->bg = rgb;
    }
}

uint32_t terminal_color(const terminal_t *t)
{
    return t != NULL ? t->fg : 0;
}
