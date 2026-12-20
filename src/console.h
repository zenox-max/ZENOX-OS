#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ZENOX UI palette (0xRRGGBB) */
#define ZX_COLOR_BG      0x0A0F1C
#define ZX_COLOR_BAR     0x111A2E
#define ZX_COLOR_BARLINE 0x1F2B45
#define ZX_COLOR_TEXT    0xD5DEEB
#define ZX_COLOR_DIM     0x7C8BA1
#define ZX_COLOR_ACCENT  0x2DD4BF
#define ZX_COLOR_ACCENT2 0x38BDF8
#define ZX_COLOR_GREEN   0x4ADE80
#define ZX_COLOR_YELLOW  0xFACC15
#define ZX_COLOR_RED     0xF87171
#define ZX_COLOR_MAGENTA 0xE879F9
#define ZX_COLOR_WHITE   0xF8FAFC
#define ZX_COLOR_BLACK   0x050810
#define ZX_COLOR_BLUE    0x60A5FA

void     console_init(void);
void     console_clear(void);

void     con_set_color(uint32_t rgb);
void     con_reset_color(void);
uint32_t con_color(void);

/* Text output: mirrored to both the framebuffer terminal and COM1. */
void     con_putc(char c);
void     con_write(const char *s);
int      kprintf(const char *fmt, ...);
int      ksnprintf(char *buf, size_t size, const char *fmt, ...);
int      kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap);

int      console_cols(void);
int      console_rows(void);
int      console_cursor_row(void);
int      console_cursor_col(void);

/* Framebuffer-only primitives used by the shell line editor. */
void     con_fb_putc(char c, uint32_t fg);
void     con_write_fb_only(const char *s);
void     con_move_cursor(int row, int col);
void     con_clear_eol(void);

/* Top/bottom bars and the live status readout. */
void     con_update_status(uint64_t uptime_seconds, uint64_t free_mib);

#ifdef __cplusplus
}
#endif
