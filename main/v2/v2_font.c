#include "v2_font.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include "v2_assets.h"
#else
/*
 * Same signature as v2_display_pixel() in v2_display.h. That header cannot be
 * included directly on the host because it pulls in esp_err.h, so the host
 * declaration is repeated here and defined in tools/tests/host_stubs.c.
 */
void v2_display_pixel(int x, int y, v2_color_t color);
#endif

/* Framebuffer bounds, pinned by the panel driver. */
#define V2_FONT_PANEL_W 240
#define V2_FONT_PANEL_H 135

#define V2_FONT_BUILTIN_W 5
#define V2_FONT_BUILTIN_H 7
#define V2_FONT_BUILTIN_ADV 6

/*
 * The built-in glyphs are duplicated from v2_display.c. v2_display.c is not
 * part of the host build (it needs ESP-IDF), yet the font module must be able
 * to draw a built-in glyph for a character that an active atlas does not
 * cover, on both host and device. Keep these tables byte-identical to the ones
 * in v2_display.c; they are column-major with bit `row` selecting row `row`.
 */
static const uint8_t s_font_digits[10][5] = {
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00},
    {0x62, 0x51, 0x49, 0x49, 0x46}, {0x22, 0x49, 0x49, 0x49, 0x36},
    {0x18, 0x14, 0x12, 0x7F, 0x10}, {0x2F, 0x49, 0x49, 0x49, 0x31},
    {0x3E, 0x49, 0x49, 0x49, 0x32}, {0x01, 0x71, 0x09, 0x05, 0x03},
    {0x36, 0x49, 0x49, 0x49, 0x36}, {0x26, 0x49, 0x49, 0x49, 0x3E},
};

static const uint8_t s_font_upper[26][5] = {
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36},
    {0x3E, 0x41, 0x41, 0x41, 0x22}, {0x7F, 0x41, 0x41, 0x22, 0x1C},
    {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x09, 0x01},
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F},
    {0x00, 0x41, 0x7F, 0x41, 0x00}, {0x20, 0x40, 0x41, 0x3F, 0x01},
    {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F},
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, {0x7F, 0x09, 0x09, 0x09, 0x06},
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46},
    {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01},
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, {0x1F, 0x20, 0x40, 0x20, 0x1F},
    {0x7F, 0x20, 0x18, 0x20, 0x7F}, {0x63, 0x14, 0x08, 0x14, 0x63},
    {0x03, 0x04, 0x78, 0x04, 0x03}, {0x61, 0x51, 0x49, 0x45, 0x43},
};

static const uint8_t s_font_lower[26][5] = {
    {0x20, 0x54, 0x54, 0x54, 0x78}, {0x7F, 0x48, 0x44, 0x44, 0x38},
    {0x38, 0x44, 0x44, 0x44, 0x20}, {0x38, 0x44, 0x44, 0x48, 0x7F},
    {0x38, 0x54, 0x54, 0x54, 0x18}, {0x08, 0x7E, 0x09, 0x01, 0x02},
    {0x0C, 0x52, 0x52, 0x52, 0x3E}, {0x7F, 0x08, 0x04, 0x04, 0x78},
    {0x00, 0x44, 0x7D, 0x40, 0x00}, {0x20, 0x40, 0x40, 0x3D, 0x00},
    {0x7F, 0x10, 0x28, 0x44, 0x00}, {0x00, 0x41, 0x7F, 0x40, 0x00},
    {0x7C, 0x04, 0x18, 0x04, 0x78}, {0x7C, 0x08, 0x04, 0x04, 0x78},
    {0x38, 0x44, 0x44, 0x44, 0x38}, {0xFC, 0x18, 0x24, 0x24, 0x18},
    {0x18, 0x24, 0x24, 0x18, 0xFC}, {0x7C, 0x08, 0x04, 0x04, 0x08},
    {0x48, 0x54, 0x54, 0x54, 0x20}, {0x04, 0x3F, 0x44, 0x40, 0x20},
    {0x3C, 0x40, 0x40, 0x20, 0x7C}, {0x1C, 0x20, 0x40, 0x20, 0x1C},
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, {0x44, 0x28, 0x10, 0x28, 0x44},
    {0x4C, 0x90, 0x90, 0x90, 0x7C}, {0x44, 0x64, 0x54, 0x4C, 0x44},
};

