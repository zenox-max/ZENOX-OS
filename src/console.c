#include "console.h"
#include "gfx.h"
#include "fb.h"
#include "terminal.h"
#include "console_backend.h"
#include "font8x16.h"
#include "serial.h"
#include "string.h"
#include "version.h"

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
/* Console: policy over the terminal core and the framebuffer backend   */
/* ------------------------------------------------------------------ */
static con_backend_t g_backend;
static terminal_t g_term;

static void console_present(void *ctx)
{
    (void)ctx;
    (void)gfx_present();
}

void console_init(void)
{
    const zx_framebuffer_t *fbi = gfx_info();
    const int width = (int)fbi->width;
    const int height = (int)fbi->height;
    const int margin_x = 16;
    const int top_bar = 32;
    const int bottom_bar = 26;
    const int gap_top = 10;
    const int gap_bottom = 10;
    int cols = (width - 2 * margin_x) / ZENOX_FONT_WIDTH;
    int rows = (height - top_bar - bottom_bar - gap_top - gap_bottom) / ZENOX_FONT_HEIGHT;
    if (cols < 20) {
        cols = 20;
    }
    if (rows < 4) {
        rows = 4;
    }

    con_backend_init(&g_backend, (fb_t *)gfx_context(), (fb_t *)gfx_live_context(),
                     margin_x, top_bar + gap_top, cols, rows, top_bar, bottom_bar,
                     console_present);
    terminal_init(&g_term, &g_con_backend_ops, &g_backend, cols, rows);
    terminal_set_color(&g_term, ZX_COLOR_TEXT);
    terminal_set_background(&g_term, ZX_COLOR_BG);

    (void)gfx_ctx_fill_rect((fb_t *)gfx_context(), 0, 0, width, height, ZX_COLOR_BG);
    con_backend_draw_bars(&g_backend);
    g_con_backend_ops.cursor(&g_backend, 0, 0);
}

void console_clear(void)
{
    terminal_clear(&g_term);
    con_backend_draw_bars(&g_backend);
    (void)gfx_present();
}

void con_set_color(uint32_t rgb)
{
    terminal_set_color(&g_term, rgb);
}

void con_reset_color(void)
{
    terminal_set_color(&g_term, ZX_COLOR_TEXT);
}

uint32_t con_color(void)
{
    return terminal_color(&g_term);
}

int console_cols(void) { return g_term.cols; }
int console_rows(void) { return g_term.rows; }
int console_cursor_row(void) { return g_term.cur_row; }
int console_cursor_col(void) { return g_term.cur_col; }

void con_move_cursor(int row, int col)
{
    terminal_move_cursor(&g_term, row, col);
}

void con_clear_eol(void)
{
    terminal_clear_line(&g_term);
}

void con_fb_putc(char c, uint32_t fg)
{
    terminal_putc_attr(&g_term, c, fg);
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
        int n = 8 - (g_term.cur_col & 7);
        while (n-- > 0) {
            con_putc(' ');
        }
        return;
    }
    serial_mirror(c);
    terminal_putc(&g_term, c);
}

void con_write(const char *s)
{
    while (*s) {
        con_putc(*s++);
    }
}

/* Panic output: draw straight to the live framebuffer, bypassing the back
 * buffer and presentation entirely. Serial is written first by the caller. */
void con_write_fb_only(const char *s)
{
    fb_t *const saved_target = g_backend.target;
    g_backend.target = (fb_t *)gfx_live_context();
    g_backend.direct = true;
    while (*s) {
        terminal_putc_attr(&g_term, *s++, ZX_COLOR_RED);
    }
    g_backend.direct = false;
    g_backend.target = saved_target;
}

void con_update_status(uint64_t uptime_seconds, uint64_t free_mib)
{
    con_backend_update_status(&g_backend, uptime_seconds, free_mib);
}