#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef uint16_t v2_color_t;

#define V2_C565(r, g, b) \
    ((v2_color_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

#define V2_BG      V2_C565(0, 0, 0)
#define V2_PANEL   V2_C565(12, 12, 16)
#define V2_G1      V2_C565(26, 26, 32)
#define V2_G2      V2_C565(60, 60, 70)
#define V2_G3      V2_C565(128, 128, 140)
#define V2_G4      V2_C565(76, 76, 88)
#define V2_WHITE   V2_C565(238, 238, 242)
#define V2_ORANGE  V2_C565(255, 96, 28)
#define V2_RED     V2_C565(255, 36, 48)
#define V2_GREEN   V2_C565(80, 220, 120)

esp_err_t v2_display_init(void);
bool v2_display_ready(void);

void v2_display_flush(void);

// Dissolve transitions: paint a strip of the new page (h <= 8). edge_mask
// (bit 0 top, 1 bottom, 2 left, 3 right) speckles that frontier edge orange.
void v2_display_flush_strip(int x, int y, int w, int h, uint8_t edge_mask);
void v2_display_clear(v2_color_t color);
void v2_display_fill(int x, int y, int w, int h, v2_color_t color);
void v2_display_rect(int x, int y, int w, int h, v2_color_t color);
void v2_display_hline(int x, int y, int w, v2_color_t color);
void v2_display_vline(int x, int y, int h, v2_color_t color);
void v2_display_dashed_hline(int x, int y, int w, int dash, int gap, v2_color_t color);
void v2_display_pixel(int x, int y, v2_color_t color);
// Brightest pixel in a framebuffer rectangle (particle transition tiles).
v2_color_t v2_display_block_color(int x, int y, int w, int h);
// Most frequent non-background pixel in a framebuffer rectangle; used by the
// particle transition so light pages scatter their ink, not their background.
v2_color_t v2_display_block_fg(int x, int y, int w, int h, v2_color_t bg);

void v2_display_text(int x, int y, const char *text, int scale, v2_color_t color);
void v2_display_text_center(int y, const char *text, int scale, v2_color_t color);
// Draw text letter-spaced so it spans exactly w pixels starting at x.
void v2_display_text_fit(int x, int y, int w, const char *text, int scale,
                         v2_color_t color);
void v2_display_text_right(int x_right, int y, const char *text, int scale, v2_color_t color);
int v2_display_text_width(const char *text, int scale);
int v2_display_text_width_stretch(const char *text, int pw);
void v2_display_text_stretch(int x, int y, const char *text, int pw, int ph,
                             v2_color_t color);
void v2_display_text_stretch_clip(int x, int y, int max_x, const char *text,
                                  int pw, int ph, v2_color_t color);
void v2_display_text_clip(int x, int y, int max_x, const char *text, int scale,
                          v2_color_t color);
