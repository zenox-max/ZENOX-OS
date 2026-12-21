#include "console.h"
#include "gfx.h"
#include "font8x16.h"
#include "serial.h"
#include "string.h"
#include "version.h"

/* Set while the panic path writes directly to the live framebuffer. */
static bool g_direct_output;

#define TOPBAR_H 32
#define BOTBAR_H 26
#define MARGIN_X 16
#define TERM_TOP_GAP 10
#define TERM_BOTTOM_GAP 10

static int g_width;
static int g_height;
static int g_origin_x;
static int g_origin_y;
static int g_cols;
static int g_rows;
static int g_cur_row;
static int g_cur_col;
static uint32_t g_fg = ZX_COLOR_TEXT;

/* ------------------------------------------------------------------ */
/* Tiny printf implementation                                          */
/* ------------------------------------------------------------------ */
typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
} out_t;

static void out_ch(out_t *o, char c)
{
    if (o->len + 1 < o->cap) {
        o->buf[o->len] = c;
    }
    o->len++;
}

static void fmt_num(out_t *o, uint64_t v, unsigned base, bool upper, bool neg,
                    const char *prefix, int width, bool zero, bool left,
                    bool plus, bool space)
{
    char tmp[32];
    int n = 0;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (v == 0) {
        tmp[n++] = '0';
    }
    while (v != 0) {
        tmp[n++] = digits[v % base];
        v /= base;
    }
    char sign = neg ? '-' : plus ? '+' : space ? ' ' : 0;
    int sign_len = sign ? 1 : 0;
    int prefix_len = prefix ? (int)strlen(prefix) : 0;
    int total = sign_len + prefix_len + n;
    int zeros = 0;
    if (zero && !left && width > total) {
        zeros = width - total;
    }
    int pad = width > total + zeros ? width - total - zeros : 0;

    if (!left) {
        for (int i = 0; i < pad; i++) out_ch(o, ' ');
    }
    if (sign) out_ch(o, sign);
    for (int i = 0; i < prefix_len; i++) out_ch(o, prefix[i]);
    for (int i = 0; i < zeros; i++) out_ch(o, '0');
    for (int i = n - 1; i >= 0; i--) out_ch(o, tmp[i]);
    if (left) {
        for (int i = 0; i < pad; i++) out_ch(o, ' ');
    }
}

int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    out_t o = { buf, size, 0 };

    while (*fmt) {
        if (*fmt != '%') {
            out_ch(&o, *fmt++);
            continue;
        }
        fmt++;
        bool left = false, zero = false, plus = false, space = false;
        for (;;) {
            if (*fmt == '-') left = true;
            else if (*fmt == '0') zero = true;
            else if (*fmt == '+') plus = true;
            else if (*fmt == ' ') space = true;
            else break;
            fmt++;
        }
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            fmt++;
        }
        bool lng = false;
        while (*fmt == 'l' || *fmt == 'z' || *fmt == 'h' || *fmt == 't' || *fmt == 'j') {
            if (*fmt != 'h') {
                lng = true;
            }
            fmt++;
        }
        char spec = *fmt ? *fmt++ : '\0';
        switch (spec) {
        case 'd':
        case 'i': {
            int64_t v = lng ? va_arg(ap, int64_t) : (int64_t)va_arg(ap, int);
            bool neg = v < 0;
            uint64_t u = neg ? (uint64_t)(-(v + 1)) + 1u : (uint64_t)v;
            fmt_num(&o, u, 10, false, neg, NULL, width, zero, left, plus, space);
            break;
        }
        case 'u': {
            uint64_t u = lng ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, unsigned int);
            fmt_num(&o, u, 10, false, false, NULL, width, zero, left, false, false);
            break;
        }
        case 'x':
        case 'X': {
            uint64_t u = lng ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, unsigned int);
            fmt_num(&o, u, 16, spec == 'X', false, NULL, width, zero, left, false, false);
            break;
        }
        case 'p': {
            uint64_t u = (uint64_t)(uintptr_t)va_arg(ap, void *);
            fmt_num(&o, u, 16, false, false, "0x", 18, true, false, false, false);
            break;
        }
        case 'c': {
            char c = (char)va_arg(ap, int);
            int pad = width > 1 ? width - 1 : 0;
            if (!left) for (int i = 0; i < pad; i++) out_ch(&o, ' ');
            out_ch(&o, c);
            if (left) for (int i = 0; i < pad; i++) out_ch(&o, ' ');
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int n = (int)strlen(s);
            int pad = width > n ? width - n : 0;
            if (!left) for (int i = 0; i < pad; i++) out_ch(&o, ' ');
            for (int i = 0; i < n; i++) out_ch(&o, s[i]);
            if (left) for (int i = 0; i < pad; i++) out_ch(&o, ' ');
            break;
        }
        case '%':
            out_ch(&o, '%');
            break;
        case '\0':
            break;
        default:
            out_ch(&o, '%');
            out_ch(&o, spec);
            break;
        }
    }

    if (size > 0) {
        size_t end = o.len < size - 1 ? o.len : size - 1;
        buf[end] = '\0';
    }
    return (int)o.len;
}

int ksnprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = kvsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

int kprintf(const char *fmt, ...)
{
    char buf[768];
    va_list ap;
    va_start(ap, fmt);
    int n = kvsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    con_write(buf);
    return n;
}

/* ------------------------------------------------------------------ */
/* Framebuffer terminal                                                */
/* ------------------------------------------------------------------ */
static inline int cell_x(int col)
{
    return g_origin_x + col * ZENOX_FONT_WIDTH;
}

static inline int cell_y(int row)
{
    return g_origin_y + row * ZENOX_FONT_HEIGHT;
}

static void cursor_erase(void)
{
    gfx_fill_rect(cell_x(g_cur_col), cell_y(g_cur_row) + ZENOX_FONT_HEIGHT - 1,
                  ZENOX_FONT_WIDTH, 1, ZX_COLOR_BG);
}

static void cursor_draw(void)
{
    gfx_fill_rect(cell_x(g_cur_col), cell_y(g_cur_row) + ZENOX_FONT_HEIGHT - 1,
                  ZENOX_FONT_WIDTH, 1, ZX_COLOR_ACCENT);
}

static void fb_scroll(void)
{
    gfx_scroll_up(g_origin_x, g_origin_y, g_cols * ZENOX_FONT_WIDTH,
                  g_rows * ZENOX_FONT_HEIGHT, ZENOX_FONT_HEIGHT, ZX_COLOR_BG);
}

static void fb_newline(void)
{
    g_cur_col = 0;
    g_cur_row++;
    if (g_cur_row >= g_rows) {
        fb_scroll();
        g_cur_row = g_rows - 1;
    }
}

static void draw_str_seq(int *x, int y, const char *s, uint32_t fg)
{
    gfx_draw_text(*x, y, s, fg, ZX_COLOR_BAR);
    *x += (int)strlen(s) * ZENOX_FONT_WIDTH;
}

