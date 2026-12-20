#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "bootinfo.h"

#define ZX_RGB(r, g, b) (((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

bool gfx_init(const zx_framebuffer_t *fb);
const zx_framebuffer_t *gfx_info(void);

void gfx_fill_rect(int x, int y, int w, int h, uint32_t rgb);
void gfx_draw_glyph(int x, int y, uint8_t ch, uint32_t fg, uint32_t bg);
void gfx_draw_text(int x, int y, const char *s, uint32_t fg, uint32_t bg);
void gfx_scroll_up(int x, int y, int w, int h, int lines, uint32_t bg);
