#include "v2_font.h"

#include <string.h>

#include "v2_font_5x7.h"

#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "v2_assets.h"

static const char *TAG = "v2_font";
#else
/*
 * Same signature as v2_display_pixel() in v2_display.h. That header cannot be
 * included directly on the host because it pulls in esp_err.h, so the host
 * declaration is repeated here and defined in tools/tests/host_stubs.c.
 */
void v2_display_pixel(int x, int y, v2_color_t color);
#endif

/* Must equal LCD_H_RES/LCD_V_RES in v2_config.h; duplicated because
 * v2_config.h is not host-safe. */
#define V2_FONT_PANEL_W 240
#define V2_FONT_PANEL_H 135

#define V2_FONT_BUILTIN_W 5
#define V2_FONT_BUILTIN_H 7
#define V2_FONT_BUILTIN_ADV 6

/* ---- active atlas ------------------------------------------------------ */

static bool s_active;
static const uint8_t *s_atlas;
static size_t s_atlas_len;
static v2_font_hdr_t s_hdr;

#ifndef ESP_PLATFORM
/* Host test seam (see v2_font_test_set_atlas). */
static const uint8_t *s_test_atlas;
static size_t s_test_len;
#endif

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

    if (h.version != 1u) {
        return false;
    }
    /* The renderer and every UI layout assume the built-in 7 px cell. Taller
     * type is produced with the integer scale argument instead. */
    if (h.glyph_h != V2_FONT_BUILTIN_H) {
        return false;
    }
    /* baseline is reserved space that must carry the same 7 px cell value. */
    if (h.baseline != V2_FONT_BUILTIN_H) {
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

    /* A zero advance would silently overprint the next glyph. */
    for (uint16_t i = 0; i < h.glyph_count; i++) {
        v2_glyph_t g;
        memcpy(&g, atlas + sizeof(v2_font_hdr_t) +
                        (size_t)i * sizeof(v2_glyph_t), sizeof(g));
        if (g.advance == 0u) {
            return false;
        }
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
    const uint8_t *data = e != NULL ? v2_assets_data(e) : NULL;
    if (data != NULL && install_atlas(data, e->length)) {
        return true;
    }
    ESP_LOGW(TAG, "font %u rejected, using built-in", (unsigned)font_index);
    return false;
#else
    (void)font_index;
    return install_atlas(s_test_atlas, s_test_len);
#endif
}

bool v2_font_active(void)
{
    return s_active;
}

#ifndef ESP_PLATFORM
void v2_font_test_set_atlas(const uint8_t *atlas, size_t len)
{
    s_test_atlas = atlas;
    s_test_len = len;
    if (atlas == NULL || len == 0u) {
        deactivate();
    }
}
#endif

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
     * Width is the visual right edge: the advances of every glyph except the
     * last, plus the last glyph's drawn bitmap width. For the built-in 5x7
     * this reduces to the historical n*advance - 2 (scale 1) / - 2 (scale 2)
     * numbers because its bitmap is CHAR_ADVANCE - 1 wide.
     */
    int total = 0;
    char last = 0;
    for (const char *p = text; *p != '\0'; p++) {
        total += v2_font_advance(*p, scale);
        last = *p;
    }

    v2_glyph_t g;
    int last_width;
    if (atlas_glyph_for(last, &g)) {
        last_width = (int)g.width * pixel_w(scale);
    } else {
        last_width = V2_FONT_BUILTIN_W * pixel_w(scale);
    }
    return total - v2_font_advance(last, scale) + last_width;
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
 * used bits downward. With glyph_h fixed at 7 this is 1 byte at bpp 1, 2 at
 * bpp 2 and 4 at bpp 4; low bits of the final byte are unused. */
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

/* Returns false when the glyph's declared width runs past the atlas blob, so
 * the caller can substitute the built-in glyph. */
static bool draw_atlas_glyph(int x, int y, const v2_glyph_t *g, int scale,
                             v2_color_t color)
{
    const size_t row_bytes = atlas_col_bytes(s_hdr.bpp, s_hdr.glyph_h);
    const size_t start = (size_t)s_hdr.bitmap_offset + (size_t)g->bitmap_off;
    const size_t span = row_bytes * (size_t)g->width;
    if (start > s_atlas_len || span > s_atlas_len - start) {
        return false;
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
    return true;
}

void v2_font_draw(int x, int y, const char *text, int scale, v2_color_t color)
{
    if (text == NULL || scale <= 0) {
        return;
    }

    for (const char *p = text; *p != '\0'; p++) {
        v2_glyph_t g;
        bool drawn = false;
        if (atlas_glyph_for(*p, &g)) {
            drawn = draw_atlas_glyph(x, y, &g, scale, color);
        }
        if (!drawn) {
            /* No atlas, an out-of-range character or a truncated glyph. */
            draw_builtin_glyph(x, y, glyph_for_char(*p), scale, color);
        }
        x += v2_font_advance(*p, scale);
        if (x >= V2_FONT_PANEL_W) {
            break;
        }
    }
}
