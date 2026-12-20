/*
 * Cross-language interop: load a container produced by the browser packer
 * (tools/simulator/js) through the real firmware parsers and assert the values.
 *
 * This is the only test that can catch the C and JS sides disagreeing while
 * their own unit tests both pass. Run via tools/tests/interop/run_interop.ps1.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "v2_assets.h"
#include "v2_font.h"
#include "v2_image.h"
#include "v2_theme.h"

static int g_fail;
static int g_pass;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);             \
            g_fail++;                                                          \
        } else {                                                               \
            g_pass++;                                                          \
        }                                                                      \
    } while (0)

static unsigned char *read_file(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) {
        fclose(f);
        return NULL;
    }
    unsigned char *buf = malloc((size_t)n);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_len = (size_t)n;
    return buf;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: interop_check <container.bin>\n");
        return 2;
    }

    size_t len = 0;
    unsigned char *blob = read_file(argv[1], &len);
    if (!blob) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 2;
    }

    /* 1. The JS container must pass the firmware's header, entry and CRC checks. */
    v2_assets_test_set_blob(blob, len);
    CHECK(v2_assets_init() == true);
    CHECK(v2_assets_ready() == true);
    CHECK(v2_assets_used_bytes() == (uint32_t)len);

    const v2_asset_entry_t *th = v2_assets_find(V2_ASSET_THEME, 0);
    const v2_asset_entry_t *im = v2_assets_find(V2_ASSET_IMAGE, 0);
    const v2_asset_entry_t *fo = v2_assets_find(V2_ASSET_FONT, 0);
    CHECK(th != NULL);
    CHECK(im != NULL);
    CHECK(fo != NULL);
    if (!th || !im || !fo) {
        v2_assets_test_set_blob(NULL, 0);
        free(blob);
        return 1;
    }
    CHECK(th->length == 90);
    CHECK(im->width == 4 && im->height == 4 && im->frame_count == 1);
    CHECK(im->flags == 2);
    CHECK(fo->length >= 40);

    /* 2. The real theme parser must read the JS theme bytes. */
    v2_theme_test_set_cfg(v2_assets_data(th), th->length);
    v2_theme_init();
    CHECK(v2_theme_ready() == true);
    CHECK(v2_theme_page_count() == 3);
    CHECK(v2_theme_page_at(0) == 2);
    CHECK(v2_theme_page_at(1) == 0);
    CHECK(v2_theme_page_at(2) == 1);
    CHECK(v2_theme_page_at(3) == 0xFF);
    CHECK(v2_theme_quick_row_count() == 3);
    CHECK(v2_theme_quick_row_at(0) == 2);
    CHECK(v2_theme_scene_bg(1) == 0x80);   /* animation namespace from JS */
    CHECK(v2_theme_scene_bg(2) == 0x00);   /* image namespace from JS */
    CHECK(v2_theme_scene_bg(0) == 0xFF);
    CHECK(v2_theme_scene_dim(2) == 128);
    CHECK(v2_theme_color_accent() == 0xfb6e);
    CHECK(v2_theme_font_index() == 1);   /* the JS packer wrote this */

    /* 3. The real image decoder must read the JS palette and indices. */
    const uint16_t *pal = v2_image_palette(im);
    CHECK(pal != NULL);
    if (pal) {
        CHECK(pal[0] == 0xF800);
        CHECK(pal[1] == 0x07E0);
    }
    uint8_t idx[16];
    memset(idx, 0xEE, sizeof(idx));
    CHECK(v2_image_decode(im, idx, sizeof(idx)) == true);
    CHECK(idx[0] == 0 && idx[1] == 1 && idx[2] == 1 && idx[3] == 0);
    CHECK(idx[4] == 0 && idx[5] == 1 && idx[6] == 1 && idx[7] == 0);

    /* 4. The real font parser must read the JS atlas and produce scaled advances. */
    v2_font_test_set_atlas(v2_assets_data(fo), fo->length);
    CHECK(v2_font_set_active(0) == true);
    CHECK(v2_font_active() == true);
    CHECK(v2_font_advance('A', 2) == 18);
    CHECK(v2_font_advance('B', 2) == 14);
    CHECK(v2_font_advance('Z', 2) == 12);   /* fell back to the built-in glyph */

    /* 5. The real animation decoder must read the JS animation entry. */
    const v2_asset_entry_t *an = v2_assets_find(V2_ASSET_ANIM, 0);
    CHECK(an != NULL);
    if (an != NULL) {
        CHECK(an->frame_count == 2);
        CHECK(an->fps_x10 == 100);
        CHECK(an->flags >= 2);
        uint8_t fa[240 * 135];
        uint8_t fb[240 * 135];
        CHECK(v2_image_decode_frame(an, 0, fa, sizeof(fa)) == true);
        CHECK(v2_image_decode_frame(an, 1, fb, sizeof(fb)) == true);
        const uint16_t *ap = v2_image_palette(an);
        CHECK(ap != NULL);
        if (ap != NULL) {
            const uint16_t c0 = ap[fa[0]];
            const uint16_t c1 = ap[fb[0]];
            CHECK(c0 != c1);                 /* red vs green */
            CHECK(fa[0] == fa[1000]);        /* frame 0 is flat */
            CHECK(fb[0] == fb[1000]);
        }
    }

    /* 6. The baked font must pass the firmware's install_atlas rules. */
    const v2_asset_entry_t *bf = v2_assets_find(V2_ASSET_FONT, 1);
    CHECK(bf != NULL);
    if (bf != NULL) {
        v2_font_test_set_atlas(v2_assets_data(bf), bf->length);
        CHECK(v2_font_set_active(0) == true);
        CHECK(v2_font_advance('A', 2) == 18);   /* advance 9 */
        CHECK(v2_font_advance('B', 2) == 14);   /* advance 7 */
        v2_font_test_set_atlas(NULL, 0);
    }

    v2_font_test_set_atlas(NULL, 0);
    v2_theme_test_set_cfg(NULL, 0);
    v2_assets_test_set_blob(NULL, 0);
    free(blob);

    printf("\ninterop: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