static const uint8_t s_font_blank[5] = {0, 0, 0, 0, 0};
static const uint8_t s_font_dot[5] = {0x00, 0x60, 0x60, 0x00, 0x00};
static const uint8_t s_font_dash[5] = {0x08, 0x08, 0x08, 0x08, 0x08};
static const uint8_t s_font_colon[5] = {0x00, 0x36, 0x36, 0x00, 0x00};
static const uint8_t s_font_pct[5] = {0x62, 0x64, 0x08, 0x13, 0x23};
static const uint8_t s_font_slash[5] = {0x20, 0x10, 0x08, 0x04, 0x02};
static const uint8_t s_font_plus[5] = {0x08, 0x08, 0x3E, 0x08, 0x08};
static const uint8_t s_font_lt[5] = {0x08, 0x14, 0x22, 0x41, 0x00};
static const uint8_t s_font_gt[5] = {0x00, 0x41, 0x22, 0x14, 0x08};
static const uint8_t s_font_underscore[5] = {0x40, 0x40, 0x40, 0x40, 0x40};
static const uint8_t s_font_bar[5] = {0x00, 0x00, 0x7F, 0x00, 0x00};
static const uint8_t s_font_bang[5] = {0x00, 0x00, 0x5F, 0x00, 0x00};
static const uint8_t s_font_query[5] = {0x02, 0x01, 0x51, 0x09, 0x06};
static const uint8_t s_font_caret[5] = {0x04, 0x02, 0x01, 0x02, 0x04};

static const uint8_t *builtin_glyph(char c)
{
    if (c >= '0' && c <= '9') {
        return s_font_digits[(int)(c - '0')];
    }
    switch (c) {
    case ' ': return s_font_blank;
    case '.': return s_font_dot;
    case '-': return s_font_dash;
    case ':': return s_font_colon;
    case '%': return s_font_pct;
    case '/': return s_font_slash;
    case '+': return s_font_plus;
    case '<': return s_font_lt;
    case '>': return s_font_gt;
    case '_': return s_font_underscore;
    case '|': return s_font_bar;
    case '!': return s_font_bang;
    case '?': return s_font_query;
    case '^': return s_font_caret;
    default: break;
    }
    if (c >= 'A' && c <= 'Z') {
        return s_font_upper[(int)(c - 'A')];
    }
    if (c >= 'a' && c <= 'z') {
        return s_font_lower[(int)(c - 'a')];
    }
    return s_font_blank;
}

/* ---- active atlas ------------------------------------------------------ */

static bool s_active;
static const uint8_t *s_atlas;
static size_t s_atlas_len;
static v2_font_hdr_t s_hdr;

/* Host test seam (see v2_font_test_set_atlas). */
static const uint8_t *s_test_atlas;
static size_t s_test_len;

static void deactivate(void)
{
    s_active = false;
    s_atlas = NULL;
    s_atlas_len = 0;
    memset(&s_hdr, 0, sizeof(s_hdr));
}

/* Copy a glyph entry out of the blob; the atlas is byte-aligned only. */
static void read_glyph(uint16_t index, v2_glyph_t *out)
{
    const uint8_t *p = s_atlas + sizeof(v2_font_hdr_t) +
                       (size_t)index * sizeof(v2_glyph_t);
    memcpy(out, p, sizeof(*out));
}

