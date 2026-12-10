#pragma once
/*
 * Proportional bitmap font atlas and renderer.
 *
 * An atlas is a little-endian blob whose first bytes are a v2_font_hdr_t,
 * followed by glyph_count v2_glyph_t entries, followed by the packed bitmaps at
 * hdr.bitmap_offset. Each glyph bitmap is column-major: for every column the
 * rows run downwards through consecutive bpp-wide fields.
 *
 * With no atlas active every entry point reproduces the historical 5x7
 * monospace font in v2_display.c exactly (advance 6 * scale, and 12 at scale 1
 * where each glyph pixel is drawn 2 px wide and 1 px tall).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef ESP_PLATFORM
#include "v2_display.h"
#else
/*
 * v2_display.h pulls in ESP-IDF's esp_err.h, which the host test build does not
 * have. The colour type is identical, and a repeated compatible typedef is
 * legal C17, so host test files may also include host_stubs.h.
 */
typedef uint16_t v2_color_t;
#endif

typedef struct {
    uint8_t  version;
    uint8_t  glyph_h;
    uint8_t  baseline;
    uint8_t  first_char;
    uint16_t glyph_count;
    uint8_t  bpp;
    uint8_t  reserved;
    uint32_t bitmap_offset;
} v2_font_hdr_t;

typedef struct {
    uint16_t bitmap_off; /* relative to hdr.bitmap_offset */
    uint8_t  width;
    uint8_t  advance;
    int8_t   bearing_x;
    int8_t   bearing_y;
    uint8_t  reserved;
} v2_glyph_t;

/* Select the font_index'th V2_ASSET_FONT. Returns false (and falls back to the
 * built-in font) when the asset is missing, unreadable or malformed. */
bool v2_font_set_active(uint16_t font_index);
bool v2_font_active(void);

/* Advance and width in screen pixels at the requested integer scale. */
int v2_font_advance(char c, int scale);
int v2_font_text_width(const char *text, int scale);

/* Render through the framebuffer. Clipped to the panel bounds. */
void v2_font_draw(int x, int y, const char *text, int scale, v2_color_t color);

/* Test seam: supply/clear the atlas used by the host build. Activation still
 * goes through v2_font_set_active(). Passing NULL clears the active font too. */
void v2_font_test_set_atlas(const uint8_t *atlas, size_t len);
