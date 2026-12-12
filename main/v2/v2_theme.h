#pragma once
/*
 * Theme configuration: page order, quick row order, per-scene background
 * assignment and dim level, plus colour overrides.
 *
 * The firmware parses one V2_ASSET_THEME entry (version 1) into a static
 * v2_theme_cfg_t. A missing, short or version-mismatched payload leaves the
 * built-in defaults installed and v2_theme_ready() false, so the UI keeps
 * working exactly as it does without a theme.
 *
 * V2_THEME_SCENE_COUNT must equal the number of scene_t members in v2_ui.c
 * (SC_SPLASH .. SC_MON_DEVICE, 25). The cross-check lives in v2_ui.c, the only
 * translation unit that can see the enum.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef ESP_PLATFORM
#include "v2_display.h"
#else
/*
 * v2_display.h pulls in ESP-IDF's esp_err.h, which the host test build does
 * not have. The colour type is identical, and a repeated compatible typedef
 * is legal C17, so host test files may also include host_stubs.h.
 */
typedef uint16_t v2_color_t;
#endif

#define V2_THEME_MAX_PAGES 16
#define V2_THEME_MAX_QUICK 8
#define V2_THEME_SCENE_COUNT 25 /* keep in sync with scene_t in v2_ui.c */
#define V2_THEME_NO_BG 0xFF

/*
 * Wire layout shared with the browser packer (Task 10). Every field is a
 * uint8/uint16 with no implicit padding (the fourth byte, formerly reserved, now
 * carries the font index), so the
 * in-memory layout is the wire layout on ESP32-C3 and on the host.
 */
typedef struct {
    uint8_t  version;        /* must be 1 */
    uint8_t  page_count;     /* <= V2_THEME_MAX_PAGES */
    uint8_t  quick_rows;     /* <= V2_THEME_MAX_QUICK */
    uint8_t  font_index;     /* V2_ASSET_FONT ordinal, 0xFF = built-in */
    uint8_t  page_order[V2_THEME_MAX_PAGES];
    uint8_t  scene_bg[V2_THEME_SCENE_COUNT];
    uint8_t  scene_dim[V2_THEME_SCENE_COUNT];
    uint8_t  quick_row_order[V2_THEME_MAX_QUICK];
    uint16_t color_bg;
    uint16_t color_panel;
    uint16_t color_accent;
    uint16_t color_alert;
    uint16_t color_text;
    uint16_t color_text_dim;
} v2_theme_cfg_t;

/* Parse the theme entry. On any failure the defaults stay installed. */
void v2_theme_init(void);
bool v2_theme_ready(void);

uint8_t v2_theme_page_count(void);
uint8_t v2_theme_page_at(uint8_t i); /* V2_THEME_NO_BG when i >= page_count */
/*
 * Order arrays are interpreted by the UI, whose valid ranges this module does
 * not know: page_order entries that do not name a valid page must be skipped
 * by the consumer, and quick_row_order entries must be < V2_THEME_MAX_QUICK.
 */
uint8_t v2_theme_quick_row_count(void); /* 0 means "no override" */
uint8_t v2_theme_font_index(void);       /* 0xFF = use the built-in 5x7 font */
uint8_t v2_theme_quick_row_at(uint8_t i); /* V2_THEME_NO_BG when i >= quick_rows */
uint8_t v2_theme_scene_bg(uint8_t scene);  /* V2_THEME_NO_BG when out of range */
uint8_t v2_theme_scene_dim(uint8_t scene); /* 0 when out of range */

v2_color_t v2_theme_color_bg(void);
v2_color_t v2_theme_color_panel(void);
v2_color_t v2_theme_color_accent(void);
v2_color_t v2_theme_color_alert(void);
v2_color_t v2_theme_color_text(void);
v2_color_t v2_theme_color_text_dim(void);

/* Test seam: supply a payload instead of a real asset. Pass NULL to clear. */
void v2_theme_test_set_cfg(const uint8_t *cfg, size_t len);
