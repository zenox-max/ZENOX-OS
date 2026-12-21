#include <stddef.h>
#include "zxlib.h"

/*
 * Minimal formatted output: %s %c %d %i %u %x %X %p %% with optional width,
 * zero padding and left alignment. Unsupported specifiers are printed
 * literally instead of being misinterpreted.
 */

typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
} sink_t;

static void sink_put(sink_t *s, char c)
{
    if (s->buf != NULL && s->len + 1 < s->cap) {
        s->buf[s->len] = c;
    }
    s->len++;
}

static void emit_padded(sink_t *s, const char *text, int width, int zero, int left, int numeric)
{
    int len = 0;
    while (text[len]) {
        len++;
    }
    int pad = width > len ? width - len : 0;
    if (left) {
        for (int i = 0; i < len; i++) sink_put(s, text[i]);
        for (int i = 0; i < pad; i++) sink_put(s, ' ');
        return;
    }
    if (zero && numeric) {
        int i = 0;
        if (text[0] == '-' || text[0] == '+') {
            sink_put(s, text[0]);
            i = 1;
        }
        for (int k = 0; k < pad; k++) sink_put(s, '0');
        for (; text[i]; i++) sink_put(s, text[i]);
        return;
    }
    for (int i = 0; i < pad; i++) sink_put(s, ' ');
    for (int i = 0; i < len; i++) sink_put(s, text[i]);
}

static void emit_hex(sink_t *s, unsigned long value, int upper, int min_digits, int width, int zero)
{
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char tmp[24];
    int n = 0;
    if (value == 0) {
        tmp[n++] = '0';
    }
    while (value) {
        tmp[n++] = digits[value & 0xFu];
        value >>= 4;
    }
    while (n < min_digits && n < (int)sizeof(tmp)) {
        tmp[n++] = '0';
    }
    char out[32];
    int i = 0;
    while (n) out[i++] = tmp[--n];
    out[i] = '\0';
    emit_padded(s, out, width, zero, 0, 0);
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    sink_t s = { buf, size, 0 };
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') {
            sink_put(&s, *p);
            continue;
        }
        p++;
        int zero = 0;
        int left = 0;
        int width = 0;
        if (*p == '0') {
            zero = 1;
            p++;
        } else if (*p == '-') {
            left = 1;
            p++;
        }
        while (*p >= '0' && *p <= '9') {
            width = width * 10 + (*p - '0');
            p++;
        }
        int long_arg = 0;
        if (*p == 'l') {
            long_arg = 1;
            p++;
            if (*p == 'l') {
                p++;
            }
        } else if (*p == 'z' || *p == 'j' || *p == 't') {
            long_arg = 1;
            p++;
        } else if (*p == 'h') {
            p++;
            if (*p == 'h') {
                p++;
            }
        }
        switch (*p) {
        case 's': {
            const char *v = va_arg(ap, const char *);
            emit_padded(&s, v ? v : "(null)", width, 0, left, 0);
            break;
        }
        case 'c': {
            char cbuf[2] = { (char)va_arg(ap, int), 0 };
            emit_padded(&s, cbuf, width, 0, left, 0);
            break;
        }
        case 'd':
        case 'i': {
            long v = long_arg ? va_arg(ap, long) : (long)va_arg(ap, int);
            char nb[32];
            itoa(v, nb, 10);
            emit_padded(&s, nb, width, zero, left, 1);
            break;
        }
        case 'u': {
            unsigned long v = long_arg ? va_arg(ap, unsigned long) : (unsigned long)va_arg(ap, unsigned int);
            char nb[32];
            utoa(v, nb, 10);
            emit_padded(&s, nb, width, zero, left, 1);
            break;
        }
        case 'x':
        case 'X': {
            unsigned long v = long_arg ? va_arg(ap, unsigned long) : (unsigned long)va_arg(ap, unsigned int);
            emit_hex(&s, v, *p == 'X', 0, width, zero);
            break;
        }
        case 'p': {
            unsigned long v = (unsigned long)va_arg(ap, void *);
            sink_put(&s, '0');
            sink_put(&s, 'x');
            emit_hex(&s, v, 0, 16, 0, 0);
            break;
        }
        case '%':
            sink_put(&s, '%');
            break;
        case '\0':
            sink_put(&s, '%'); /* trailing '%' is literal */
            p--;               /* and the format string ends here */
            break;
        default:
            sink_put(&s, '%');
            sink_put(&s, *p);
            break;
        }
    }
    if (buf != NULL && size > 0) {
        size_t end = s.len < size - 1 ? s.len : size - 1;
        buf[end] = '\0';
    }
    return (int)s.len;
}

int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

int printf(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    size_t len = (size_t)n < sizeof(buf) - 1 ? (size_t)n : sizeof(buf) - 1;
    (void)zx_write(ZX_STDOUT, buf, len);
    return n;
}

void puts(const char *s)
{
    (void)zx_write(ZX_STDOUT, s, strlen(s));
}

void putchar(char c)
{
    (void)zx_write(ZX_STDOUT, &c, 1);
}