static void draw_bars(void)
{
    /* ---- top bar ---- */
    gfx_fill_rect(0, 0, g_width, TOPBAR_H, ZX_COLOR_BAR);
    gfx_fill_rect(0, TOPBAR_H - 1, g_width, 1, ZX_COLOR_BARLINE);

    int ty = (TOPBAR_H - ZENOX_FONT_HEIGHT) / 2;
    int tx = MARGIN_X;
    gfx_fill_rect(tx, ty, 16, 16, ZX_COLOR_ACCENT);
    gfx_draw_glyph(tx + 4, ty, 'Z', ZX_COLOR_BG, ZX_COLOR_ACCENT);

    int x = tx + 16 + 8;
    draw_str_seq(&x, ty, "ENOX OS", ZX_COLOR_WHITE);
    draw_str_seq(&x, ty, " v" ZENOX_VERSION, ZX_COLOR_ACCENT);
    draw_str_seq(&x, ty, "  |  UEFI " ZENOX_ARCH, ZX_COLOR_DIM);

    /* ---- bottom bar ---- */
    int by = g_height - BOTBAR_H;
    gfx_fill_rect(0, by, g_width, BOTBAR_H, ZX_COLOR_BAR);
    gfx_fill_rect(0, by, g_width, 1, ZX_COLOR_BARLINE);

    int ty2 = by + (BOTBAR_H - ZENOX_FONT_HEIGHT) / 2;
    int bx = MARGIN_X;
    draw_str_seq(&bx, ty2, "ZENOX", ZX_COLOR_ACCENT);
    draw_str_seq(&bx, ty2, " kernel shell  |  'help' lists commands  |  Up/Down history  |  Tab completes", ZX_COLOR_DIM);

    const char *right = "PS/2 keyboard  |  COM1 115200  |  PIT 100 Hz";
    int rx = g_width - MARGIN_X - (int)strlen(right) * ZENOX_FONT_WIDTH;
    if (rx > bx + 8) {
        gfx_draw_text(rx, ty2, right, ZX_COLOR_DIM, ZX_COLOR_BAR);
    }
}

void con_update_status(uint64_t uptime_seconds, uint64_t free_mib)
{
    if (!g_cols) {
        return;
    }
    char up[16];
    char mem[24];
    uint64_t h = uptime_seconds / 3600;
    uint64_t m = (uptime_seconds / 60) % 60;
    uint64_t s = uptime_seconds % 60;
    ksnprintf(up, sizeof(up), "%02llu:%02llu:%02llu",
              (unsigned long long)h, (unsigned long long)m, (unsigned long long)s);
    ksnprintf(mem, sizeof(mem), "%llu MiB", (unsigned long long)free_mib);

    const char *l1 = "UPTIME ";
    const char *sep = "  |  ";
    const char *l2 = "FREE ";
    int total = ((int)strlen(l1) + 8 + (int)strlen(sep) + (int)strlen(l2) + (int)strlen(mem)) * ZENOX_FONT_WIDTH;
    int ty = (TOPBAR_H - ZENOX_FONT_HEIGHT) / 2;
    int x = g_width - MARGIN_X - total;
    int clear_from = x - 16;

    gfx_fill_rect(clear_from, 0, g_width - clear_from, TOPBAR_H - 1, ZX_COLOR_BAR);
    draw_str_seq(&x, ty, l1, ZX_COLOR_DIM);
    draw_str_seq(&x, ty, up, ZX_COLOR_ACCENT);
    draw_str_seq(&x, ty, sep, ZX_COLOR_BARLINE);
    draw_str_seq(&x, ty, l2, ZX_COLOR_DIM);
    draw_str_seq(&x, ty, mem, ZX_COLOR_ACCENT);
    gfx_fill_rect(0, TOPBAR_H - 1, g_width, 1, ZX_COLOR_BARLINE);
    (void)gfx_present();
}

void console_init(void)
{
    const zx_framebuffer_t *fb = gfx_info();
    g_width = (int)fb->width;
    g_height = (int)fb->height;

    g_origin_x = MARGIN_X;
    g_origin_y = TOPBAR_H + TERM_TOP_GAP;
    g_cols = (g_width - 2 * MARGIN_X) / ZENOX_FONT_WIDTH;
    int term_h = g_height - TOPBAR_H - BOTBAR_H - TERM_TOP_GAP - TERM_BOTTOM_GAP;
    g_rows = term_h / ZENOX_FONT_HEIGHT;
    if (g_cols < 20) g_cols = 20;
    if (g_rows < 4) g_rows = 4;

    gfx_fill_rect(0, 0, g_width, g_height, ZX_COLOR_BG);
    draw_bars();
    g_cur_row = 0;
    g_cur_col = 0;
    g_fg = ZX_COLOR_TEXT;
    cursor_draw();
}

