#include "console_backend.h"
#include "console.h"
#include "gfx.h"
#include "font8x16.h"
#include "string.h"
#include "version.h"

/*
 * Framebuffer rendering backend for the terminal core.
 */

static int cell_x(const con_backend_t *b, int col)
{
    return b->term_x + col * ZENOX_FONT_WIDTH;
}

static int cell_y(const con_backend_t *b, int row)
{
    return b->term_y + row * ZENOX_FONT_HEIGHT;
}

static void cursor_erase(con_backend_t *b)
{
    if (!b->cursor_drawn || b->direct) {
        return;
    }
    (void)gfx_ctx_fill_rect(b->target, cell_x(b, b->cursor_col),
                           cell_y(b, b->cursor_row) + ZENOX_FONT_HEIGHT - 1,
                           ZENOX_FONT_WIDTH, 1, ZX_COLOR_BG);
    b->cursor_drawn = false;
}

static void cursor_show(con_backend_t *b, int row, int col)
{
    if (b->direct) {
        return;
    }
    if (b->cursor_drawn && b->cursor_row == row && b->cursor_col == col) {
        return;
    }
    cursor_erase(b);
    b->cursor_row = row;
    b->cursor_col = col;
    (void)gfx_ctx_fill_rect(b->target, cell_x(b, col),
                           cell_y(b, row) + ZENOX_FONT_HEIGHT - 1,
                           ZENOX_FONT_WIDTH, 1, ZX_COLOR_ACCENT);
    b->cursor_drawn = true;
}

static void be_draw_cell(void *ctx, int row, int col, char ch, uint32_t fg, uint32_t bg)
{
    con_backend_t *b = (con_backend_t *)ctx;
    if (b->cursor_drawn && b->cursor_row == row && b->cursor_col == col) {
        cursor_erase(b);
    }
    (void)gfx_ctx_draw_glyph(b->target, cell_x(b, col), cell_y(b, row), (uint8_t)ch, fg, bg);
}

static void be_clear_cells(void *ctx, int row, int col, int count, uint32_t bg)
{
    con_backend_t *b = (con_backend_t *)ctx;
    if (count <= 0) {
        return;
    }
    cursor_erase(b);
    (void)gfx_ctx_fill_rect(b->target, cell_x(b, col), cell_y(b, row),
                            count * ZENOX_FONT_WIDTH, ZENOX_FONT_HEIGHT, bg);
}

static void be_scroll_up(void *ctx, int lines, uint32_t bg)
{
    con_backend_t *b = (con_backend_t *)ctx;
    if (b->direct) {
        return; /* panic path clamps instead of scrolling */
    }
    cursor_erase(b);
    (void)gfx_ctx_scroll_up(b->target, b->term_x, b->term_y, b->cols * ZENOX_FONT_WIDTH,
                            b->rows * ZENOX_FONT_HEIGHT, lines * ZENOX_FONT_HEIGHT, bg);
}

static void be_clear_screen(void *ctx, uint32_t bg)
{
    con_backend_t *b = (con_backend_t *)ctx;
    cursor_erase(b);
    (void)gfx_ctx_fill_rect(b->target, b->term_x, b->term_y, b->cols * ZENOX_FONT_WIDTH,
                           b->rows * ZENOX_FONT_HEIGHT, bg);
}

static void be_cursor(void *ctx, int row, int col)
{
    cursor_show((con_backend_t *)ctx, row, col);
}

static void be_present(void *ctx)
{
    con_backend_t *b = (con_backend_t *)ctx;
    if (!b->direct && b->present_hook != NULL) {
        b->present_hook(ctx);
    }
}

const terminal_backend_t g_con_backend_ops = {
    .draw_cell = be_draw_cell,
    .clear_cells = be_clear_cells,
    .scroll_up = be_scroll_up,
    .clear_screen = be_clear_screen,
    .cursor = be_cursor,
    .present = be_present,
};

void con_backend_init(con_backend_t *b, fb_t *target, fb_t *display,
                      int term_x, int term_y, int cols, int rows,
                      int top_bar_h, int bottom_bar_h,
                      void (*present_hook)(void *ctx))
{
    memset(b, 0, sizeof(*b));
    b->target = target;
    b->display = display;
    b->term_x = term_x;
    b->term_y = term_y;
    b->cols = cols;
    b->rows = rows;
    b->top_bar_h = top_bar_h;
    b->bottom_bar_h = bottom_bar_h;
    b->present_hook = present_hook;
}

/* ---------------------------------------------------------------- */
/* Chrome: status bars (rendering concern)                           */
/* ---------------------------------------------------------------- */
static void text_at(con_backend_t *b, int x, int y, const char *s, uint32_t fg, uint32_t bg)
{
    while (*s) {
        (void)gfx_ctx_draw_glyph(b->target, x, y, (uint8_t)*s++, fg, bg);
        x += ZENOX_FONT_WIDTH;
    }
}