static bool install_atlas(const uint8_t *atlas, size_t len)
{
    if (atlas == NULL || len < sizeof(v2_font_hdr_t)) {
        return false;
    }

    v2_font_hdr_t h;
    memcpy(&h, atlas, sizeof(h));

    if (h.glyph_h == 0u || h.glyph_h > 64u) {
        return false;
    }
    if (h.bpp != 1u && h.bpp != 2u && h.bpp != 4u) {
        return false;
    }
    if (h.glyph_count == 0u) {
        return false;
    }
    if ((uint32_t)h.first_char + (uint32_t)h.glyph_count > 256u) {
        return false;
    }

    const size_t table_bytes =
        sizeof(v2_font_hdr_t) + (size_t)h.glyph_count * sizeof(v2_glyph_t);
    if (table_bytes > len || h.bitmap_offset < table_bytes ||
        h.bitmap_offset > len) {
        return false;
    }

    s_hdr = h;
    s_atlas = atlas;
    s_atlas_len = len;
    s_active = true;
    return true;
}

bool v2_font_set_active(uint16_t font_index)
{
    deactivate();

#ifdef ESP_PLATFORM
    const v2_asset_entry_t *e = v2_assets_find(V2_ASSET_FONT, font_index);
    if (e == NULL) {
        return false;
    }
    const uint8_t *data = v2_assets_data(e);
    if (data == NULL) {
        return false;
    }
    return install_atlas(data, e->length);
#else
    (void)font_index;
    return install_atlas(s_test_atlas, s_test_len);
#endif
}

bool v2_font_active(void)
{
    return s_active;
}

void v2_font_test_set_atlas(const uint8_t *atlas, size_t len)
{
    s_test_atlas = atlas;
    s_test_len = len;
    if (atlas == NULL || len == 0u) {
        deactivate();
    }
}

/* True when the active atlas covers c; fills *out with its glyph entry. */
static bool atlas_glyph_for(char c, v2_glyph_t *out)
{
    if (!s_active) {
        return false;
    }
    const unsigned index = (unsigned)(uint8_t)c;
    const unsigned first = (unsigned)s_hdr.first_char;
    if (index < first || index - first >= (unsigned)s_hdr.glyph_count) {
        return false;
    }
    read_glyph((uint16_t)(index - first), out);
    return true;
}

/* ---- metrics ----------------------------------------------------------- */

/* Scale 1 stretches each glyph pixel 2 px horizontally, but not vertically. */
static int scale_factor(int scale)
{
    return scale == 1 ? 2 : scale;
}

static int builtin_advance(int scale)
{
    return scale == 1 ? 2 * V2_FONT_BUILTIN_ADV : V2_FONT_BUILTIN_ADV * scale;
}

static int pixel_w(int scale)
{
    return scale == 1 ? 2 : scale;
}

static int pixel_h(int scale)
{
    return scale == 1 ? 1 : scale;
}

int v2_font_advance(char c, int scale)
{
    if (scale <= 0) {
        return 0;
    }
    v2_glyph_t g;
    if (atlas_glyph_for(c, &g)) {
        return (int)g.advance * scale_factor(scale);
    }
    return builtin_advance(scale);
}

int v2_font_text_width(const char *text, int scale)
{
    if (text == NULL || scale <= 0 || *text == '\0') {
        return 0;
    }

    /*
     * Same contract as the monospace path: the sum of the per-character
     * advances minus the width of the final drawn pixel column. The brief pins
     * ("AB", 2) at 30 with the atlas below, i.e. 18 + 14 - 2, so the trailing
     * term is the pixel width, not the last glyph's bitmap width.
     */
    int total = 0;
    for (const char *p = text; *p != '\0'; p++) {
        total += v2_font_advance(*p, scale);
    }
    return total - pixel_w(scale);
}

/* ---- rendering --------------------------------------------------------- */

