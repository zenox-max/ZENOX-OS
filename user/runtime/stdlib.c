#include "zxlib.h"

static char *convert(unsigned long value, char *buf, int base, int upper)
{
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char tmp[70];
    int n = 0;
    if (value == 0) {
        tmp[n++] = '0';
    }
    while (value) {
        tmp[n++] = digits[value % (unsigned long)base];
        value /= (unsigned long)base;
    }
    int i = 0;
    while (n) {
        buf[i++] = tmp[--n];
    }
    buf[i] = '\0';
    return buf;
}

char *itoa(long value, char *buf, int base)
{
    if (base == 10 && value < 0) {
        buf[0] = '-';
        (void)convert((unsigned long)(-(value + 1)) + 1ul, buf + 1, 10, 0);
        return buf;
    }
    return convert((unsigned long)value, buf, base, 0); /* lowercase, like %x */
}

char *utoa(unsigned long value, char *buf, int base)
{
    return convert(value, buf, base, 0);
}

/* Parses an integer with overflow and digit validation. *end points at the
 * first unconsumed character; the caller detects errors by comparing it with
 * the start of the string (or by checking for the terminating NUL). */
long strtol(const char *s, char **end, int base)
{
    const char *start = s;
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    int negative = 0;
    if (*s == '-') {
        negative = 1;
        s++;
    } else if (*s == '+') {
        s++;
    }
    if (base == 0) {
        base = 10;
        if (s[0] == '0') {
            base = 8;
            if (s[1] == 'x' || s[1] == 'X') {
                base = 16;
                s += 2;
            }
        }
    }
    if (base < 2 || base > 16) {
        if (end) {
            *end = (char *)start;
        }
        return 0;
    }
    unsigned long value = 0;
    int digits = 0;
    int overflow = 0;
    for (;; s++) {
        int d;
        const char c = *s;
        if (c >= '0' && c <= '9') {
            d = c - '0';
        } else if (c >= 'a' && c <= 'z') {
            d = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'Z') {
            d = c - 'A' + 10;
        } else {
            break;
        }
        if (d >= base) {
            break;
        }
        if (__builtin_mul_overflow(value, (unsigned long)base, &value) ||
            __builtin_add_overflow(value, (unsigned long)d, &value)) {
            overflow = 1;
        }
        digits++;
    }
    if (end) {
        *end = (char *)s;
    }
    if (digits == 0 || overflow) {
        return 0;
    }
    return negative ? -(long)value : (long)value;
}

int atoi(const char *s)
{
    return (int)strtol(s, NULL, 10);
}