void con_backend_draw_bars(con_backend_t *b)
{
    const int width = (int)b->display->width;
    const int height = (int)b->display->height;

    if (b->top_bar_h > 0) {
        (void)gfx_ctx_fill_rect(b->target, 0, 0, width, b->top_bar_h, ZX_COLOR_BAR);
        (void)gfx_ctx_fill_rect(b->target, 0, b->top_bar_h - 1, width, 1, ZX_COLOR_BARLINE);

        const int ty = (b->top_bar_h - ZENOX_FONT_HEIGHT) / 2;
        const int tx = 16;
        (void)gfx_ctx_fill_rect(b->target, tx, ty, 16, 16, ZX_COLOR_ACCENT);
        (void)gfx_ctx_draw_glyph(b->target, tx + 4, ty, 'Z', ZX_COLOR_BG, ZX_COLOR_ACCENT);

        int x = tx + 16 + 8;
        text_at(b, x, ty, "ENOX OS", ZX_COLOR_WHITE, ZX_COLOR_BAR);
        x += 7 * ZENOX_FONT_WIDTH;
        text_at(b, x, ty, " v" ZENOX_VERSION, ZX_COLOR_ACCENT, ZX_COLOR_BAR);
        x += (int)strlen(" v" ZENOX_VERSION) * ZENOX_FONT_WIDTH;
        text_at(b, x, ty, "  |  UEFI " ZENOX_ARCH, ZX_COLOR_DIM, ZX_COLOR_BAR);
    }

    if (b->bottom_bar_h > 0) {
        const int by = height - b->bottom_bar_h;
        (void)gfx_ctx_fill_rect(b->target, 0, by, width, b->bottom_bar_h, ZX_COLOR_BAR);
        (void)gfx_ctx_fill_rect(b->target, 0, by, width, 1, ZX_COLOR_BARLINE);

        const int ty2 = by + (b->bottom_bar_h - ZENOX_FONT_HEIGHT) / 2;
        int bx = 16;
        text_at(b, bx, ty2, "ZENOX", ZX_COLOR_ACCENT, ZX_COLOR_BAR);
        bx += 5 * ZENOX_FONT_WIDTH;
        text_at(b, bx, ty2, " kernel shell  |  'help' lists commands  |  Up/Down history  |  Tab completes",
                ZX_COLOR_DIM, ZX_COLOR_BAR);
        bx += (int)strlen(" kernel shell  |  'help' lists commands  |  Up/Down history  |  Tab completes") * ZENOX_FONT_WIDTH;

        const char *right = "PS/2 keyboard  |  COM1 115200  |  PIT 100 Hz";
        const int rx = width - 16 - (int)strlen(right) * ZENOX_FONT_WIDTH;
        if (rx > bx + 8) {
            text_at(b, rx, ty2, right, ZX_COLOR_DIM, ZX_COLOR_BAR);
        }
    }
}

void con_backend_update_status(con_backend_t *b, uint64_t uptime_seconds, uint64_t free_mib)
{
    if (b->top_bar_h <= 0) {
        return;
    }
    const int width = (int)b->display->width;
    char up[16];
    char mem[24];
    ksnprintf(up, sizeof(up), "%02llu:%02llu:%02llu", (unsigned long long)(uptime_seconds / 3600),
              (unsigned long long)((uptime_seconds / 60) % 60), (unsigned long long)(uptime_seconds % 60));
    ksnprintf(mem, sizeof(mem), "%llu MiB", (unsigned long long)free_mib);

    const char *l1 = "UPTIME ";
    const char *sep = "  |  ";
    const char *l2 = "FREE ";
    const int total = ((int)strlen(l1) + 8 + (int)strlen(sep) + (int)strlen(l2) +
                       (int)strlen(mem)) * ZENOX_FONT_WIDTH;
    const int ty = (b->top_bar_h - ZENOX_FONT_HEIGHT) / 2;
    int x = width - 16 - total;
    const int clear_from = x - 16;

    (void)gfx_ctx_fill_rect(b->target, clear_from, 0, width - clear_from, b->top_bar_h - 1, ZX_COLOR_BAR);
    text_at(b, x, ty, l1, ZX_COLOR_DIM, ZX_COLOR_BAR);
    x += (int)strlen(l1) * ZENOX_FONT_WIDTH;
    text_at(b, x, ty, up, ZX_COLOR_ACCENT, ZX_COLOR_BAR);
    x += 8 * ZENOX_FONT_WIDTH;
    text_at(b, x, ty, sep, ZX_COLOR_BARLINE, ZX_COLOR_BAR);
    x += (int)strlen(sep) * ZENOX_FONT_WIDTH;
    text_at(b, x, ty, l2, ZX_COLOR_DIM, ZX_COLOR_BAR);
    x += (int)strlen(l2) * ZENOX_FONT_WIDTH;
    text_at(b, x, ty, mem, ZX_COLOR_ACCENT, ZX_COLOR_BAR);
    (void)gfx_ctx_fill_rect(b->target, 0, b->top_bar_h - 1, width, 1, ZX_COLOR_BARLINE);

    if (b->present_hook != NULL) {
        b->present_hook(b);
    }
}
