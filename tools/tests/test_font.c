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
 * Reference encoder for the atlas bit order documented in v2_font.h: for
 * column c, row r occupies the bpp-bit field starting at bit r*bpp counted
 * from the MSB of the column's first byte. This is the opposite of the
 * built-in 5x7 tables (LSB-first). Task 13's TTF baker follows this contract.
 */
static void encode_column(uint8_t *dst, uint8_t bpp, const uint8_t *rows,
                          size_t row_count)
{
    const size_t bytes = ((size_t)7 * (size_t)bpp + 7u) / 8u;
    memset(dst, 0, bytes);
    for (size_t i = 0; i < row_count; i++) {
        const unsigned bit = (unsigned)rows[i] * (unsigned)bpp;
        const unsigned shift = 8u - (unsigned)bpp - (bit & 7u);
        dst[bit >> 3] |= (uint8_t)(((1u << bpp) - 1u) << shift);
    }
}

static size_t column_bytes(uint8_t bpp)
{
    return ((size_t)7 * (size_t)bpp + 7u) / 8u;
}

/* Single-glyph 'A' atlas with an explicitly supplied bitmap. */
static void build_one_atlas(uint8_t bpp, uint8_t width, uint8_t advance,
                            const uint8_t *bitmap, size_t bitmap_len)
{
    memset(g_blob, 0, sizeof(g_blob));

    v2_font_hdr_t h;
    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.glyph_h = 7;
    h.baseline = 7;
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

/* Two-glyph 'A','B' atlas, 7 px cell, bpp 1, every bitmap byte lit. */
static void build_ab_atlas(void)
{
    memset(g_blob, 0, sizeof(g_blob));

    v2_font_hdr_t h;
    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.glyph_h = 7;
    h.baseline = 7;
    h.first_char = 'A';
    h.glyph_count = 2;
    h.bpp = 1;
    h.bitmap_offset = (uint32_t)(sizeof(h) + 2 * sizeof(v2_glyph_t));
    memcpy(g_blob, &h, sizeof(h));

    v2_glyph_t g;
    memset(&g, 0, sizeof(g));
    g.width = 7; g.advance = 9;
    memcpy(g_blob + sizeof(h), &g, sizeof(g));
    g.width = 5; g.advance = 7;
    memcpy(g_blob + sizeof(h) + sizeof(g), &g, sizeof(g));

    memset(g_blob + h.bitmap_offset, 0xFF, sizeof(g_blob) - h.bitmap_offset);
    v2_font_test_set_atlas(g_blob, sizeof(g_blob));
    TEST_ASSERT(v2_font_set_active(0) == true);
}

static void check_bpp_roundtrip(uint8_t bpp)
{
    static const uint8_t rows[3] = {0, 3, 6};
    uint8_t col[4];
    encode_column(col, bpp, rows, 3);
    build_one_atlas(bpp, 1, 9, col, column_bytes(bpp));

    reset_pixels();
    v2_font_draw(0, 0, "A", 1, 0x1234);
    TEST_ASSERT(g_px_writes == 6);
    TEST_ASSERT(g_last_x == 1 && g_last_y == 6);
}

void test_font(void)
{
    /* no active font -> built-in fallback, width matches the old monospace rule */
    v2_font_set_active(0);
    TEST_ASSERT(v2_font_active() == false);
    TEST_ASSERT(v2_font_advance('A', 2) == 12);          /* CHAR_ADVANCE * scale */
    TEST_ASSERT(v2_font_text_width("AB", 2) == 22);       /* visual right edge */

    /* explicit built-in pins, including the 2x scale-1 stretch */
    TEST_ASSERT(v2_font_advance('A', 1) == 12);
    TEST_ASSERT(v2_font_text_width("AB", 1) == 22);
    TEST_ASSERT(v2_font_text_width("", 2) == 0);
    TEST_ASSERT(v2_font_text_width(NULL, 2) == 0);

    /* proportional font: 'A' advance 9 width 7, 'B' advance 7 width 5 */
    build_ab_atlas();
    TEST_ASSERT(v2_font_active() == true);
    TEST_ASSERT(v2_font_advance('A', 2) == 18);
    TEST_ASSERT(v2_font_advance('B', 2) == 14);
    /* scale 1 applies the same 2x horizontal stretch as the built-in font */
    TEST_ASSERT(v2_font_advance('A', 1) == 18);

    /*
     * Width is the visual right edge: sum(adv) - adv_last + width_last*pw.
     * A alone at scale 2 = 14 (the 7 px bitmap drawn 2 px per pixel). "AB"
     * leaves A's full 18 px advance, then draws B 5*2 px wide: 18 + 10 = 28.
     */
    TEST_ASSERT(v2_font_text_width("A", 2) == 14);
    TEST_ASSERT(v2_font_text_width("AB", 2) == 18 + 14 - 14 + 5 * 2);
    TEST_ASSERT(v2_font_text_width("AB", 2) == 28);

    /* glyph outside the atlas -> built-in fallback for that char only */
    TEST_ASSERT(v2_font_advance('Z', 2) == 12);
    TEST_ASSERT(v2_font_advance('Z', 1) == 12);
    /* mixed atlas + fallback: A advance 18, then built-in Z drawn 5*2 wide */
    TEST_ASSERT(v2_font_text_width("AZ", 2) == 18 + 12 - 12 + 5 * 2);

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
     * Atlas rendering, bpp 1, all pixels lit: 7 columns x 7 rows, each glyph
     * pixel drawn 2 px wide and 1 px tall at scale 1.
     */
    reset_pixels();
    v2_font_draw(0, 0, "A", 1, 0x1234);
    TEST_ASSERT(g_px_writes == 98);
    TEST_ASSERT(g_last_x == 13 && g_last_y == 6);

    /*
     * Review Focus #3: a long string starting at x = 232 must be cut at 239.
     * Glyph columns 4..6 of 'A' fall past the framebuffer edge and write
     * nothing; columns 0..3 contribute 4 * 7 rows * 2 x 2 px.
     */
    reset_pixels();
    v2_font_draw(232, 20, "ABABABAB", 2, 0x1234);
    TEST_ASSERT(g_px_writes == 112);
    TEST_ASSERT(g_last_x == 239);
    TEST_ASSERT(g_last_x <= 239);

    /* Vertical clipping too: 7 rows at scale 2 from y = 130 stops at 134. */
    reset_pixels();
    v2_font_draw(0, 130, "A", 2, 0x1234);
    TEST_ASSERT(g_px_writes == 70);
    TEST_ASSERT(g_last_y == 134);

    /* The test encoder round-trips through the renderer at every bpp. */
    check_bpp_roundtrip(1);
    check_bpp_roundtrip(2);
    check_bpp_roundtrip(4);

    /*
     * Column-major orientation at bpp 1, width 2: col 0 lights row 0, col 1
     * lights row 6. At scale 1 columns are 2 px wide, rows 1 px tall.
     */
    {
        static const uint8_t rows0[1] = {0};
        static const uint8_t rows6[1] = {6};
        uint8_t cols[2 * 1];
        encode_column(&cols[0], 1, rows0, 1);
        encode_column(&cols[1], 1, rows6, 1);
        build_one_atlas(1, 2, 9, cols, sizeof(cols));

        reset_pixels();
        v2_font_draw(5, 5, "A", 1, 0x1234);
        TEST_ASSERT(g_px_writes == 4);
        TEST_ASSERT(g_last_x == 8 && g_last_y == 11);
    }

    /*
     * A glyph that declares more bitmap bytes than the blob contains is drawn
     * with the built-in glyph instead of nothing. Built-in 'A' has 18 lit
     * pixels -> 36 writes at scale 1, last at (9,6).
     */
    {
        static const uint8_t short_bitmap[1] = {0xFF};
        build_one_atlas(1, 7, 9, short_bitmap, sizeof(short_bitmap));
        TEST_ASSERT(v2_font_active() == true);

        reset_pixels();
        v2_font_draw(0, 0, "A", 1, 0x1234);
        TEST_ASSERT(g_px_writes == 36);
        TEST_ASSERT(g_last_x == 9 && g_last_y == 6);
    }

    /* Malformed atlases are rejected and leave the built-in font active. */
    build_ab_atlas();
    g_blob[1] = 8;  /* glyph_h must be exactly 7 */
    v2_font_test_set_atlas(g_blob, sizeof(g_blob));
    TEST_ASSERT(v2_font_set_active(0) == false);
    TEST_ASSERT(v2_font_active() == false);

    build_ab_atlas();
    g_blob[2] = 0;  /* baseline must be exactly 7 */
    v2_font_test_set_atlas(g_blob, sizeof(g_blob));
    TEST_ASSERT(v2_font_set_active(0) == false);

    build_ab_atlas();
    g_blob[0] = 0;  /* version must be exactly 1 */
    v2_font_test_set_atlas(g_blob, sizeof(g_blob));
    TEST_ASSERT(v2_font_set_active(0) == false);

    build_ab_atlas();
    g_blob[12 + 3] = 0;  /* first glyph advance == 0 */
    v2_font_test_set_atlas(g_blob, sizeof(g_blob));
    TEST_ASSERT(v2_font_set_active(0) == false);

    v2_font_test_set_atlas(g_blob, sizeof(v2_font_hdr_t) - 1);
    TEST_ASSERT(v2_font_set_active(0) == false);
    TEST_ASSERT(v2_font_active() == false);

    v2_font_test_set_atlas(NULL, 0);
}
