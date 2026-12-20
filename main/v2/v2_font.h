#pragma once
/*
 * Proportional bitmap font atlas and renderer.
 *
 * An atlas is a little-endian blob whose first bytes are a v2_font_hdr_t,
 * followed by glyph_count v2_glyph_t entries, followed by the packed bitmaps at
 * hdr.bitmap_offset.
 *
 * glyph_h must be 7 — the built-in cell height. Larger type is obtained by the
 * integer `scale` argument, not by a taller glyph. An atlas with any other
 * glyph_h is rejected and the built-in 5x7 font stays active.
 *
 * baseline is reserved and required to be 7.
 *
 * BIT ORDER (opposite of the built-in 5x7 tables): rows are stored MSB-first.
 * For column c, row r occupies the bpp-bit field starting at bit r*bpp, counted
 * from the most significant bit of the column's first byte. This is the
 * opposite of the built-in 5x7 tables, which are LSB-first (bit `row`).
 *
 * EXACT LAYOUT (no implicit padding except the documented tail pad):
 *
 *   v2_font_hdr_t (12 bytes)
 *     version        offset 0   must be 1
 *     glyph_h        offset 1   must be 7
 *     baseline       offset 2   reserved, must be 7
 *     first_char     offset 3
 *     glyph_count    offset 4   uint16
 *     bpp            offset 6   1, 2 or 4
 *     reserved       offset 7
 *     bitmap_offset  offset 8   uint32, relative to the atlas start
 *
 *   v2_glyph_t (8 bytes)
 *     bitmap_off     offset 0   uint16, relative to hdr.bitmap_offset
 *     width          offset 2
 *     advance        offset 3   must be nonzero
 *     bearing_x      offset 4   int8
 *     bearing_y      offset 5   int8
 *     reserved       offset 6
 *     pad            offset 7   trailing alignment padding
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
    uint8_t  pad;        /* explicit tail padding: an external packer must
                          * write 8 bytes per glyph, not 7 */
} v2_glyph_t;

/* The wire layout above is what an external packer writes. Pin it in every
 * translation unit so a struct edit cannot silently shift glyph records. */
_Static_assert(sizeof(v2_font_hdr_t) == 12, "font header must stay 12 bytes");
_Static_assert(sizeof(v2_glyph_t) == 8,
               "glyph record is 7 bytes plus 1 byte tail padding");

/* Select the font_index'th V2_ASSET_FONT. Returns false (and falls back to the
 * built-in font) when the asset is missing, unreadable or malformed. */
bool v2_font_set_active(uint16_t font_index);
bool v2_font_active(void);

/* Advance and width in screen pixels at the requested integer scale. */
int v2_font_advance(char c, int scale);
int v2_font_text_width(const char *text, int scale);

/* Render through the framebuffer. Clipped to the panel bounds. */
void v2_font_draw(int x, int y, const char *text, int scale, v2_color_t color);

#ifndef ESP_PLATFORM
/* Test seam: supply/clear the atlas used by the host build. Activation still
 * goes through v2_font_set_active(). Passing NULL clears the active font too. */
void v2_font_test_set_atlas(const uint8_t *atlas, size_t len);
#endif
