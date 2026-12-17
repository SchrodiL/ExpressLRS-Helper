#include "v2_theme.h"

#include <string.h>

#include "test_harness.h"

/*
 * Defaults must reproduce today's UI exactly: five main pages in the built-in
 * order, no backgrounds, no dim, and the stock palette. The colour values are
 * pinned as literals computed from the RGB triples in v2_display.h, so this
 * file does not simply re-apply the same macro the firmware uses.
 */
#define EXPECT_BG     0        /* V2_C565(0, 0, 0)       */
#define EXPECT_PANEL  2146     /* V2_C565(12, 12, 16)    */
#define EXPECT_ACCENT 64259    /* V2_C565(255, 96, 28)   */
#define EXPECT_ALERT  63782    /* V2_C565(255, 36, 48)   */
#define EXPECT_TEXT   61310    /* V2_C565(238, 238, 242) */
#define EXPECT_DIM    33809    /* V2_C565(128, 128, 140) */

void test_theme(void)
{
    /* no theme asset -> defaults, page order is the built-in order */
    v2_theme_test_set_cfg(NULL, 0);
    v2_theme_init();
    TEST_ASSERT(v2_theme_ready() == false);
    TEST_ASSERT(v2_theme_page_count() == 5);
    TEST_ASSERT(v2_theme_page_at(0) == 1);  /* SC_DASH */
    TEST_ASSERT(v2_theme_page_at(1) == 2);  /* SC_LINK */
    TEST_ASSERT(v2_theme_page_at(2) == 3);  /* SC_SCOPE */
    TEST_ASSERT(v2_theme_page_at(3) == 4);  /* SC_HOPS */
    TEST_ASSERT(v2_theme_page_at(4) == 5);  /* SC_DEVICE */
    TEST_ASSERT(v2_theme_page_at(5) == 0xFF);
    TEST_ASSERT(v2_theme_quick_row_at(0) == 0xFF);
    TEST_ASSERT(v2_theme_scene_bg(1) == 0xFF); /* no background by default */
    TEST_ASSERT(v2_theme_scene_dim(1) == 0);

    /* stock palette */
    TEST_ASSERT(v2_theme_color_bg() == EXPECT_BG);
    TEST_ASSERT(v2_theme_color_panel() == EXPECT_PANEL);
    TEST_ASSERT(v2_theme_color_accent() == EXPECT_ACCENT);
    TEST_ASSERT(v2_theme_color_alert() == EXPECT_ALERT);
    TEST_ASSERT(v2_theme_color_text() == EXPECT_TEXT);
    TEST_ASSERT(v2_theme_color_text_dim() == EXPECT_DIM);

    /* a theme that reverses the first two pages and points DASH at image 3 */
    uint8_t blob[256];
    memset(blob, 0, sizeof(blob));
    v2_theme_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = 1;
    cfg.page_count = 2;
    cfg.quick_rows = 2;
    cfg.page_order[0] = 2; /* SC_LINK */
    cfg.page_order[1] = 1; /* SC_DASH */
    cfg.quick_row_order[0] = 7;
    cfg.quick_row_order[1] = 8;
    cfg.scene_bg[1] = 3;
    cfg.scene_dim[1] = 128;
    cfg.color_bg = 1;
    cfg.color_panel = 2;
    cfg.color_accent = 3;
    cfg.color_alert = 4;
    cfg.color_text = 5;
    cfg.color_text_dim = 6;
    memcpy(blob, &cfg, sizeof(cfg));

    v2_theme_test_set_cfg(blob, sizeof(cfg));
    v2_theme_init();
    TEST_ASSERT(v2_theme_ready() == true);
    TEST_ASSERT(v2_theme_page_count() == 2);
    TEST_ASSERT(v2_theme_page_at(0) == 2);
    TEST_ASSERT(v2_theme_page_at(1) == 1);
    TEST_ASSERT(v2_theme_quick_row_at(0) == 7);
    TEST_ASSERT(v2_theme_quick_row_at(1) == 8);
    TEST_ASSERT(v2_theme_quick_row_at(2) == 0xFF);
    TEST_ASSERT(v2_theme_scene_bg(1) == 3);
    TEST_ASSERT(v2_theme_scene_dim(1) == 128);
    TEST_ASSERT(v2_theme_color_bg() == 1);
    TEST_ASSERT(v2_theme_color_panel() == 2);
    TEST_ASSERT(v2_theme_color_accent() == 3);
    TEST_ASSERT(v2_theme_color_alert() == 4);
    TEST_ASSERT(v2_theme_color_text() == 5);
    TEST_ASSERT(v2_theme_color_text_dim() == 6);

    /* out-of-range indices return sentinels, never read past the array */
    TEST_ASSERT(v2_theme_page_at(99) == 0xFF);
    TEST_ASSERT(v2_theme_quick_row_at(99) == 0xFF);
    TEST_ASSERT(v2_theme_scene_bg(25) == 0xFF);
    TEST_ASSERT(v2_theme_scene_dim(25) == 0);

    /* a payload one byte short of the struct is rejected, defaults stay */
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = 1;
    cfg.page_count = 2;
    cfg.page_order[0] = 2;
    memcpy(blob, &cfg, sizeof(cfg));
    v2_theme_test_set_cfg(blob, sizeof(cfg) - 1);
    v2_theme_init();
    TEST_ASSERT(v2_theme_ready() == false);
    TEST_ASSERT(v2_theme_page_count() == 5);
    TEST_ASSERT(v2_theme_page_at(0) == 1);
    TEST_ASSERT(v2_theme_scene_bg(1) == 0xFF);

    /*
     * An unknown version is rejected and defaults are installed. Version 2 with
     * a 90-byte payload is a *different* case (a v2 that is missing its style
     * byte) and is covered above; this originally used version 2 and so never
     * exercised the unknown-version branch at all.
     */
    for (int bad_ver = 0; bad_ver <= 4; bad_ver += 4) {
        memset(&cfg, 0, sizeof(cfg));
        cfg.version = (uint8_t)bad_ver;
        cfg.page_count = 2;
        cfg.page_order[0] = 2;
        memcpy(blob, &cfg, sizeof(cfg));
        v2_theme_test_set_cfg(blob, sizeof(cfg));
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == false);
        TEST_ASSERT(v2_theme_page_count() == 5);
        TEST_ASSERT(v2_theme_page_at(0) == 1);
        TEST_ASSERT(v2_theme_ui_style() == V2_THEME_UI_CLASSIC);
    }
    {
        uint8_t bad_blob[91];
        memset(bad_blob, 0, sizeof(bad_blob));
        bad_blob[0] = 255;
        v2_theme_test_set_cfg(bad_blob, sizeof(bad_blob));
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == false);
        TEST_ASSERT(v2_theme_page_count() == 5);
    }

    /* trailing bytes are ignored, for v1 and v2 alike */
    {
        uint8_t long_blob[200];
        memset(long_blob, 0, sizeof(long_blob));
        long_blob[0] = V2_THEME_VERSION_V1;
        long_blob[1] = 2;
        long_blob[4] = 5;
        v2_theme_test_set_cfg(long_blob, sizeof(long_blob));
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == true);
        TEST_ASSERT(v2_theme_page_count() == 2);
        TEST_ASSERT(v2_theme_page_at(0) == 5);
        TEST_ASSERT(v2_theme_ui_style() == V2_THEME_UI_CLASSIC);

        memset(long_blob, 0, sizeof(long_blob));
        long_blob[0] = V2_THEME_VERSION_V2;
        long_blob[1] = 2;
        long_blob[4] = 6;
        long_blob[V2_THEME_BYTES_V1] = V2_THEME_UI_ELRS;
        v2_theme_test_set_cfg(long_blob, sizeof(long_blob));
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == true);
        TEST_ASSERT(v2_theme_page_at(0) == 6);
        TEST_ASSERT(v2_theme_ui_style() == V2_THEME_UI_ELRS);

        /* a 92-byte v2 payload also works: one trailing byte */
        v2_theme_test_set_cfg(long_blob, V2_THEME_BYTES_V2 + 1);
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == true);
        TEST_ASSERT(v2_theme_ui_style() == V2_THEME_UI_ELRS);
    }

    /* a 91-byte payload with a v2 version but invalid style is rejected */
    {
        uint8_t sblob[91];
        memset(sblob, 0, sizeof(sblob));
        sblob[0] = V2_THEME_VERSION_V2;
        sblob[V2_THEME_BYTES_V1] = 2;
        v2_theme_test_set_cfg(sblob, sizeof(sblob));
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == false);
        TEST_ASSERT(v2_theme_page_count() == 5);
    }

    /* the seam is primed with an ELRS payload, then a 90-byte v1 overwrites it:
     * the stale style byte at 90 must not be read */
    {
        uint8_t v2blob[V2_THEME_BYTES_V2];
        memset(v2blob, 0, sizeof(v2blob));
        v2blob[0] = V2_THEME_VERSION_V2;
        v2blob[V2_THEME_BYTES_V1] = V2_THEME_UI_ELRS;
        v2_theme_test_set_cfg(v2blob, sizeof(v2blob));
        v2_theme_init();
        TEST_ASSERT(v2_theme_ui_style() == V2_THEME_UI_ELRS);

        uint8_t v1blob[V2_THEME_BYTES_V1];
        memset(v1blob, 0, sizeof(v1blob));
        v1blob[0] = V2_THEME_VERSION_V1;
        v2_theme_test_set_cfg(v1blob, sizeof(v1blob));
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == true);
        TEST_ASSERT(v2_theme_ui_style() == V2_THEME_UI_CLASSIC);
    }

    /* page_count above the array size is clamped, not trusted */
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = 1;
    cfg.page_count = 200;
    memcpy(blob, &cfg, sizeof(cfg));
    v2_theme_test_set_cfg(blob, sizeof(cfg));
    v2_theme_init();
    TEST_ASSERT(v2_theme_ready() == true);
    TEST_ASSERT(v2_theme_page_count() == 16);
    TEST_ASSERT(v2_theme_page_at(15) == 0); /* in range, zeroed payload */

    v2_theme_test_set_cfg(NULL, 0);
    v2_theme_init();
    TEST_ASSERT(v2_theme_quick_row_count() == 0);
    TEST_ASSERT(v2_theme_quick_row_at(0) == 0xFF);

    /* quick_rows is clamped and reported by the count accessor */
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = 1;
    cfg.page_count = 2;
    cfg.quick_rows = 3;
    cfg.quick_row_order[0] = 2;
    cfg.quick_row_order[1] = 0;
    cfg.quick_row_order[2] = 1;
    memcpy(blob, &cfg, sizeof(cfg));
    v2_theme_test_set_cfg(blob, sizeof(cfg));
    v2_theme_init();
    TEST_ASSERT(v2_theme_quick_row_count() == 3);
    TEST_ASSERT(v2_theme_quick_row_at(2) == 1);
    TEST_ASSERT(v2_theme_quick_row_at(3) == 0xFF);

    cfg.quick_rows = 200;
    memcpy(blob, &cfg, sizeof(cfg));
    v2_theme_test_set_cfg(blob, sizeof(cfg));
    v2_theme_init();
    TEST_ASSERT(v2_theme_quick_row_count() == 8);

    /* the byte is the font index now: 0xFF means built-in, any other value is
     * accepted and reported */
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = 1;
    cfg.page_count = 2;
    cfg.font_index = 3;
    memcpy(blob, &cfg, sizeof(cfg));
    v2_theme_test_set_cfg(blob, sizeof(cfg));
    v2_theme_init();
    TEST_ASSERT(v2_theme_ready() == true);
    TEST_ASSERT(v2_theme_font_index() == 3);

    /* the seam copies: a caller buffer that dies after the call is still safe */
    {
        uint8_t scratch[sizeof(v2_theme_cfg_t)];
        v2_theme_cfg_t c2;
        memset(&c2, 0, sizeof(c2));
        c2.version = 1;
        c2.page_count = 3;
        memcpy(scratch, &c2, sizeof(c2));
        v2_theme_test_set_cfg(scratch, sizeof(scratch));
        memset(scratch, 0xEE, sizeof(scratch));   /* poison the caller's buffer */
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == true);
        TEST_ASSERT(v2_theme_page_count() == 3);
    }

    v2_theme_test_set_cfg(NULL, 0);
    v2_theme_init();

    /* ---- v2 payload: the v1 prefix plus a style byte -------------------- */
    /*
     * The point of v2 is that the 90-byte prefix is unchanged: a v1 reader sees
     * the same bytes it always did, and only the version byte says "look one
     * byte further". These cases pin that contract.
     */
    {
        uint8_t v2blob[V2_THEME_BYTES_V2];
        v2_theme_cfg_t v2cfg;
        memset(&v2cfg, 0, sizeof(v2cfg));
        v2cfg.version = V2_THEME_VERSION_V2;
        v2cfg.page_count = 3;
        v2cfg.page_order[0] = 5;
        v2cfg.page_order[1] = 6;
        v2cfg.page_order[2] = 7;
        v2cfg.color_accent = 0x1234;
        memcpy(v2blob, &v2cfg, sizeof(v2cfg));
        v2blob[V2_THEME_BYTES_V1] = V2_THEME_UI_ELRS;

        v2_theme_test_set_cfg(v2blob, V2_THEME_BYTES_V2);
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == true);
        TEST_ASSERT(v2_theme_ui_style() == V2_THEME_UI_ELRS);
        TEST_ASSERT(v2_theme_page_count() == 3);
        TEST_ASSERT(v2_theme_page_at(0) == 5);
        TEST_ASSERT(v2_theme_color_accent() == 0x1234);

        /* same payload with the classic style byte */
        v2blob[V2_THEME_BYTES_V1] = V2_THEME_UI_CLASSIC;
        v2_theme_test_set_cfg(v2blob, V2_THEME_BYTES_V2);
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == true);
        TEST_ASSERT(v2_theme_ui_style() == V2_THEME_UI_CLASSIC);

        /* v2 that is one byte short (no style) is rejected */
        v2_theme_test_set_cfg(v2blob, V2_THEME_BYTES_V1);
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == false);
        TEST_ASSERT(v2_theme_ui_style() == V2_THEME_UI_CLASSIC);
        TEST_ASSERT(v2_theme_page_count() == 5);

        /* an unknown style is rejected rather than guessed */
        memcpy(v2blob, &v2cfg, sizeof(v2cfg));
        v2blob[V2_THEME_BYTES_V1] = 0x7F;
        v2_theme_test_set_cfg(v2blob, V2_THEME_BYTES_V2);
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == false);
        TEST_ASSERT(v2_theme_ui_style() == V2_THEME_UI_CLASSIC);

        /* a v1 payload never picks up a style, even if a byte follows it */
        memcpy(v2blob, &v2cfg, sizeof(v2cfg));
        v2blob[0] = V2_THEME_VERSION_V1;
        v2blob[V2_THEME_BYTES_V1] = V2_THEME_UI_ELRS;
        v2_theme_test_set_cfg(v2blob, V2_THEME_BYTES_V2);
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == true);
        TEST_ASSERT(v2_theme_ui_style() == V2_THEME_UI_CLASSIC);
        TEST_ASSERT(v2_theme_anim_speed() == 100);
        TEST_ASSERT(v2_theme_anim_curve() == V2_THEME_ANIM_CURVE_STANDARD);
    }

    /* ---- v3 payload: style plus animation speed and curve ---------------- */
    {
        uint8_t v3blob[V2_THEME_BYTES_V3];
        v2_theme_cfg_t v3cfg;
        memset(&v3cfg, 0, sizeof(v3cfg));
        v3cfg.version = V2_THEME_VERSION_V3;
        v3cfg.page_count = 2;
        v3cfg.page_order[0] = 4;
        memcpy(v3blob, &v3cfg, sizeof(v3cfg));
        v3blob[V2_THEME_BYTES_V1] = V2_THEME_UI_ELRS;
        v3blob[V2_THEME_BYTES_V2] = 175;
        v3blob[V2_THEME_BYTES_V2 + 1] = V2_THEME_ANIM_CURVE_IN_OUT;

        v2_theme_test_set_cfg(v3blob, sizeof(v3blob));
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == true);
        TEST_ASSERT(v2_theme_ui_style() == V2_THEME_UI_ELRS);
        TEST_ASSERT(v2_theme_page_count() == 2);
        TEST_ASSERT(v2_theme_page_at(0) == 4);
        TEST_ASSERT(v2_theme_anim_speed() == 175);
        TEST_ASSERT(v2_theme_anim_curve() == V2_THEME_ANIM_CURVE_IN_OUT);

        /* speed is clamped to the supported range */
        v3blob[V2_THEME_BYTES_V2] = 5;
        v2_theme_test_set_cfg(v3blob, sizeof(v3blob));
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == true);
        TEST_ASSERT(v2_theme_anim_speed() == V2_THEME_ANIM_SPEED_MIN);

        v3blob[V2_THEME_BYTES_V2] = 255;
        v2_theme_test_set_cfg(v3blob, sizeof(v3blob));
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == true);
        TEST_ASSERT(v2_theme_anim_speed() == V2_THEME_ANIM_SPEED_MAX);

        /* an unknown curve is rejected, defaults stay */
        v3blob[V2_THEME_BYTES_V2] = 100;
        v3blob[V2_THEME_BYTES_V2 + 1] = 9;
        v2_theme_test_set_cfg(v3blob, sizeof(v3blob));
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == false);
        TEST_ASSERT(v2_theme_anim_speed() == 100);
        TEST_ASSERT(v2_theme_anim_curve() == V2_THEME_ANIM_CURVE_STANDARD);

        /* v3 missing its motion bytes is rejected */
        v3blob[V2_THEME_BYTES_V2 + 1] = V2_THEME_ANIM_CURVE_LINEAR;
        v2_theme_test_set_cfg(v3blob, V2_THEME_BYTES_V2);
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == false);
        TEST_ASSERT(v2_theme_anim_speed() == 100);

        /* v2 never reads a motion byte even if one follows */
        v3blob[0] = V2_THEME_VERSION_V2;
        v3blob[V2_THEME_BYTES_V2] = 200;
        v3blob[V2_THEME_BYTES_V2 + 1] = V2_THEME_ANIM_CURVE_OUT;
        v2_theme_test_set_cfg(v3blob, sizeof(v3blob));
        v2_theme_init();
        TEST_ASSERT(v2_theme_ready() == true);
        TEST_ASSERT(v2_theme_anim_speed() == 100);
        TEST_ASSERT(v2_theme_anim_curve() == V2_THEME_ANIM_CURVE_STANDARD);
    }

    v2_theme_test_set_cfg(NULL, 0);
}
