#include "v2_font.h"
#include <string.h>

#include "host_stubs.h"
#include "test_harness.h"

/* Build a 2-glyph atlas in a blob and point the font module at it. */
static uint8_t g_blob[1024];

static void reset_pixels(void)
{
    g_px_writes = 0;
    g_last_px = 0;
    g_last_x = -1;
    g_last_y = -1;
}

/*
 * Single-glyph 'A' atlas with an explicitly supplied bitmap. The blob length
 * is exactly header + glyph table + bitmap, so a renderer that reads past the
 * bitmap would fail the module's own bounds check.
 */
static void build_one_atlas(uint8_t bpp, uint8_t glyph_h, uint8_t width,
                            uint8_t advance, const uint8_t *bitmap,
                            size_t bitmap_len)
{
    memset(g_blob, 0, sizeof(g_blob));

    v2_font_hdr_t h;
    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.glyph_h = glyph_h;
    h.baseline = (uint8_t)(glyph_h > 2 ? glyph_h - 2 : 0);
    h.first_char = 'A';
    h.glyph_count = 1;
    h.bpp = bpp;
    h.bitmap_offset = (uint32_t)(sizeof(h) + sizeof(v2_glyph_t));
    memcpy(g_blob, &h, sizeof(h));

    v2_glyph_t g;
    memset(&g, 0, sizeof(g));
    g.width = width;
    g.advance = advance;
    memcpy(g_blob + sizeof(h), &g, sizeof(g));

    memcpy(g_blob + h.bitmap_offset, bitmap, bitmap_len);
    v2_font_test_set_atlas(g_blob, (size_t)h.bitmap_offset + bitmap_len);
    TEST_ASSERT(v2_font_set_active(0) == true);
}