void console_clear(void)
{
    gfx_fill_rect(g_origin_x, g_origin_y, g_cols * ZENOX_FONT_WIDTH,
                  g_rows * ZENOX_FONT_HEIGHT, ZX_COLOR_BG);
    draw_bars();
    g_cur_row = 0;
    g_cur_col = 0;
    cursor_draw();
    (void)gfx_present();
}

void con_set_color(uint32_t rgb)
{
    g_fg = rgb;
}

void con_reset_color(void)
{
    g_fg = ZX_COLOR_TEXT;
}

uint32_t con_color(void)
{
    return g_fg;
}

int console_cols(void) { return g_cols; }
int console_rows(void) { return g_rows; }
int console_cursor_row(void) { return g_cur_row; }
int console_cursor_col(void) { return g_cur_col; }

void con_move_cursor(int row, int col)
{
    cursor_erase();
    if (row < 0) row = 0;
    if (row >= g_rows) row = g_rows - 1;
    if (col < 0) col = 0;
    if (col >= g_cols) col = g_cols - 1;
    g_cur_row = row;
    g_cur_col = col;
    cursor_draw();
    (void)gfx_present();
}

void con_clear_eol(void)
{
    cursor_erase();
    int x = cell_x(g_cur_col);
    int y = cell_y(g_cur_row);
    gfx_fill_rect(x, y, g_cols * ZENOX_FONT_WIDTH - (x - g_origin_x),
                  ZENOX_FONT_HEIGHT, ZX_COLOR_BG);
    cursor_draw();
    (void)gfx_present();
}

void con_fb_putc(char c, uint32_t fg)
{
    if (!g_cols) {
        return;
    }
    const bool direct = g_direct_output;
    if (c == '\t') {
        int n = 8 - (g_cur_col & 7);
        while (n-- > 0) {
            con_fb_putc(' ', fg);
        }
        return;
    }
    if (!direct) {
        cursor_erase();
    }
    switch (c) {
    case '\n':
        if (direct) {
            /* Panic path: never scroll the back buffer; clamp at the bottom. */
            g_cur_col = 0;
            if (g_cur_row + 1 < g_rows) {
                g_cur_row++;
            }
        } else {
            fb_newline();
        }
        break;
    case '\r':
        g_cur_col = 0;
        break;
    case '\b':
        if (g_cur_col > 0) g_cur_col--;
        break;
    default:
        if (direct) {
            gfx_draw_glyph_live(cell_x(g_cur_col), cell_y(g_cur_row), (uint8_t)c, fg, ZX_COLOR_BG);
        } else {
            gfx_draw_glyph(cell_x(g_cur_col), cell_y(g_cur_row), (uint8_t)c, fg, ZX_COLOR_BG);
        }
        g_cur_col++;
        if (g_cur_col >= g_cols) {
            g_cur_col = 0;
            if (g_cur_row + 1 < g_rows) g_cur_row++;
            else if (!direct) fb_newline();
        }
        break;
    }
    if (!direct) {
        cursor_draw();
        (void)gfx_present();
    }
}

static void serial_mirror(char c)
{
    if (c == '\n') {
        serial_write("\r\n");
    } else if (c == '\b') {
        serial_write("\b \b");
    } else if ((unsigned char)c >= 0x20) {
        serial_putc(c);
    }
}

void con_putc(char c)
{
    if (c == '\t') {
        int n = 8 - (g_cur_col & 7);
        while (n-- > 0) {
            con_putc(' ');
        }
        return;
    }
    serial_mirror(c);
    con_fb_putc(c, g_fg);
}

void con_write(const char *s)
{
    while (*s) {
        con_putc(*s++);
    }
}

/* Framebuffer-only output: used by the panic path after serial output so a
 * broken console cannot recurse through the mirror. */
void con_write_fb_only(const char *s)
{
    g_direct_output = true;
    while (*s) {
        con_fb_putc(*s++, ZX_COLOR_RED);
    }
    g_direct_output = false;
}
