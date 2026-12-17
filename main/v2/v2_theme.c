#include "v2_theme.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "v2_assets.h"

static const char *TAG = "theme";
#else
/*
 * Host mirror of the palette macros in v2_display.h (which cannot be included
 * without ESP-IDF headers). Keep these values identical; the host tests assert
 * the defaults as numeric constants so drift is caught.
 */
#define V2_C565(r, g, b) \
    ((v2_color_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#define V2_BG     V2_C565(0, 0, 0)
#define V2_PANEL  V2_C565(12, 12, 16)
#define V2_G3     V2_C565(128, 128, 140)
#define V2_WHITE  V2_C565(238, 238, 242)
#define V2_ORANGE V2_C565(255, 96, 28)
#define V2_RED    V2_C565(255, 36, 48)
#endif

/* Built-in V2 layout: 4+16+25+25+8 = 78 bytes of fields, then six uint16
 * colours, no trailing padding. The browser packer must match this exactly. */
_Static_assert(sizeof(v2_theme_cfg_t) == V2_THEME_BYTES_V1,
               "theme config must stay 90 bytes on the wire");
/*
 * Pin every field offset the browser packer mirrors. sizeof alone would not
 * notice two same-sized fields swapped, and a swap would silently break the
 * wire contract with tools/simulator/js/theme-format.js.
 */
_Static_assert(offsetof(v2_theme_cfg_t, page_order) == 4, "page_order offset");
_Static_assert(offsetof(v2_theme_cfg_t, scene_bg) == 20, "scene_bg offset");
_Static_assert(offsetof(v2_theme_cfg_t, scene_dim) == 45, "scene_dim offset");
_Static_assert(offsetof(v2_theme_cfg_t, quick_row_order) == 70,
               "quick_row_order offset");
_Static_assert(offsetof(v2_theme_cfg_t, color_bg) == 78, "color_bg offset");
_Static_assert(offsetof(v2_theme_cfg_t, color_text_dim) == 88,
               "color_text_dim offset");
_Static_assert(offsetof(v2_theme_cfg_t, color_text_dim) + 2 == V2_THEME_BYTES_V1,
               "colours must end the struct");
/* V2_THEME_SCENE_COUNT is checked against the real enum in v2_ui.c, the only
 * file that can see scene_t. A check here would compare the macro with
 * itself and prove nothing. */

static v2_theme_cfg_t s_cfg;
static bool s_ready;
static uint8_t s_ui_style;
static uint8_t s_anim_speed;
static uint8_t s_anim_curve;

/* Host seam. The buffer is copied so the caller's array need not outlive the
 * call; without the copy a later v2_theme_init() would read a dead stack
 * frame if the caller forgot to reset the seam. Sized for a v3 payload. */
static uint8_t s_test_cfg[V2_THEME_BYTES_V3];
static size_t s_test_len;

/* Today's UI, byte for byte: the five main pages, no backgrounds, no dim,
 * and the stock palette. */
static void install_defaults(void)
{
    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.version = V2_THEME_VERSION_V1;
    s_ui_style = V2_THEME_UI_CLASSIC;
    s_anim_speed = V2_THEME_ANIM_SPEED_DEFAULT;
    s_anim_curve = V2_THEME_ANIM_CURVE_STANDARD;
    s_cfg.page_count = 5;
    s_cfg.font_index = 0xFF;   /* built-in 5x7 */

    /* SC_DASH, SC_LINK, SC_SCOPE, SC_HOPS, SC_DEVICE */
    s_cfg.page_order[0] = 1;
    s_cfg.page_order[1] = 2;
    s_cfg.page_order[2] = 3;
    s_cfg.page_order[3] = 4;
    s_cfg.page_order[4] = 5;

    for (uint8_t i = 0; i < V2_THEME_SCENE_COUNT; i++) {
        s_cfg.scene_bg[i] = V2_THEME_NO_BG;
    }
    /* scene_dim stays 0 from the memset. */
    for (uint8_t i = 0; i < V2_THEME_MAX_QUICK; i++) {
        s_cfg.quick_row_order[i] = V2_THEME_NO_BG;
    }

    s_cfg.color_bg = V2_BG;
    s_cfg.color_panel = V2_PANEL;
    s_cfg.color_accent = V2_ORANGE;
    s_cfg.color_alert = V2_RED;
    s_cfg.color_text = V2_WHITE;
    s_cfg.color_text_dim = V2_G3;
}

/*
 * Validate and install a payload. False leaves the caller's defaults intact.
 *
 * v1 is 90 bytes and has no style byte; v2 is 91 and its last byte selects the
 * UI. Reading the style only for v2 is what keeps an old 90-byte payload
 * rendering exactly as before.
 */
static bool apply_cfg(const uint8_t *payload, size_t len)
{
    if (payload == NULL || len < V2_THEME_BYTES_V1) {
        return false;
    }

    v2_theme_cfg_t in;
    memcpy(&in, payload, sizeof(in));

    uint8_t style = V2_THEME_UI_CLASSIC;
    uint8_t speed = V2_THEME_ANIM_SPEED_DEFAULT;
    uint8_t curve = V2_THEME_ANIM_CURVE_STANDARD;
    if (in.version == V2_THEME_VERSION_V2 || in.version == V2_THEME_VERSION_V3) {
        if (len < V2_THEME_BYTES_V2) {
            return false;   /* claims v2/v3 but the style byte is missing */
        }
        style = payload[V2_THEME_BYTES_V1];
        if (style != V2_THEME_UI_CLASSIC && style != V2_THEME_UI_ELRS) {
            return false;   /* unknown style: do not guess a layout */
        }
        if (in.version == V2_THEME_VERSION_V3) {
            if (len < V2_THEME_BYTES_V3) {
                return false;   /* claims v3 but the motion bytes are missing */
            }
            speed = payload[V2_THEME_BYTES_V2];
            curve = payload[V2_THEME_BYTES_V2 + 1];
            if (curve > V2_THEME_ANIM_CURVE_MAX) {
                return false;   /* unknown curve: do not guess a shape */
            }
            if (speed < V2_THEME_ANIM_SPEED_MIN) {
                speed = V2_THEME_ANIM_SPEED_MIN;
            } else if (speed > V2_THEME_ANIM_SPEED_MAX) {
                speed = V2_THEME_ANIM_SPEED_MAX;
            }
        }
    } else if (in.version != V2_THEME_VERSION_V1) {
        return false;
    }

    if (in.page_count > V2_THEME_MAX_PAGES) {
        in.page_count = V2_THEME_MAX_PAGES;
    }
    if (in.quick_rows > V2_THEME_MAX_QUICK) {
        in.quick_rows = V2_THEME_MAX_QUICK;
    }

    s_cfg = in;
    s_ui_style = style;
    s_anim_speed = speed;
    s_anim_curve = curve;
    return true;
}

void v2_theme_init(void)
{
    s_ready = false;
    install_defaults();

    const uint8_t *payload = NULL;
    size_t len = 0;

#ifdef ESP_PLATFORM
    const v2_asset_entry_t *entry = v2_assets_find(V2_ASSET_THEME, 0);
    if (entry != NULL) {
        payload = v2_assets_data(entry);
        len = entry->length;
    }
#else
    payload = s_test_cfg;
    len = s_test_len;
#endif

    if (!apply_cfg(payload, len)) {
#ifdef ESP_PLATFORM
        ESP_LOGW(TAG, "theme config missing or invalid; using defaults");
#endif
        return;
    }
    s_ready = true;
}

bool v2_theme_ready(void)
{
    return s_ready;
}

uint8_t v2_theme_page_count(void)
{
    return s_cfg.page_count;
}

uint8_t v2_theme_page_at(uint8_t i)
{
    if (i >= s_cfg.page_count) {
        return V2_THEME_NO_BG;
    }
    return s_cfg.page_order[i];
}

uint8_t v2_theme_quick_row_at(uint8_t i)
{
    if (i >= s_cfg.quick_rows) {
        return V2_THEME_NO_BG;
    }
    return s_cfg.quick_row_order[i];
}

uint8_t v2_theme_quick_row_count(void)
{
    return s_cfg.quick_rows;
}

uint8_t v2_theme_font_index(void)
{
    return s_cfg.font_index;
}

uint8_t v2_theme_scene_bg(uint8_t scene)
{
    if (scene >= V2_THEME_SCENE_COUNT) {
        return V2_THEME_NO_BG;
    }
    return s_cfg.scene_bg[scene];
}

uint8_t v2_theme_scene_dim(uint8_t scene)
{
    if (scene >= V2_THEME_SCENE_COUNT) {
        return 0;
    }
    return s_cfg.scene_dim[scene];
}

v2_color_t v2_theme_color_bg(void)
{
    return s_cfg.color_bg;
}

v2_color_t v2_theme_color_panel(void)
{
    return s_cfg.color_panel;
}

v2_color_t v2_theme_color_accent(void)
{
    return s_cfg.color_accent;
}

v2_color_t v2_theme_color_alert(void)
{
    return s_cfg.color_alert;
}

v2_color_t v2_theme_color_text(void)
{
    return s_cfg.color_text;
}

v2_color_t v2_theme_color_text_dim(void)
{
    return s_cfg.color_text_dim;
}

uint8_t v2_theme_ui_style(void)
{
    return s_ui_style;
}

uint8_t v2_theme_anim_speed(void)
{
    return s_anim_speed;
}

uint8_t v2_theme_anim_curve(void)
{
    return s_anim_curve;
}

void v2_theme_test_set_cfg(const uint8_t *cfg, size_t len)
{
    if (cfg == NULL || len < V2_THEME_BYTES_V1) {
        s_test_len = 0;
        return;
    }
    /*
     * The seam buffer holds a full v3 payload (struct + style + motion bytes)
     * so the parser can validate complete v3 payloads without truncation.
     */
    const size_t n = len < V2_THEME_BYTES_V3 ? len : V2_THEME_BYTES_V3;
    memcpy(s_test_cfg, cfg, n);
    s_test_len = n;
}