void test_font(void)
{
    /* no active font -> built-in fallback, width matches the old monospace rule */
    v2_font_set_active(0);
    TEST_ASSERT(v2_font_active() == false);
    TEST_ASSERT(v2_font_advance('A', 2) == 12);          /* CHAR_ADVANCE * scale */
    TEST_ASSERT(v2_font_text_width("AB", 2) == 24 - 2);  /* n*adv - last_pixel_w */

    /* explicit built-in pins, including the 2x scale-1 stretch */
    TEST_ASSERT(v2_font_advance('A', 1) == 12);
    TEST_ASSERT(v2_font_text_width("AB", 1) == 24 - 2);
    TEST_ASSERT(v2_font_text_width("", 2) == 0);
    TEST_ASSERT(v2_font_text_width(NULL, 2) == 0);

    /* proportional font: 'A' advance 9, 'B' advance 7 */
    memset(g_blob, 0, sizeof(g_blob));
    v2_font_hdr_t h;
    memset(&h, 0, sizeof(h));
    h.glyph_h = 12;
    h.baseline = 10;
    h.first_char = 'A';
    h.glyph_count = 2;
    h.bpp = 1;
    h.bitmap_offset = sizeof(v2_font_hdr_t) + 2 * sizeof(v2_glyph_t);
    memcpy(g_blob, &h, sizeof(h));

    v2_glyph_t g;
    memset(&g, 0, sizeof(g));
    g.width = 7; g.advance = 9;
    memcpy(g_blob + sizeof(h), &g, sizeof(g));
    g.width = 5; g.advance = 7;
    memcpy(g_blob + sizeof(h) + sizeof(g), &g, sizeof(g));

    v2_font_test_set_atlas(g_blob, sizeof(g_blob));
    TEST_ASSERT(v2_font_set_active(0) == true);
    TEST_ASSERT(v2_font_active() == true);
    TEST_ASSERT(v2_font_advance('A', 2) == 18);
    TEST_ASSERT(v2_font_advance('B', 2) == 14);
    /* scale 1 applies the same 2x horizontal stretch as the built-in font */
    TEST_ASSERT(v2_font_advance('A', 1) == 18);
    TEST_ASSERT(v2_font_text_width("AB", 2) == 18 + 14 - 2);

    /* glyph outside the atlas -> built-in fallback for that char only */
    TEST_ASSERT(v2_font_advance('Z', 2) == 12);
    TEST_ASSERT(v2_font_advance('Z', 1) == 12);
    /* mixed atlas + fallback still sums per-character advances */
    TEST_ASSERT(v2_font_text_width("AZ", 2) == 18 + 12 - 2);

    /*
     * A missing character is rendered with the built-in glyph, not skipped.
     * Built-in 'Z' has 15 lit pixels; scale 1 stretches each to 2x1 pixels.
     */
    reset_pixels();
    v2_font_draw(0, 0, "Z", 1, 0x1234);
    TEST_ASSERT(g_px_writes == 30);
    TEST_ASSERT(g_last_x == 9 && g_last_y == 6);
    TEST_ASSERT(g_last_px == 0x1234);

    /*
     * Atlas rendering, bpp 1, all pixels lit: 7 columns x 12 rows, each glyph
     * pixel drawn 2 px wide and 1 px tall at scale 1.
     */
    memset(g_blob + h.bitmap_offset, 0xFF, sizeof(g_blob) - h.bitmap_offset);
    v2_font_test_set_atlas(g_blob, sizeof(g_blob));
    TEST_ASSERT(v2_font_set_active(0) == true);

    reset_pixels();
    v2_font_draw(0, 0, "A", 1, 0x1234);
    TEST_ASSERT(g_px_writes == 168);
    TEST_ASSERT(g_last_x == 13 && g_last_y == 11);

    /*
     * Review Focus #3: a long string starting at x = 232 must be cut at 239.
     * Glyph columns 4..6 of 'A' fall past the framebuffer edge and write
     * nothing; columns 0..3 contribute 4 * 12 rows * 2 x 2 px.
     */
    reset_pixels();
    v2_font_draw(232, 20, "ABABABAB", 2, 0x1234);
    TEST_ASSERT(g_px_writes == 192);
    TEST_ASSERT(g_last_x == 239);
    TEST_ASSERT(g_last_x <= 239);

    /* Vertical clipping too: 12 rows at scale 2 from y = 130 stops at 134. */
    reset_pixels();
    v2_font_draw(0, 130, "A", 2, 0x1234);
    TEST_ASSERT(g_px_writes > 0);
    TEST_ASSERT(g_last_y == 134);

    /*
     * bpp 2 packing: 12 rows need 3 packed bytes per column, rows packed from
     * the most significant used bits down. Only row 0 and row 11 are lit.
     */
    static const uint8_t bpp2_col[3] = {0xC0, 0x00, 0x03};
    build_one_atlas(2, 12, 1, 9, bpp2_col, sizeof(bpp2_col));
    reset_pixels();
    v2_font_draw(0, 0, "A", 1, 0x1234);
    TEST_ASSERT(g_px_writes == 4);
    TEST_ASSERT(g_last_x == 1 && g_last_y == 11);

    /*
     * bpp 4 packing: 12 rows need 6 packed bytes per column. Only row 0 (high
     * nibble of byte 0) and row 11 (low nibble of byte 5) are lit.
     */
    static const uint8_t bpp4_col[6] = {0x50, 0x00, 0x00, 0x00, 0x00, 0x05};
    build_one_atlas(4, 12, 1, 9, bpp4_col, sizeof(bpp4_col));
    reset_pixels();
    v2_font_draw(0, 0, "A", 1, 0x1234);
    TEST_ASSERT(g_px_writes == 4);
    TEST_ASSERT(g_last_x == 1 && g_last_y == 11);

    /*
     * Column-major orientation at bpp 1 with width 2: col 0 lights row 0,
     * col 1 lights row 8. At scale 1 columns are 2 px wide, rows 1 px tall.
     */
    static const uint8_t bpp1_cols[4] = {0x80, 0x00, 0x00, 0x80};
    build_one_atlas(1, 12, 2, 9, bpp1_cols, sizeof(bpp1_cols));
    reset_pixels();
    v2_font_draw(5, 5, "A", 1, 0x1234);
    TEST_ASSERT(g_px_writes == 4);
    TEST_ASSERT(g_last_x == 8 && g_last_y == 13);

    /* A truncated atlas is rejected and leaves the built-in font active. */
    v2_font_test_set_atlas(g_blob, sizeof(v2_font_hdr_t) - 1);
    TEST_ASSERT(v2_font_set_active(0) == false);
    TEST_ASSERT(v2_font_active() == false);

    v2_font_test_set_atlas(NULL, 0);
}