/* Panel-clipped rectangle write; v2_display_pixel also clips on the device. */
static void fill_clipped(int x, int y, int w, int h, v2_color_t color)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w;
    int y1 = y + h;
    if (x1 > V2_FONT_PANEL_W) {
        x1 = V2_FONT_PANEL_W;
    }
    if (y1 > V2_FONT_PANEL_H) {
        y1 = V2_FONT_PANEL_H;
    }
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) {
            v2_display_pixel(xx, yy, color);
        }
    }
}

static void draw_builtin_glyph(int x, int y, const uint8_t *g, int scale,
                               v2_color_t color)
{
    const int pw = pixel_w(scale);
    const int ph = pixel_h(scale);
    for (int col = 0; col < V2_FONT_BUILTIN_W; col++) {
        const uint8_t bits = g[col];
        for (int row = 0; row < V2_FONT_BUILTIN_H; row++) {
            if ((bits & (1u << row)) == 0u) {
                continue;
            }
            fill_clipped(x + col * pw, y + row * ph, pw, ph, color);
        }
    }
}

/* Packed bytes per bitmap column: rows are packed from the most significant
 * used bits downward, so row r occupies the field starting at bit r * bpp
 * counted from the MSB of the column's first byte. A 12 px glyph therefore
 * needs 3 bytes per column at 2 bpp and 6 bytes per column at 4 bpp, with any
 * low bits of the final byte unused. */
static size_t atlas_col_bytes(uint8_t bpp, uint8_t glyph_h)
{
    return ((size_t)glyph_h * (size_t)bpp + 7u) / 8u;
}

/* Extract the bpp-wide field for one row of one column. */
static uint8_t atlas_field(const uint8_t *col, uint8_t bpp, int row)
{
    const unsigned bit = (unsigned)row * (unsigned)bpp;
    const uint8_t byte = col[bit >> 3];
    const unsigned shift = 8u - (unsigned)bpp - (bit & 7u);
    const unsigned mask = (1u << bpp) - 1u;
    return (uint8_t)((byte >> shift) & mask);
}

static void draw_atlas_glyph(int x, int y, const v2_glyph_t *g, int scale,
                             v2_color_t color)
{
    const size_t row_bytes = atlas_col_bytes(s_hdr.bpp, s_hdr.glyph_h);
    const size_t start = (size_t)s_hdr.bitmap_offset + (size_t)g->bitmap_off;
    const size_t span = row_bytes * (size_t)g->width;
    if (start > s_atlas_len || span > s_atlas_len - start) {
        return; /* truncated glyph: draw nothing rather than read past the blob */
    }
    const uint8_t *bitmap = s_atlas + start;

    const int pw = pixel_w(scale);
    const int ph = pixel_h(scale);
    const int gx = x + (int)g->bearing_x * pw;
    const int gy = y + (int)g->bearing_y * ph;

    /*
     * A nonzero field paints `color`; the format carries no palette or alpha,
     * so 2/4 bpp currently has the same on/off appearance as 1 bpp.
     */
    for (int col = 0; col < (int)g->width; col++) {
        const uint8_t *col_bits = bitmap + (size_t)col * row_bytes;
        for (int row = 0; row < (int)s_hdr.glyph_h; row++) {
            if (atlas_field(col_bits, s_hdr.bpp, row) == 0u) {
                continue;
            }
            fill_clipped(gx + col * pw, gy + row * ph, pw, ph, color);
        }
    }
}

void v2_font_draw(int x, int y, const char *text, int scale, v2_color_t color)
{
    if (text == NULL || scale <= 0) {
        return;
    }

    for (const char *p = text; *p != '\0'; p++) {
        v2_glyph_t g;
        if (atlas_glyph_for(*p, &g)) {
            draw_atlas_glyph(x, y, &g, scale, color);
        } else {
            /* No atlas, or a character outside its range: built-in 5x7. */
            draw_builtin_glyph(x, y, builtin_glyph(*p), scale, color);
        }
        x += v2_font_advance(*p, scale);
        if (x >= V2_FONT_PANEL_W) {
            break;
        }
    }
}
