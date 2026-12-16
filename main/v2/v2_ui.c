#include "v2_ui.h"

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs.h"

#include "crsf_driver.h"
#include "crsf_params.h"
#include "halfduplex_uart.h"
#include "ota_wifi.h"

#include "qrcodegen.h"
#include "v2_anim.h"
#include "v2_assets.h"
#include "v2_config.h"
#include "v2_display.h"
#include "v2_image.h"
#include "v2_key.h"
#include "v2_theme.h"

/*
 * The theme owns the palette, but this file historically painted with the
 * constants from v2_display.h. Re-point the palette macros at the theme
 * accessors so every existing call site keeps its name and gains theme
 * support. v2_display.h still defines the stock values, which v2_theme.c
 * installs as its defaults, so an absent theme renders exactly as before.
 *
 * G1/G2/G4 have no theme slot: they are the hairline separators and secondary
 * text, derived from the text-dim colour so they follow the palette instead of
 * fighting it. GREEN is a one-off "success" colour and is not in the palette.
 *
 * Everything here is a function call in a value position. That is safe because
 * no colour macro appears in a static initialiser, a case label, sizeof, or the
 * address-of operator anywhere in this file (checked exhaustively).
 */
#undef V2_BG
#undef V2_PANEL
#undef V2_WHITE
#undef V2_ORANGE
#undef V2_RED
#undef V2_G3
#undef V2_G1
#undef V2_G2
#undef V2_G4
#define V2_BG      v2_theme_color_bg()
#define V2_PANEL   v2_theme_color_panel()
#define V2_WHITE   v2_theme_color_text()
#define V2_ORANGE  v2_theme_color_accent()
#define V2_RED     v2_theme_color_alert()
#define V2_G3      v2_theme_color_text_dim()

/*
 * Dimmed derivations of the theme's dim text colour, in 5/6/5 channels. The
 * ratios are the stock values against the stock G3, rounded to eighths so the
 * default palette reproduces (26,26,32) / (60,60,70) / (76,76,88) closely; the
 * golden framebuffer test is what pins that.
 */
/*
 * Dimmed derivations of the theme's dim text colour, in 5/6/5 channels.
 *
 * The ratios are per channel, not one number: the stock G1/G2/G4 were picked
 * by hand against the stock G3 (128,128,140), so their blue channel scales
 * differently from red and green. With a single ratio the default palette came
 * out 1 LSB low in blue (6339 instead of 6340), which is exactly the kind of
 * "default look is unchanged" claim the tests exist to catch.
 *
 * These coefficients reproduce the historical G1/G2/G4 exactly when text_dim is
 * the stock value, and still scale sensibly for a custom palette.
 */
static v2_color_t theme_dim(int nr, int ng, int nb)
{
    const v2_color_t c = v2_theme_color_text_dim();
    const unsigned r = (unsigned)((c >> 11) & 0x1Fu) * (unsigned)nr / 256u;
    const unsigned g = (unsigned)((c >> 5) & 0x3Fu) * (unsigned)ng / 256u;
    const unsigned b = (unsigned)(c & 0x1Fu) * (unsigned)nb / 256u;
    return (v2_color_t)((r << 11) | (g << 5) | b);
}
#define V2_G1      theme_dim(48, 48, 64)
#define V2_G2      theme_dim(121, 121, 121)
#define V2_G4      theme_dim(152, 152, 168)

static const char *TAG = "ui";

#define MODULE_ID 0xEE
#define RADIO_ID  0xEA
#define MENU_MAX  64
#define MENU_ID_RELOAD 0xFD
#define MENU_ID_BACK   0xFE
#define MENU_ID_ALL    0xFC
#define MENU_DIR_ALL   0xFF
#define MENU_STACK_MAX 8

// Reference layout is 160x80; this panel is 240x135, so most sizes below are
// the reference geometry scaled by ~1.5 and rounded to the 5x7 font grid.
#define HDR_H   20

/*
 * Scenes, indexed the way the theme indexes them: a theme entry names a scene
 * by its position in this enum, so V2_THEME_SCENE_COUNT must match. The
 * cross-check below fails the build when a scene is added here without
 * widening the theme.
 *
 * SC_DASH, SC_LINK, SC_SCOPE and SC_HOPS are still drawn but unreachable:
 * handle_key from SC_DEVICE maps LEFT/RIGHT to the quick carousel, CENTER to
 * SC_MODEL, DOWN to SC_BINDING and UP to SC_PROFILE, so no path leads to
 * them. The theme's page order therefore drives the quick carousel pages
 * (quick_page_step), not these four.
 */
typedef enum {
    SC_SPLASH = 0,
    SC_DASH,
    SC_LINK,
    SC_SCOPE,
    SC_HOPS,
    SC_DEVICE,
    SC_MODEL,
    SC_QUICK,
    SC_BINDING,
    SC_KEYPAD,
    SC_MENU,
    SC_VALUE,
    SC_STREDIT,
    SC_BIND,
    SC_WIFI,
    SC_BLE,
    SC_OTA_WIFI,
    SC_PROFILE,
    SC_PROFILE_SLOT,
    SC_PROFILE_CONFIRM,
    SC_MON_HOME,
    SC_MON_STATS,
    SC_MON_CHANNELS,
    SC_MON_RAW,
    SC_MON_DEVICE,
} scene_t;

_Static_assert(SC_MON_DEVICE + 1 == V2_THEME_SCENE_COUNT,
               "theme scene count must match the scene_t enum");

typedef struct {
    bool monitor;
    scene_t scene;
    uint32_t scene_ms;
    uint32_t splash_until;
    uint32_t last_draw_ms;
    uint32_t last_poll_ms;
    uint32_t last_hist_ms;
    uint32_t last_fps_ms;
    uint32_t last_input_ms;    // last key event, drives the OTA idle timer
    bool prev_connected;       // module link edge detection
    scene_t ota_return_scene;  // page restored when the hotspot closes
    uint32_t ota_restart_ms;   // 0 = none; deadline to reboot after OTA

    crsf_status_t status;
    crsf_link_stats_t link;
    crsf_monitor_t mon;
    uint32_t prev_radio_frames;
    uint32_t prev_module_frames;
    uint32_t radio_fps;
    uint32_t module_fps;
    uint32_t listen_baud;

    uint8_t hist_lq[V2_UI_HISTORY_LEN];
    uint8_t hist_r1[V2_UI_HISTORY_LEN];
    uint8_t hist_r2[V2_UI_HISTORY_LEN];
    uint16_t hist_head;
    uint16_t hist_count;

    uint8_t wf[16][60];
    uint8_t wf_head;

    bool params_loaded;
    bool load_requested;
    bool rebuild_pending;
    bool reload_scheduled;
    bool refresh_quiet;
    uint32_t reload_due_ms;
    uint32_t params_rev;
    uint8_t menu_ids[MENU_MAX];
    char menu_names[MENU_MAX][24];
    int menu_n;
    int menu_sel;
    int menu_top;
    uint8_t menu_dir;
    uint8_t menu_stack_dir[MENU_STACK_MAX];
    uint8_t menu_stack_sel[MENU_STACK_MAX];
    uint8_t menu_stack_n;
    int16_t id_rate;
    int16_t id_power;
    int16_t id_tlm;
    int16_t id_temp;
    int16_t id_dynamic;

    uint8_t edit_id;
    crsf_param_field_t edit_field;
    int32_t edit_raw;
    int32_t edit_sel;
    int edit_orig_frac;
    int edit_orig_sel;
    char edit_str[64];
    uint8_t edit_pos;
    uint8_t edit_max;
    char rf_band[8];
    uint8_t rf_ant;
    uint8_t model_sel;
    uint8_t model_row;         // 0 = model id, 1 = model match
    int8_t model_row_from;     // previous row, animates the carousel
    uint32_t model_row_ms;
    uint32_t model_val_ms;     // last value change, forces full redraws
    bool model_edit;           // row was clicked and can be changed
    int16_t id_model_match;    // "Model Match" select parameter
    uint8_t mm_opt;            // 0 = off, 1 = on
    bool rx_connected;
    crsf_elrs_status_t elrs;
    uint32_t next_rx_req_ms;
    uint32_t rf_refresh_ms;

    int8_t quick_sel;          // 0..rows-1
    bool quick_edit;
    uint8_t quick_page;        // 0 = RATE/TELE/SWCH, 1 = PWR/DYN/FAN
    uint8_t quick_rows;
    int8_t quick_id[8];        // parameter id per page slot
    uint8_t quick_opt[8];      // pending/current option index
    uint8_t quick_cnt[8];      // option count (1 for plain numbers)
    uint8_t quick_row_kind[8];
    uint8_t quick_row_slot[8];
    int8_t quick_sel_from;     // previous row, animates the side bars
    uint32_t quick_sel_ms;
    int8_t quick_val_dir;      // option switch animation direction
    uint32_t quick_val_ms;
    int8_t quick_row_dir;      // UP/DOWN row switch animation direction
    int16_t hatch_x;           // hatch rect, for the edit-flow strip flush
    int16_t hatch_y;
    int16_t hatch_w;
    bool hatch_flush_on;       // panel is being updated strip-wise
    bool ant_flush_on;         // antenna icon is being updated strip-wise
    uint32_t last_full_ms;     // last full-frame flush

    uint8_t bind_sel;          // 0 = set phrase, 1 = bind
    uint8_t phrase_len;
    char phrase[8];
    uint8_t key_sel;           // 0..11 on the keypad grid
    uint32_t uid_req_ms;
    uint32_t bind_flash_until; // BIND button stays inverted until this time

    uint8_t profile_sel;       // 0..2 on the profile overview
    uint8_t profile_slot;      // slot being viewed
    uint8_t profile_btn;       // 0 = overwrite/save, 1 = apply
    uint8_t profile_confirm;   // 0 = save, 1 = apply
    int8_t profile_sel_dir;    // slot-strip slide direction
    uint32_t profile_sel_ms;
    uint8_t profile_btn_from;  // Overwrite/Apply preselection animation
    uint32_t profile_btn_ms;

    bool lock_armed;           // WiFi / BLE status page holds the UI
    int8_t lock_cmd_id;        // command parameter behind that page
    uint32_t lock_grace_until; // ignore "idle" until the start response lands

    uint32_t pad_rng;          // gamepad stick wander, LCG state
    int8_t pad_x0;             // glide start, offset from the cross centre
    int8_t pad_y0;
    int8_t pad_x1;             // glide target
    int8_t pad_y1;
    uint32_t pad_t0;           // glide start time
    uint16_t pad_dur;          // glide duration, ms
    uint32_t pad_next_ms;      // next wander target no earlier than this
    uint32_t pad_last_ms;      // last strip push of the gamepad icon
    int32_t live_phase;        // LAST hatch phase painted on the LIVE banner
    bool pad_flush_on;         // gamepad icon is being updated strip-wise

    bool slide_active;         // page transition in progress
    int8_t slide_axis;         // kept for the call sites, dissolve is uniform
    int8_t slide_dir;
    bool slide_ripple;         // radial reveal instead of an edge peel
    int slide_reveal;          // last dissolve stage painted (-1 = none)
    uint32_t slide_start_ms;
    uint32_t dissolve_seed;    // per-transition pattern seed

    int8_t sel_from;           // previous bind_sel, animates the marker
    uint32_t sel_anim_ms;

    char toast[32];
    uint32_t toast_until;
} ui_state_t;

static ui_state_t s;

// One decoded 240x135 frame of palette indices, allocated from the heap the
// first time a scene maps a background. A static array would overflow
// dram0_0_seg by ~4.5 KB; the runtime heap has ~100 KB from _heap_start, so
// the plan's 32.4 KB budget fits here without touching the static image.
static uint8_t *s_bg_indices;
static int16_t s_bg_entry = -1;   // scene_bg value currently decoded, -1 = none
static int16_t s_bg_bad = -1;     // scene_bg value that already failed, -1 = none
static bool s_bg_active;

// The theme's scene_bg value is one byte and names an asset in one of two
// namespaces. v2_assets_find() counts entries per type, so without a namespace
// bit the same ordinal would name both the Nth image and the Nth animation and
// the editor could not express "image 3 here, animation 0 there":
//
//   0xFF          no background (the built-in default)
//   0x00 .. 0x7F  the Nth static image entry
//   0x80 | n      the Nth animation entry, n in 0x00 .. 0x7F
//
// s_bg_entry and s_bg_bad above are keyed on that full, unmasked value, so an
// image and an animation that share an ordinal never share a cache slot or a
// failure latch.

// Animation state, shared with the static path above: the same index buffer,
// the same decode latch and the same s_bg_entry marker. s_bg_frame is the frame
// of the clip currently in the buffer, so a clip costs one decode per frame
// change and nothing while the index holds still. s_bg_t0 is the clip's start,
// re-armed whenever the scene changes so a new clip begins at frame 0.
// s_bg_animating records that the last paint_background() blitted a live frame;
// the UI loop's strip-only fast paths honour it so a clip never freezes.
static int32_t s_bg_frame = -1;   // animation frame currently decoded, -1 = none
static uint32_t s_bg_t0;          // now_ms() when the current clip started
static int16_t s_bg_scene = -1;   // scene s_bg_t0 belongs to, -1 = none
static bool s_bg_animating;       // an animation frame was painted last time

static void draw_stredit(void);
/* ELRS header bar: used by the diagnostic pages defined above the ELRS block. */
static void elrs_header(const char *title, const char *right, bool live);

/*
 * Forward declarations for the ELRS-style pages. They are defined before
 * draw_device but use helpers declared further down, so the prototypes come
 * first.
 */
static const char *quick_label(int row);
static void quick_row_value(int row, char *out, size_t n);

// ---------------------------------------------------------------- helpers

static uint32_t now_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

static bool time_due(uint32_t now, uint32_t deadline)
{
    return (int32_t)(now - deadline) >= 0;
}

static void toast(const char *text)
{
    strncpy(s.toast, text, sizeof(s.toast) - 1);
    s.toast[sizeof(s.toast) - 1] = '\0';
    s.toast_until = now_ms() + 1200;
}

static void slide_begin(int axis, int dir)
{
    s.slide_axis = (int8_t)axis;
    s.slide_dir = (int8_t)dir;
    s.slide_ripple = false;
    s.slide_reveal = -1;
    s.dissolve_seed = now_ms() * 2654435761u + 0x1234567u;
    s.slide_active = true;
    s.slide_start_ms = now_ms();
}

// Dissolve pattern: the page peels in from the edge the key points at.
// Every tile's stage follows its position along that axis plus a random
// +/-1-stage jitter, so the frontier is ragged rather than a straight band.
#define DISS_TILE 4
#define DISS_COLS ((LCD_H_RES + DISS_TILE - 1) / DISS_TILE)
#define DISS_ROWS ((LCD_V_RES + DISS_TILE - 1) / DISS_TILE)

// The model page ripples out from the centre of the device page's white
// model box (x 150..239, full height) on entry, and contracts back into it
// on exit, instead of peeling in from an edge. The per-tile stage is fixed,
// so it is baked once when the transition starts - a sqrtf per tile per
// frame would be far too slow on the C3.
#define RIPPLE_CX 195
#define RIPPLE_CY 67
#define RIPPLE_MAX 205   // farthest tile centre from that point, in px

static uint8_t s_rip_stage[DISS_ROWS][DISS_COLS];

static void ripple_table_build(void)
{
    for (int ty = 0; ty < DISS_ROWS; ty++) {
        for (int tx = 0; tx < DISS_COLS; tx++) {
            const int cx = tx * DISS_TILE + DISS_TILE / 2;
            const int cy = ty * DISS_TILE + DISS_TILE / 2;
            const int dx = cx - RIPPLE_CX;
            const int dy = cy - RIPPLE_CY;
            const int dist = (int)(sqrtf((float)(dx * dx + dy * dy)) + 0.5f);
            int stage = dist * V2_UI_DISSOLVE_STEPS / RIPPLE_MAX;
            if (stage >= V2_UI_DISSOLVE_STEPS) {
                stage = V2_UI_DISSOLVE_STEPS - 1;
            }
            s_rip_stage[ty][tx] = (uint8_t)stage;
        }
    }
}

static uint32_t diss_hash(int tx, int ty)
{
    uint32_t h = s.dissolve_seed ^ ((uint32_t)tx * 0x9E3779B1u) ^
                 ((uint32_t)ty * 0x85EBCA77u);
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    return h;
}

static int diss_stage(int tx, int ty)
{
    int pos;
    int span;
    if (s.slide_ripple) {
        // ripple: stage follows the distance from the model box centre -
        // rings expand outwards on the way in, and contract inwards on the
        // way out (the farthest tiles go first)
        int stage = s_rip_stage[ty][tx];
        if (s.slide_dir < 0) {
            stage = V2_UI_DISSOLVE_STEPS - 1 - stage;
        }
        stage += (int)(diss_hash(tx, ty) % 3) - 1;   // ragged +/-1 stage
        if (stage < 0) {
            stage = 0;
        }
        if (stage >= V2_UI_DISSOLVE_STEPS) {
            stage = V2_UI_DISSOLVE_STEPS - 1;
        }
        return stage;
    }
    if (s.slide_axis == 1) {
        // dir +1 = page peels in from the right, -1 from the left
        pos = (s.slide_dir > 0) ? (DISS_COLS - 1 - tx) : tx;
        span = DISS_COLS;
    } else {
        // dir +1 = peels in from the bottom, -1 from the top
        pos = (s.slide_dir > 0) ? (DISS_ROWS - 1 - ty) : ty;
        span = DISS_ROWS;
    }
    int stage = pos * V2_UI_DISSOLVE_STEPS / span;
    stage += (int)(diss_hash(tx, ty) % 3) - 1;   // ragged +/-1 stage
    if (stage < 0) {
        stage = 0;
    }
    if (stage >= V2_UI_DISSOLVE_STEPS) {
        stage = V2_UI_DISSOLVE_STEPS - 1;
    }
    return stage;
}

// 0 = untouched, 1 = paint plain, 2 = paint with an orange frontier edge
static int diss_tile_action(int tx, int ty, int prev, int stage, uint8_t *mask)
{
    const int th = diss_stage(tx, ty);
    *mask = 0;
    if (th == prev) {
        return 1;    // age last frame's orange edge into the page
    }
    if (th <= prev || th > stage) {
        return 0;
    }
    if (th < stage) {
        return 1;    // stage was skipped by a slow frame
    }
    uint8_t m = 0;
    if (ty > 0 && diss_stage(tx, ty - 1) > stage) {
        m |= 1u << 0;
    }
    if (ty + 1 < DISS_ROWS && diss_stage(tx, ty + 1) > stage) {
        m |= 1u << 1;
    }
    if (tx > 0 && diss_stage(tx - 1, ty) > stage) {
        m |= 1u << 2;
    }
    if (tx + 1 < DISS_COLS && diss_stage(tx + 1, ty) > stage) {
        m |= 1u << 3;
    }
    *mask = m;
    return 2;
}

static void scene_slide(scene_t target, int axis, int dir)
{
    s.scene = target;
    s.scene_ms = now_ms();
    slide_begin(axis, dir);
}

// The model settings page ripples in from the centre of the device page's
// white model box and contracts back into it on the way out; the frontier
// keeps the usual orange peel either way.
static void scene_ripple(scene_t target, int dir)
{
    scene_slide(target, 0, dir);
    s.slide_ripple = true;
    ripple_table_build();
}

static void schedule_param_refresh(void)
{
    s.reload_scheduled = true;
    s.refresh_quiet = true;      // background refresh, no REFRESH/READY toasts
    s.reload_due_ms = now_ms() + 600;
}

static bool link_fresh(void)
{
    return s.link.valid &&
           (TickType_t)(xTaskGetTickCount() - s.link.last_tick) < pdMS_TO_TICKS(V2_UI_STALE_MS);
}

static TickType_t monitor_last_tick(void)
{
    const TickType_t a = s.mon.last_radio_tick;
    const TickType_t b = s.mon.last_module_tick;
    return (TickType_t)(a - b) > 0x80000000U ? b : a;
}

static bool monitor_fresh(void)
{
    return s.mon.total_frames > 0 &&
           (TickType_t)(xTaskGetTickCount() - monitor_last_tick()) < pdMS_TO_TICKS(V2_UI_STALE_MS);
}

static bool rc_fresh(void)
{
    return s.mon.channels_valid &&
           (TickType_t)(xTaskGetTickCount() - s.mon.last_radio_tick) < pdMS_TO_TICKS(V2_UI_STALE_MS);
}

static void fmt_baud(uint32_t baud, char *out, size_t n)
{
    if (baud % 1000000U == 0U) {
        snprintf(out, n, "%luM", (unsigned long)(baud / 1000000U));
    } else if (baud >= 1000000U) {
        const uint32_t whole = baud / 1000000U;
        const uint32_t frac = (baud % 1000000U) / 10000U;
        if (frac % 10U == 0U) {
            snprintf(out, n, "%lu.%01luM", (unsigned long)whole,
                     (unsigned long)(frac / 10U));
        } else {
            snprintf(out, n, "%lu.%02luM", (unsigned long)whole,
                     (unsigned long)frac);
        }
    } else {
        snprintf(out, n, "%luK", (unsigned long)(baud / 1000U));
    }
}

static void fmt_age(TickType_t tick, char *out, size_t n)
{
    if (tick == 0) {
        snprintf(out, n, "--");
        return;
    }
    const uint32_t age = (uint32_t)(xTaskGetTickCount() - tick) * portTICK_PERIOD_MS;
    if (age < 1000U) {
        snprintf(out, n, "%lums", (unsigned long)age);
    } else {
        snprintf(out, n, "%lu.%lus", (unsigned long)(age / 1000U),
                 (unsigned long)((age % 1000U) / 100U));
    }
}

static const char *rf_mode_name(uint8_t mode)
{
    static const char *names[] = {
        "4Hz", "25Hz", "50Hz", "100Hz", "150Hz", "200Hz",
        "250Hz", "500Hz", "1K", "2K", "4K", "8K",
    };
    return mode < sizeof(names) / sizeof(names[0]) ? names[mode] : "?";
}

static const char *power_name(uint8_t level)
{
    static const char *names[] = {
        "0mW", "10mW", "25mW", "50mW", "100mW", "250mW",
        "500mW", "1W", "2W", "3W", "4W",
    };
    return level < sizeof(names) / sizeof(names[0]) ? names[level] : "?";
}

// ---------------------------------------------------------------- history

static int hist_get(const uint8_t *hist, int i)
{
    const int start = (s.hist_head + V2_UI_HISTORY_LEN - s.hist_count) % V2_UI_HISTORY_LEN;
    return hist[(start + i) % V2_UI_HISTORY_LEN];
}

static void hist_push(uint8_t lq, uint8_t r1, uint8_t r2)
{
    s.hist_lq[s.hist_head] = lq;
    s.hist_r1[s.hist_head] = r1;
    s.hist_r2[s.hist_head] = r2;
    s.hist_head = (uint16_t)((s.hist_head + 1) % V2_UI_HISTORY_LEN);
    if (s.hist_count < V2_UI_HISTORY_LEN) {
        s.hist_count++;
    }
}

static void wf_push(const uint16_t *channels)
{
    for (int r = 0; r < 16; r++) {
        int v = channels[r];
        if (v < 172) v = 172;
        if (v > 1811) v = 1811;
        s.wf[r][s.wf_head] = (uint8_t)((v - 172) * 255 / (1811 - 172));
    }
    s.wf_head = (uint8_t)((s.wf_head + 1) % 60);
}

// ---------------------------------------------------------------- params

static bool name_contains(const char *name, const char *needle)
{
    const size_t nl = strlen(needle);
    for (const char *p = name; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] &&
               toupper((unsigned char)p[i]) == toupper((unsigned char)needle[i])) {
            i++;
        }
        if (i == nl) {
            return true;
        }
    }
    return false;
}

static uint8_t field_type(const crsf_param_field_t *f)
{
    return f->type & 0x7F;
}

static void dashboard_scan(void)
{
    s.id_rate = s.id_power = s.id_tlm = s.id_temp = s.id_dynamic = -1;
    const uint8_t count = crsf_params_get_count(MODULE_ID);
    for (uint8_t id = 1; id <= count && id < CRSF_PARAM_MAX; id++) {
        crsf_param_field_t f;
        if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
            continue;
        }
        if (s.id_rate < 0 && name_contains(f.name, "RATE")) s.id_rate = id;
        if (s.id_power < 0 && name_contains(f.name, "POWER") &&
            !name_contains(f.name, "DYNAMIC")) s.id_power = id;
        if (s.id_tlm < 0 && (name_contains(f.name, "TELEM") || name_contains(f.name, "TLM"))) {
            s.id_tlm = id;
        }
        if (s.id_temp < 0 && name_contains(f.name, "TEMP")) s.id_temp = id;
        if (s.id_dynamic < 0 && name_contains(f.name, "DYNAMIC")) s.id_dynamic = id;
    }
}

static void menu_add(uint8_t id, const char *name)
{
    if (s.menu_n >= MENU_MAX) {
        return;
    }
    s.menu_ids[s.menu_n] = id;
    strncpy(s.menu_names[s.menu_n], name, sizeof(s.menu_names[0]) - 1);
    s.menu_names[s.menu_n][sizeof(s.menu_names[0]) - 1] = '\0';
    s.menu_n++;
}

#if V2_UI_DUMP_PARAMS
static void dump_param_tree(void)
{
    const uint8_t count = crsf_params_get_count(MODULE_ID);
    for (uint8_t id = 0; id <= count && id < CRSF_PARAM_MAX; id++) {
        crsf_param_field_t f;
        if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
            continue;
        }
        ESP_LOGI(TAG, "P%02u par=%02u t=%02u hid=%d name=%s opts=%s val=%lu",
                 id, f.parent, field_type(&f), f.hidden, f.name, f.values,
                 (unsigned long)f.value);
    }
}
#endif

static void rebuild_menu(void)
{
    if (s.menu_dir != 0 && s.menu_dir != MENU_DIR_ALL) {
        crsf_param_field_t df;
        if (!crsf_params_get_field_snapshot(MODULE_ID, s.menu_dir, &df) ||
            field_type(&df) != PARAM_FIELD_FOLDER) {
            s.menu_dir = 0;
            s.menu_stack_n = 0;
        }
    }

    s.menu_n = 0;
    s.menu_sel = 0;
    s.menu_top = 0;
    dashboard_scan();

    if (s.menu_dir == 0) {
        menu_add(MENU_ID_RELOAD, "RELOAD PARAMS");
    } else {
        menu_add(MENU_ID_BACK, "BACK");
    }

    const uint8_t count = crsf_params_get_count(MODULE_ID);
    for (uint8_t id = 1; id <= count && id < CRSF_PARAM_MAX; id++) {
        crsf_param_field_t f;
        if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
            continue;
        }
        if (f.hidden || f.name[0] == '\0' || f.parent != s.menu_dir) {
            continue;
        }
        const uint8_t t = field_type(&f);
        if (t == PARAM_FIELD_INFO || t == PARAM_FIELD_BACK ||
            t == PARAM_FIELD_DEVICE || t == PARAM_FIELD_DEVICE_FOLDER ||
            t == PARAM_FIELD_OUT_OF_RANGE ||
            t == PARAM_FIELD_UINT64 || t == PARAM_FIELD_INT64) {
            continue;
        }
        menu_add(id, f.name);
    }

    s.params_loaded = crsf_params_is_loaded(MODULE_ID);
    ESP_LOGI(TAG, "menu dir %u: %d entries", (unsigned)s.menu_dir, s.menu_n);
}

static bool param_get(int16_t id, crsf_param_field_t *out)
{
    return id >= 0 && crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)id, out);
}

static int select_count(const char *values)
{
    if (!values || !values[0]) {
        return 0;
    }
    int n = 1;
    for (const char *p = values; *p; p++) {
        if (*p == ';') {
            n++;
        }
    }
    return n;
}

static const char *select_option(const char *values, int idx, char *buf, size_t n)
{
    if (!values || idx < 0) {
        return NULL;
    }
    const char *p = values;
    int cur = 0;
    while (*p && cur < idx) {
        if (*p == ';') {
            cur++;
        }
        p++;
    }
    if (cur != idx) {
        return NULL;
    }
    const char *end = strchr(p, ';');
    size_t len = end ? (size_t)(end - p) : strlen(p);
    if (len >= n) {
        len = n - 1;
    }
    memcpy(buf, p, len);
    buf[len] = '\0';

    // "500Hz(-105dBm)" -> "500Hz": drop a trailing parenthesised note.
    char *paren = strrchr(buf, '(');
    if (paren && len > 0 && buf[len - 1] == ')') {
        *paren = 0;
        len = (size_t)(paren - buf);
        while (len > 0 && buf[len - 1] == ' ') {
            buf[--len] = 0;
        }
    }

    return buf;
}

// ELRS blanks option names it wants hidden (e.g. MAVLink switch modes); skip
// those when cycling, exactly like EdgeTX does.
static int select_step(const char *values, int cur, int dir, int count)
{
    if (!values || count <= 0) {
        return cur;
    }
    int idx = cur;
    for (int k = 0; k < count; k++) {
        idx = (idx + dir + count) % count;
        char opt[48];
        opt[0] = 0;
        select_option(values, idx, opt, sizeof(opt));
        if (opt[0]) {
            return idx;
        }
    }
    return cur;
}

static void param_value_text(const crsf_param_field_t *f, char *out, size_t n)
{
    const uint8_t type = field_type(f);
    switch (type) {
    case PARAM_FIELD_SELECT: {
        char opt[40];
        if (select_option(f->values, (int)f->value, opt, sizeof(opt))) {
            snprintf(out, n, "%s", opt);
        } else {
            snprintf(out, n, "%u", (unsigned)f->value);
        }
        break;
    }
    case PARAM_FIELD_FLOAT:
        snprintf(out, n, "%.*f", f->decimals, (double)f->float_value);
        break;
    case PARAM_FIELD_INT8:
        snprintf(out, n, "%d", (int)(int8_t)f->value);
        break;
    case PARAM_FIELD_UINT8:
        snprintf(out, n, "%u", (unsigned)(uint8_t)f->value);
        break;
    case PARAM_FIELD_INT16:
        snprintf(out, n, "%d", (int)(int16_t)f->value);
        break;
    case PARAM_FIELD_UINT16:
        snprintf(out, n, "%u", (unsigned)(uint16_t)f->value);
        break;
    case PARAM_FIELD_INT32:
        snprintf(out, n, "%ld", (long)(int32_t)f->value);
        break;
    case PARAM_FIELD_UINT32:
        snprintf(out, n, "%lu", (unsigned long)f->value);
        break;
    case PARAM_FIELD_COMMAND:
        snprintf(out, n, "RUN");
        break;
    case PARAM_FIELD_STRING:
        snprintf(out, n, "%s", f->string_value);
        break;
    case PARAM_FIELD_INFO:
        snprintf(out, n, "%s", f->info_value);
        break;
    default:
        snprintf(out, n, "?");
        break;
    }
}

// ---------------------------------------------------------------- primitives

static void draw_line(int x0, int y0, int x1, int y1, v2_color_t color)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int dy = y1 > y0 ? y1 - y0 : y0 - y1;
    const int sx = x0 < x1 ? 1 : -1;
    const int sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;

    while (1) {
        v2_display_pixel(x0, y0, color);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        const int e2 = err * 2;
        if (e2 > -dy) {
            err -= dy;
            x0 += sx;
        }
        if (e2 < dx) {
            err += dx;
            y0 += sy;
        }
    }
}

static void draw_circle(int cx, int cy, int r, v2_color_t color)
{
    int x = r;
    int y = 0;
    int err = 1 - r;
    while (x >= y) {
        v2_display_pixel(cx + x, cy + y, color);
        v2_display_pixel(cx + y, cy + x, color);
        v2_display_pixel(cx - y, cy + x, color);
        v2_display_pixel(cx - x, cy + y, color);
        v2_display_pixel(cx - x, cy - y, color);
        v2_display_pixel(cx - y, cy - x, color);
        v2_display_pixel(cx + y, cy - x, color);
        v2_display_pixel(cx + x, cy - y, color);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

static void dotted_hline(int x, int y, int w, int on, int off, v2_color_t color)
{
    for (int i = 0; i < w; i += on + off) {
        int len = w - i;
        if (len > on) {
            len = on;
        }
        v2_display_hline(x + i, y, len, color);
    }
}

static void dotted_vline(int x, int y, int h, int on, int off, v2_color_t color)
{
    for (int i = 0; i < h; i += on + off) {
        int len = h - i;
        if (len > on) {
            len = on;
        }
        v2_display_vline(x, y + i, len, color);
    }
}

static void seg_bar(int x, int y, int w, int h, int segs, int filled,
                    v2_color_t on, v2_color_t off)
{
    if (segs <= 0 || w <= 0) {
        return;
    }
    int step = w / segs;
    if (step < 3) {
        step = 3;
    }
    int segw = step - 2;
    if (segw < 1) {
        segw = 1;
    }
    for (int i = 0; i < segs; i++) {
        v2_display_fill(x + i * step, y, segw, h, i < filled ? on : off);
    }
}

static void tri_left(int x, int y, v2_color_t color)
{
    for (int i = 0; i < 8; i++) {
        v2_display_vline(x + i, y - i, 2 * i + 1, color);
    }
}

static void draw_corner_brackets(void)
{
    const int m = 8;
    const int arm = 12;
    v2_display_hline(m, m, arm, V2_G2);
    v2_display_vline(m, m, arm, V2_G2);
    v2_display_hline(LCD_H_RES - m - arm, m, arm, V2_G2);
    v2_display_vline(LCD_H_RES - m - 1, m, arm, V2_G2);
    v2_display_hline(m, LCD_V_RES - m - 1, arm, V2_G2);
    v2_display_vline(m, LCD_V_RES - m - arm, arm, V2_G2);
    v2_display_hline(LCD_H_RES - m - arm, LCD_V_RES - m - 1, arm, V2_G2);
    v2_display_vline(LCD_H_RES - m - 1, LCD_V_RES - m - arm, arm, V2_G2);
}

static void draw_noise(int x, int y, int w, int h)
{
    for (int yy = y; yy < y + h; yy += 3) {
        for (int xx = x; xx < x + w; xx += 3) {
            if (((xx * 7 + yy * 13) % 7) < 2) {
                v2_display_pixel(xx, yy, V2_G2);
            }
        }
    }
}

static void draw_topbar(const char *title, v2_color_t dot,
                        const char *right, v2_color_t right_color)
{
    v2_display_fill(5, 6, 7, 7, dot);
    v2_display_text(16, 2, title, 2, V2_WHITE);
    if (right && right[0]) {
        v2_display_text_right(236, 2, right, 2, right_color);
    }
    v2_display_hline(0, HDR_H - 1, LCD_H_RES, V2_G1);
}

static void draw_ant_icon(int x, int y)
{
    v2_display_fill(x, y + 1, 5, 5, V2_WHITE);
    v2_display_fill(x + 8, y + 1, 3, 2, V2_G2);
    v2_display_fill(x + 8, y + 5, 3, 2, V2_G2);
    v2_display_fill(x + 8, y + 9, 3, 2, V2_G2);
}

static void draw_value_right(int x_right, int y, const char *text, int min_x)
{
    int scale = 3;
    if (x_right - v2_display_text_width(text, scale) < min_x) {
        scale = 2;
    }
    if (x_right - v2_display_text_width(text, scale) < min_x) {
        scale = 1;
    }
    v2_display_text_right(x_right, y, text, scale, V2_WHITE);
}

/*
 * Perceived brightness, used only to pick a readable foreground for the ELRS
 * header. The theme's six slots do not include an "on panel" colour: the light
 * ELRS palette puts dark ink in `text` (for the page) and dark blue in `panel`
 * (for the header), so painting header text with `text` gives a 1.6:1 contrast
 * that is unreadable. Choosing between the two candidate foregrounds by
 * contrast works for both the classic dark palette and a light one.
 */
static int elrs_luma(v2_color_t c)
{
    const int r = (int)((c >> 11) & 0x1Fu) * 255 / 31;
    const int g = (int)((c >> 5) & 0x3Fu) * 255 / 63;
    const int b = (int)(c & 0x1Fu) * 255 / 31;
    return (r * 3 + g * 6 + b) / 10;
}

static v2_color_t elrs_on_panel(void)
{
    const v2_color_t p = v2_theme_color_panel();
    const v2_color_t a = v2_theme_color_text();
    const v2_color_t b = v2_theme_color_bg();
    int da = elrs_luma(a) - elrs_luma(p);
    int db = elrs_luma(b) - elrs_luma(p);
    if (da < 0) da = -da;
    if (db < 0) db = -db;
    return da >= db ? a : b;
}

/* Blend two RGB565 colours by weight/256 of `a`. Used for the selection band, so
 * it works as a light tint on a light page and a dark tint on a dark one. */
static v2_color_t elrs_blend(v2_color_t a, v2_color_t b, int weight)
{
    const unsigned w = (weight < 0) ? 0u : (weight > 256 ? 256u : (unsigned)weight);
    const unsigned ar = (a >> 11) & 0x1Fu, ag = (a >> 5) & 0x3Fu, ab = a & 0x1Fu;
    const unsigned br = (b >> 11) & 0x1Fu, bg = (b >> 5) & 0x3Fu, bb = b & 0x1Fu;
    const unsigned r = (ar * w + br * (256u - w)) >> 8;
    const unsigned g = (ag * w + bg * (256u - w)) >> 8;
    const unsigned bl = (ab * w + bb * (256u - w)) >> 8;
    return (v2_color_t)((r << 11) | (g << 5) | bl);
}

/*
 * 0..span triangle wave over `period` ms. Integer-only, so a device and the
 * simulator advance the ELRS ambient animations in exact agreement. This is the
 * shape behind every breathing tint and the gliding header highlight.
 */
static int elrs_tri(uint32_t now, uint32_t period, int span)
{
    if (period == 0) {
        return 0;
    }
    const uint32_t half = period / 2;
    if (half == 0) {
        return 0;
    }
    uint32_t ph = now % period;
    if (ph >= half) {
        ph = period - ph;
    }
    return (int)((ph * (uint32_t)span) / half);
}

static void draw_toast(void)
{
    if (s.toast[0] == '\0' || time_due(now_ms(), s.toast_until)) {
        return;
    }
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        /*
         * The ELRS layout owns the bottom of the screen with tiles or a hero
         * block, and the classic toast bar covered 15 of 26 tile rows and the
         * whole <PAGE> hint. A transient message takes over the header bar
         * instead, which nothing else depends on for that second. Text colour
         * is chosen for contrast against the panel: accent-on-panel is fine in
         * the classic palette but weak on the ELRS dark-blue header.
         */
        v2_display_fill(0, 0, LCD_H_RES, 19, V2_PANEL);
        v2_display_hline(0, 19, LCD_H_RES, V2_ORANGE);
        v2_display_text_center(6, s.toast, 1, elrs_on_panel());
        return;
    }
    v2_display_fill(0, LCD_V_RES - 18, LCD_H_RES, 18, V2_PANEL);
    v2_display_hline(0, LCD_V_RES - 18, LCD_H_RES, V2_ORANGE);
    v2_display_text_center(LCD_V_RES - 13, s.toast, 1, V2_ORANGE);
}

static void draw_graph(int x, int y, int w, int h, const uint8_t *hist,
                       int lo, int hi, bool zero_is_gap, v2_color_t color)
{
    if (s.hist_count < 2) {
        return;
    }
    const int n = s.hist_count;
    int prev_x = -1, prev_y = 0;
    for (int i = 0; i < n; i++) {
        const int v = hist_get(hist, i);
        const int px = x + (int)((long)i * (w - 1) / (n - 1));
        if (zero_is_gap && v == 0) {
            prev_x = -1;
            continue;
        }
        int py = y + (v - lo) * (h - 1) / (hi - lo);
        if (py < y) py = y;
        if (py >= y + h) py = y + h - 1;
        if (prev_x >= 0) {
            draw_line(prev_x, prev_y, px, py, color);
        }
        prev_x = px;
        prev_y = py;
    }
}

// ---------------------------------------------------------------- background

// Thin wrappers over the theme, kept so the call sites below and the failure
// latch they feed stay as they are. 0xFF still means "this scene has no
// background", 0 still means "no dim".
static uint8_t scene_bg_placeholder(const scene_t scene)
{
    return v2_theme_scene_bg((uint8_t)scene);
}

static uint8_t scene_dim_placeholder(const scene_t scene)
{
    return v2_theme_scene_dim((uint8_t)scene);
}

/*
 * Decode and paint the current frame of an animation entry into the shared
 * background buffer. The decode is skipped while the computed frame index is
 * still the one in the buffer, and a failed decode latches s_bg_bad so a
 * corrupt clip costs one attempt instead of one per redraw.
 *
 * key is the full unmasked scene_bg value, not the ordinal handed to
 * v2_assets_find(), so an image and an animation sharing an ordinal stay in
 * separate cache slots.
 */
static void paint_animation(const v2_asset_entry_t *e, uint8_t key)
{
    if (s_bg_indices == NULL) {
        s_bg_indices = heap_caps_malloc(LCD_H_RES * LCD_V_RES,
                                        MALLOC_CAP_8BIT);
        if (s_bg_indices == NULL) {
            return;
        }
        s_bg_entry = -1;
        s_bg_frame = -1;
    }

    const uint16_t frame =
        v2_anim_frame_for(e->fps_x10, now_ms() - s_bg_t0, e->frame_count);

    if (s_bg_entry != (int16_t)key || s_bg_frame != (int32_t)frame) {
        if (!v2_anim_decode(e, frame, s_bg_indices, LCD_H_RES * LCD_V_RES)) {
            s_bg_entry = -1;
            s_bg_frame = -1;
            s_bg_bad = (int16_t)key;
            return;
        }
        s_bg_entry = (int16_t)key;
        s_bg_frame = (int32_t)frame;
    }

    const uint16_t *palette = v2_image_palette(e);
    if (palette == NULL) {
        s_bg_entry = -1;
        s_bg_frame = -1;
        s_bg_bad = (int16_t)key;
        return;
    }

    v2_image_blit_dim(s_bg_indices, e->width, e->height, palette, 0, 0,
                      scene_dim_placeholder(s.scene));
    s_bg_active = true;
    s_bg_animating = true;
}

/*
 * Paint the scene backdrop before the page draws its own content. The decoded
 * frame lives on the heap: a 32.4 KB array in .bss overflows dram0_0_seg by
 * about 4.5 KB, while the runtime heap has ~100 KB from _heap_start. Lazy
 * allocation means a device with no background mapped never pays for it. A
 * missing or undecodable image leaves s_bg_active false so the page clears
 * itself as before; a failed entry is latched in s_bg_bad, so a corrupt asset
 * costs one decode attempt rather than one per frame.
 *
 * The theme's scene_bg value picks the namespace: 0xFF is no background,
 * 0x00..0x7F names the Nth static image and 0x80 | n names the Nth animation.
 * The two lookups are mutually exclusive and the cache key is the full
 * unmasked value, so an image and an animation with the same ordinal never
 * collide in s_bg_entry or in the s_bg_bad latch.
 *
 * An animation reuses that one buffer and that one latch, so a device never
 * holds two decoded frames. No timer is added: the frame index is a pure
 * function of the clock the redraw already reads.
 */
static void paint_background(void)
{
    v2_display_clear(V2_BG);
    s_bg_active = false;
    s_bg_animating = false;

    // A new scene restarts its clip at frame 0. s.scene is assigned from many
    // call sites (scene_slide, go_home, the monitor pager, the menu handlers),
    // so the change is caught here instead of at each of them.
    if (s_bg_scene != (int16_t)s.scene) {
        s_bg_scene = (int16_t)s.scene;
        s_bg_t0 = now_ms();
    }

    const uint8_t value = scene_bg_placeholder(s.scene);
    if (value == 0xFF || !v2_assets_ready()) {
        return;
    }

    if (s_bg_bad == (int16_t)value) {
        return;                 // already known bad; don't retry every frame
    }
    if (s_bg_entry != (int16_t)value) {
        s_bg_bad = -1;          // new value: allow a fresh attempt
    }

    // Animation namespace: 0x80 | ordinal. A value that names an animation
    // never falls back to an image - the two ordinals mean different assets.
    if ((value & 0x80u) != 0u) {
        const v2_asset_entry_t *anim =
            v2_assets_find(V2_ASSET_ANIM, (uint16_t)(value & 0x7Fu));
        if (anim != NULL && v2_anim_usable(anim)) {
            paint_animation(anim, value);
        }
        return;
    }

    // Image namespace: 0x00 .. 0x7F.
    const v2_asset_entry_t *e = v2_assets_find(V2_ASSET_IMAGE, value);
    if (e == NULL) {
        return;
    }

    if (s_bg_indices == NULL) {
        s_bg_indices = heap_caps_malloc(LCD_H_RES * LCD_V_RES,
                                        MALLOC_CAP_8BIT);
        if (s_bg_indices == NULL) {
            return;
        }
        s_bg_entry = -1;
    }

    if (s_bg_entry != (int16_t)value) {
        if (!v2_image_decode(e, s_bg_indices, LCD_H_RES * LCD_V_RES)) {
            s_bg_entry = -1;
            s_bg_bad = (int16_t)value;
            return;
        }
        s_bg_entry = (int16_t)value;
    }

    const uint16_t *palette = v2_image_palette(e);
    if (palette == NULL) {
        s_bg_entry = -1;
        s_bg_bad = (int16_t)value;
        return;
    }

    v2_image_blit_dim(s_bg_indices, e->width, e->height, palette, 0, 0,
                      scene_dim_placeholder(s.scene));
    s_bg_active = true;
}

// Page draw functions clear the framebuffer unless the background already did.
static void clear_page(void)
{
    if (!s_bg_active) {
        v2_display_clear(V2_BG);
    }
}

// ---------------------------------------------------------------- scenes

static void draw_dash(void)
{
    clear_page();
    const bool fresh = link_fresh();
    const bool have_module = s.status.connected || fresh;
    crsf_param_field_t f;

    char temp[16] = "";
    if (param_get(s.id_temp, &f)) {
        char t[12];
        param_value_text(&f, t, sizeof(t));
        snprintf(temp, sizeof(temp), "%sC", t);
    }
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        elrs_header(fresh ? "Link" : (have_module ? "Link" : "Acquiring"),
                    temp, fresh);
    } else {
        draw_topbar(fresh ? "LINK" : (have_module ? "LINK" : "ACQUIRING"),
                    fresh ? V2_WHITE : V2_ORANGE, temp, V2_G3);
    }

    // Left: LQ block.
    dotted_vline(112, 22, 84, 2, 4, V2_G1);
    v2_display_text(6, 22, "LQ", 2, V2_G3);
    const int lq = fresh ? s.link.uplink_lq : 0;
    if (fresh) {
        char num[8];
        snprintf(num, sizeof(num), "%d", lq);
        v2_display_text(2, 38, num, 6, V2_WHITE);
    } else {
        v2_display_text(2, 38, "---", 6, V2_G1);
        v2_display_fill(28, 52, 22, 5, V2_G2);
        v2_display_fill(58, 52, 22, 5, V2_G2);
    }
    seg_bar(4, 84, 104, 4, 16, fresh ? lq * 16 / 100 : 0, V2_WHITE, V2_G1);
    if (!fresh) {
        v2_display_fill(4 + 3 * 6, 84, 4, 4, V2_ORANGE);
    }

    char rssi[16];
    if (fresh) {
        snprintf(rssi, sizeof(rssi), "-%udBm", (unsigned)s.link.uplink_rssi1);
    } else {
        snprintf(rssi, sizeof(rssi), "NO SIGNAL");
    }
    v2_display_text(4, 92, rssi, 2, V2_G3);

    // Right: rate / power / telem.
    char rate[24] = "--";
    char power[24] = "--";
    char tlm[24] = "--";
    if (param_get(s.id_rate, &f)) {
        param_value_text(&f, rate, sizeof(rate));
    } else if (fresh) {
        snprintf(rate, sizeof(rate), "%s", rf_mode_name(s.link.rf_mode));
    }
    if (param_get(s.id_power, &f)) {
        param_value_text(&f, power, sizeof(power));
    } else if (fresh) {
        snprintf(power, sizeof(power), "%s", power_name(s.link.tx_power));
    }
    if (param_get(s.id_tlm, &f)) {
        param_value_text(&f, tlm, sizeof(tlm));
    }

    v2_display_text(118, 25, "RATE", 2, V2_G3);
    draw_value_right(234, 20, rate, 170);
    dotted_hline(118, 46, 118, 2, 4, V2_G1);

    v2_display_text(118, 51, "PWR", 2, V2_G3);
    int pwr_min_x = 158;
    if (param_get(s.id_dynamic, &f)) {
        char dyn[12];
        param_value_text(&f, dyn, sizeof(dyn));
        if (strcmp(dyn, "0") != 0 && strcasecmp(dyn, "OFF") != 0) {
            v2_display_text(118 + 3 * 12 + 4, 51, "DYN", 1, V2_ORANGE);
            pwr_min_x = 178;
        }
    }
    draw_value_right(234, 48, power, pwr_min_x);
    dotted_hline(118, 72, 118, 2, 4, V2_G1);

    v2_display_text(118, 77, "TLM", 2, V2_G3);
    draw_value_right(234, 74, tlm, 158);

    // Bottom: RSSI history strip.
    v2_display_hline(0, 110, LCD_H_RES, V2_G1);
    if (fresh && s.hist_count > 1) {
        draw_graph(4, 112, 226, 20, s.hist_r1, 20, 120, true, V2_WHITE);
        v2_display_fill(232, 118, 4, 4, V2_ORANGE);
    } else {
        draw_noise(2, 112, 236, 20);
        v2_display_text_center(114, "NO SIGNAL", 2, V2_G3);
    }
}

static void draw_link_column(int x0, int x1, const char *label, bool fresh,
                             int lq, const char *rssi, int snr)
{
    v2_display_text(x0, 22, label, 2, V2_G3);

    char num[8];
    snprintf(num, sizeof(num), "%d", lq);
    v2_display_text(x0, 38, num, 5, fresh ? V2_WHITE : V2_G2);
    v2_display_text(x0 + 3 * 30 + 2, 60, "LQ", 1, V2_G3);

    seg_bar(x0, 76, x1 - x0, 4, 20, fresh ? lq * 20 / 100 : 0, V2_WHITE, V2_G1);

    v2_display_text(x0, 84, "RSSI", 2, V2_G3);
    v2_display_text_right(x1, 84, fresh ? rssi : "--", 2, V2_WHITE);

    char sn[8];
    snprintf(sn, sizeof(sn), "%d", snr);
    v2_display_text(x0, 102, "SNR", 2, V2_G3);
    v2_display_text_right(x1, 102, fresh ? sn : "--", 2, V2_WHITE);
}

static void draw_link(void)
{
    clear_page();
    const bool fresh = link_fresh();

    char ant[12] = "";
    if (fresh) {
        snprintf(ant, sizeof(ant), "ANT %u", (unsigned)s.link.active_antenna + 1);
    }
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        elrs_header("Link", ant, fresh);
    } else {
        v2_display_fill(5, 6, 7, 7, fresh ? V2_RED : V2_ORANGE);
        v2_display_text(16, 2, "LINK", 2, V2_WHITE);
        if (fresh) {
            v2_display_text_right(220, 2, ant, 2, V2_RED);
            draw_ant_icon(224, 5);
        }
        v2_display_hline(0, HDR_H - 1, LCD_H_RES, V2_G1);
    }

    dotted_vline(120, 22, 108, 2, 4, V2_G1);

    char rssi_up[16] = "--";
    char rssi_dn[16] = "--";
    if (fresh) {
        snprintf(rssi_up, sizeof(rssi_up), "-%u/-%u",
                 (unsigned)s.link.uplink_rssi1, (unsigned)s.link.uplink_rssi2);
        snprintf(rssi_dn, sizeof(rssi_dn), "-%u", (unsigned)s.link.downlink_rssi);
    }
    draw_link_column(4, 114, "UPLINK", fresh, fresh ? s.link.uplink_lq : 0,
                     rssi_up, s.link.uplink_snr);
    draw_link_column(126, 236, "DOWNLINK", fresh, fresh ? s.link.downlink_lq : 0,
                     rssi_dn, s.link.downlink_snr);
}

static void draw_scope(void)
{
    clear_page();
    const bool fresh = link_fresh();

    char v2s[10] = "", v1s[10] = "";
    if (fresh) {
        snprintf(v2s, sizeof(v2s), "-%u", (unsigned)s.link.uplink_rssi2);
        snprintf(v1s, sizeof(v1s), "-%u", (unsigned)s.link.uplink_rssi1);
    }
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        elrs_header("RSSI Scope", fresh ? v2s : "", fresh);
    } else {
        v2_display_fill(5, 6, 7, 7, fresh ? V2_RED : V2_ORANGE);
        v2_display_text(16, 2, "RSSI SCOPE", 2, V2_WHITE);
        if (fresh) {
            v2_display_text_right(236, 2, v2s, 2, V2_WHITE);
            v2_display_text_right(236 - v2_display_text_width(v2s, 2) - 14, 2,
                                  v1s, 2, V2_RED);
        }
        v2_display_hline(0, HDR_H - 1, LCD_H_RES, V2_G1);
    }

    for (int x = 10; x < 236; x += 38) {
        dotted_vline(x, 26, 100, 1, 3, V2_G1);
    }
    for (int y = 30; y <= 126; y += 24) {
        dotted_hline(10, y, 224, 1, 3, V2_G1);
    }
    v2_display_text(12, 28, "-60", 1, V2_G3);
    v2_display_text(12, 116, "-100", 1, V2_G3);

    draw_graph(12, 30, 218, 94, s.hist_r1, 20, 120, true, V2_WHITE);
    draw_graph(12, 30, 218, 94, s.hist_r2, 20, 120, true, V2_RED);
}

static void draw_hops(void)
{
    clear_page();
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        elrs_header("Hops", "", true);
    } else {
        v2_display_fill(5, 6, 7, 7, V2_RED);
        v2_display_text(16, 2, "HOPS", 2, V2_WHITE);
        draw_ant_icon(224, 5);
        v2_display_hline(0, HDR_H - 1, LCD_H_RES, V2_G1);
    }

    // Inactive RC channels over the recent samples (stand-in for weak hops,
    // which the module does not expose over CRSF).
    int weak = 0;
    for (int r = 0; r < 16; r++) {
        int mn = 255, mx = 0;
        for (int c = 0; c < 8; c++) {
            const int col = (s.wf_head + 60 - 1 - c) % 60;
            const int v = s.wf[r][col];
            if (v < mn) mn = v;
            if (v > mx) mx = v;
        }
        if (mx - mn < 4) {
            weak++;
        }
    }

    // Left: telemetry success.
    v2_display_text(4, 22, "TLM OK", 1, V2_G3);
    char tlm[8];
    snprintf(tlm, sizeof(tlm), "%u", (unsigned)(link_fresh() ? s.link.downlink_lq : 0));
    v2_display_text(4, 32, tlm, 5, link_fresh() ? V2_WHITE : V2_G2);
    v2_display_text(4, 70, "%", 1, V2_G3);

    // Right: channel summary.
    v2_display_text_right(236, 18, "CHANNELS", 1, V2_G3);
    v2_display_text_right(236, 26, s.mon.channels_valid ? "16" : "--", 4, V2_WHITE);
    v2_display_text_right(236, 94, "WEAK", 1, V2_G3);
    char weak_s[8];
    snprintf(weak_s, sizeof(weak_s), "%d", weak);
    v2_display_text_right(236, 102, weak_s, 4, V2_RED);

    // Polar plot from the RC channel values.
    const int cx = 112;
    const int cy = 82;
    draw_circle(cx, cy, 18, V2_G1);
    draw_circle(cx, cy, 30, V2_G1);
    draw_circle(cx, cy, 42, V2_G1);

    static const int8_t cs[16] = {127, 117, 90, 49, 0, -49, -90, -117,
                                  -127, -117, -90, -49, 0, 49, 90, 117};
    static const int8_t sn[16] = {0, 49, 90, 117, 127, 117, 90, 49,
                                  0, -49, -90, -117, -127, -117, -90, -49};
    if (s.mon.channels_valid) {
        for (int i = 0; i < 16; i++) {
            int v = s.mon.channels[i];
            if (v < 172) v = 172;
            if (v > 1811) v = 1811;
            int d = v - 992;
            if (d < 0) d = -d;
            const int len = 12 + d * 36 / 819;
            draw_line(cx, cy, cx + (len * cs[i]) / 127, cy + (len * sn[i]) / 127,
                      V2_WHITE);
        }
    }

    draw_circle(cx, cy, 10, V2_G3);
    v2_display_fill(cx - 2, cy - 2, 4, 4, V2_G3);
}

// ---------------------------------------------------------------- device page

static int16_t find_param_by_name(const char *needle)
{
    const uint8_t count = crsf_params_get_count(MODULE_ID);
    for (uint8_t id = 1; id <= count && id < CRSF_PARAM_MAX; id++) {
        crsf_param_field_t f;
        if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
            continue;
        }
        if (name_contains(f.name, needle)) {
            return (int16_t)id;
        }
    }
    return -1;
}

static int16_t find_select_by_name(const char *needle)
{
    const uint8_t count = crsf_params_get_count(MODULE_ID);
    for (uint8_t id = 1; id <= count && id < CRSF_PARAM_MAX; id++) {
        crsf_param_field_t f;
        if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
            continue;
        }
        if (field_type(&f) != PARAM_FIELD_SELECT) {
            continue;
        }
        if (name_contains(f.name, needle)) {
            return (int16_t)id;
        }
    }
    return -1;
}

// Same search restricted to one CRSF field type: "Backpack" is both a folder
// and a select, "Channel" is the VTX channel but "HT Start Channel" is not.
static int16_t find_param_by_name_type(const char *needle, uint8_t type)
{
    const uint8_t count = crsf_params_get_count(MODULE_ID);
    for (uint8_t id = 1; id <= count && id < CRSF_PARAM_MAX; id++) {
        crsf_param_field_t f;
        if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
            continue;
        }
        // the module hides rows that do not apply (e.g. DVR rows while the
        // backpack is switched off)
        if (f.hidden || field_type(&f) != type) {
            continue;
        }
        if (name_contains(f.name, needle)) {
            return (int16_t)id;
        }
    }
    return -1;
}

static bool name_equals_ci(const char *name, const char *needle)
{
    while (*name && *needle) {
        const char a = (char)toupper((unsigned char)*name);
        const char b = (char)toupper((unsigned char)*needle);
        if (a != b) {
            return false;
        }
        name++;
        needle++;
    }
    return *name == '\0' && *needle == '\0';
}

static int16_t find_param_by_name_type_exact(const char *needle, uint8_t type)
{
    const uint8_t count = crsf_params_get_count(MODULE_ID);
    for (uint8_t id = 1; id <= count && id < CRSF_PARAM_MAX; id++) {
        crsf_param_field_t f;
        if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
            continue;
        }
        if (f.hidden || field_type(&f) != type) {
            continue;
        }
        if (name_equals_ci(f.name, needle)) {
            return (int16_t)id;
        }
    }
    return -1;
}

static void refresh_rf_info(void)
{
    const bool module_ok = s.status.connected;
    s.rf_ant = 0;
    strcpy(s.rf_band, module_ok ? "--" : "---");
    if (!module_ok) {
        return;
    }

#if V2_RF_BAND_OVERRIDE
    static const char *bands[] = {"", "2.4G", "915M", "868M", "D.B."};
    if (V2_RF_BAND_OVERRIDE >= 1 && V2_RF_BAND_OVERRIDE <= 4) {
        strcpy(s.rf_band, bands[V2_RF_BAND_OVERRIDE]);
    }
#else
    if (crsf_params_is_loaded(MODULE_ID)) {
        crsf_param_field_t f;
        const int16_t bid = find_param_by_name("RF BAND");
        if (bid >= 0) {
            // LR1121 modules expose both bands: physical capability is dual band
            strcpy(s.rf_band, "D.B.");
        } else {
            const int16_t rid = find_param_by_name("PACKET RATE");
            bool is_24g = false;
            if (rid >= 0 && crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)rid, &f)) {
                is_24g = name_contains(f.values, "F1000") ||
                         name_contains(f.values, "500Hz") ||
                         name_contains(f.values, "D500") ||
                         name_contains(f.values, "333");
            }
            if (is_24g) {
                strcpy(s.rf_band, "2.4G");
            } else if (name_contains(s.status.device_name, "868")) {
                strcpy(s.rf_band, "868M");
            } else {
                strcpy(s.rf_band, "915M");
            }
        }
    }
#endif

#if V2_ANT_MODE_OVERRIDE
    if (V2_ANT_MODE_OVERRIDE >= 1 && V2_ANT_MODE_OVERRIDE <= 5) {
        s.rf_ant = (uint8_t)(V2_ANT_MODE_OVERRIDE - 1);
    }
#else
    if (crsf_params_is_loaded(MODULE_ID)) {
        const int16_t aid = find_param_by_name("ANTENNA MODE");
        if (aid >= 0) {
            crsf_param_field_t f;
            if (crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)aid, &f) &&
                name_contains(f.values, "GEMINI")) {
                s.rf_ant = name_contains(s.status.device_name, "GEMX") ? 4 : 3;
            } else {
                s.rf_ant = 1;
            }
        }
    }
#endif
}

// ---- antenna icons (pixel art, all strokes >= 2 px) ----
#define ICON_W 32
#define ICON_H 32
#define ANT_ICON_X 100
#define ANT_ICON_Y 72

static void icon_set(uint8_t g[ICON_H][ICON_W], int x, int y, uint8_t v)
{
    if (x < 0 || y < 0 || x >= ICON_W || y >= ICON_H) {
        return;
    }
    g[y][x] = v;
}

static void icon_block(uint8_t g[ICON_H][ICON_W], int x, int y, uint8_t v)
{
    icon_set(g, x, y, v);
    icon_set(g, x + 1, y, v);
    icon_set(g, x, y + 1, v);
    icon_set(g, x + 1, y + 1, v);
}

static void icon_ball(uint8_t g[ICON_H][ICON_W], int cx, int cy, uint8_t v)
{
    for (int y = cy - 3; y <= cy + 3; y++) {
        for (int x = cx - 3; x <= cx + 3; x++) {
            if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 4) {
                icon_set(g, x, y, v);
            }
        }
    }
}

static void icon_arcs(uint8_t g[ICON_H][ICON_W], int cx, int cy, int a0, int a1,
                      uint8_t v, int hi)
{
    static const int radii[3] = {5, 9, 13};
    for (int i = 0; i < 3; i++) {
        const uint8_t c = (i == hi) ? 2 : v;
        for (int a = a0; a <= a1; a += 5) {
            const float rad = (float)a * 3.14159265f / 180.0f;
            const int x = (int)roundf((float)cx + (float)radii[i] * cosf(rad));
            const int y = (int)roundf((float)cy - (float)radii[i] * sinf(rad));
            icon_block(g, x, y, c);
        }
    }
}

static void icon_single(uint8_t g[ICON_H][ICON_W], int hi)
{
    memset(g, 0, ICON_H * ICON_W);
    for (int x = 4; x < 12; x++) {
        icon_set(g, x, 28, 1);
        icon_set(g, x, 29, 1);
    }
    for (int y = 16; y < 29; y++) {
        icon_set(g, 7, y, 1);
        icon_set(g, 8, y, 1);
    }
    icon_ball(g, 8, 14, 1);
    icon_arcs(g, 8, 14, 20, 80, 1, hi);
}

static void icon_build(uint8_t g[ICON_H][ICON_W], uint8_t mode, int hi)
{
    icon_single(g, hi);
    if (mode == 0) {
        return;
    }

    if (mode == 1) {
        // antenna diversity: mirrored ball + left-hand signal
        icon_ball(g, 7, 14, 1);
        icon_arcs(g, 6, 14, 100, 160, 1, hi);
        return;
    }

    // true diversity: pixel mirror about x = 5.5, minus the two bridge pixels
    uint8_t m[ICON_H][ICON_W];
    memcpy(m, g, sizeof(m));
    for (int y = 0; y < ICON_H; y++) {
        for (int x = 0; x < ICON_W; x++) {
            if (m[y][x]) {
                icon_set(g, 11 - x, y, m[y][x]);
            }
        }
    }
    icon_set(g, 5, 14, 0);
    icon_set(g, 6, 14, 0);

    if (mode == 2) {
        return;
    }

    // Gemini: right antenna rod + ball in orange
    for (int y = 16; y <= 27; y++) {
        icon_set(g, 7, y, 2);
        icon_set(g, 8, y, 2);
    }
    for (int y = 11; y <= 17; y++) {
        for (int x = 5; x <= 11; x++) {
            if ((x - 8) * (x - 8) + (y - 14) * (y - 14) <= 4 && g[y][x] != 0) {
                g[y][x] = 2;
            }
        }
    }

    if (mode == 4) {
        // GemX: X over the rods, left half orange, right half white
        for (int y = 14; y <= 24; y++) {
            const int t = y - 14;
            const int xs[2] = {t, 10 - t};
            for (int k = 0; k < 2; k++) {
                for (int dy = 0; dy <= 1; dy++) {
                    for (int dx = 0; dx <= 1; dx++) {
                        const int px = xs[k] + dx;
                        icon_set(g, px, y + dy, (px <= 5) ? 2 : 1);
                    }
                }
            }
        }
    }
}

static void draw_antenna_icon(int ox, int oy, uint8_t mode, int hi)
{
    static uint8_t g[ICON_H][ICON_W];
    icon_build(g, mode, hi);
    // the icon is redrawn on its own while it animates, so clear the rect
    v2_display_fill(ox, oy, ICON_W, ICON_H, V2_BG);
    for (int y = 0; y < ICON_H; y++) {
        for (int x = 0; x < ICON_W; x++) {
            if (g[y][x]) {
                v2_display_pixel(ox + x, oy + y, g[y][x] == 2 ? V2_ORANGE : V2_WHITE);
            }
        }
    }
}

static void box_text(int x0, int w, int y, const char *text, int scale, v2_color_t color)
{
    v2_display_text(x0 + (w - v2_display_text_width(text, scale)) / 2, y, text, scale, color);
}

static void format_baud(char *buf, size_t len, uint32_t baud)
{
    if (baud >= 1000000UL) {
        const uint32_t whole = baud / 1000000UL;
        const uint32_t frac = (baud % 1000000UL) / 10000UL;   // hundredths
        if (frac == 0) {
            snprintf(buf, len, "%luM", (unsigned long)whole);
        } else if (frac % 10 == 0) {
            snprintf(buf, len, "%lu.%luM", (unsigned long)whole, (unsigned long)(frac / 10));
        } else {
            snprintf(buf, len, "%lu.%02luM", (unsigned long)whole, (unsigned long)frac);
        }
    } else if (baud >= 1000UL) {
        const uint32_t whole = baud / 1000UL;
        const uint32_t frac = (baud % 1000UL) / 10UL;         // tenths/hundredths
        if (frac == 0) {
            snprintf(buf, len, "%luK", (unsigned long)whole);
        } else if (frac % 10 == 0) {
            snprintf(buf, len, "%lu.%luK", (unsigned long)whole, (unsigned long)(frac / 10));
        } else {
            snprintf(buf, len, "%lu.%02luK", (unsigned long)whole, (unsigned long)frac);
        }
    } else {
        snprintf(buf, len, "%lu", (unsigned long)baud);
    }
}

/*
 * ============================ ELRS style =================================
 *
 * An optional look modelled on the official ExpressLRS radio tool: a header
 * bar, a light page, dark labels on the left and values in accent-coloured
 * chips on the right, with warnings in the alert colour.
 *
 * It is a separate draw path, not a variant of the classic one: the layout
 * differs enough that sharing primitives would make both harder to read. Every
 * reachable scene has an ELRS form: device, quick and model were the first
 * three, the submenus (bind, keypad, profiles, WiFi, BLE, OTA, menu, value
 * editor, string editor) follow the same header/row/hint idiom, and the
 * diagnostic pages keep their bodies but take the ELRS header bar.
 * v2_theme_ui_style() selects between the layouts.
 *
 * Measured constraint that shapes every constant here: the built-in font
 * advances 12 px per character at scale 1 (builtin_advance returns 2 * 6), so a
 * 240 px row holds ~19 characters. The official layout is 480 px wide with a
 * proportional font and does not fit; labels are kept short and the value
 * column is capped.
 */
#define ELRS_HDR_H 19
#define ELRS_ROW_H 15
#define ELRS_ROW_TOP 22
#define ELRS_LABEL_X 6
#define ELRS_VALUE_RIGHT 232

/* A hairline separator, dim enough to read as a rule rather than a border. */
static void elrs_rule(int y)
{
    v2_display_hline(6, y, LCD_H_RES - 12, V2_G1);
}

#define ELRS_SWEEP_W 40
#define ELRS_SWEEP_MS 2400

/*
 * The header's activity highlight: a short bar that glides left to right and
 * back along the bottom edge of the header. It runs on every ELRS page whether
 * or not a module is linked, so the screen never looks frozen. The title sits
 * in rows 3..16 and the right label in 7..13, leaving rows 17..18 free.
 */
static void elrs_header_sweep(uint32_t now)
{
    const int travel = LCD_H_RES - ELRS_SWEEP_W;
    const int x = elrs_tri(now, ELRS_SWEEP_MS, travel);
    const v2_color_t core = elrs_blend(elrs_on_panel(), V2_ORANGE, 110);
    const v2_color_t tail = elrs_blend(V2_ORANGE, V2_PANEL, 140);
    v2_display_fill(x, ELRS_HDR_H - 2, 10, 2, tail);
    v2_display_fill(x + 10, ELRS_HDR_H - 2, ELRS_SWEEP_W - 20, 2, core);
    v2_display_fill(x + ELRS_SWEEP_W - 10, ELRS_HDR_H - 2, 10, 2, tail);
}

static void elrs_header(const char *title, const char *right, bool live)
{
    const uint32_t now = now_ms();
    v2_display_fill(0, 0, LCD_H_RES, ELRS_HDR_H, V2_PANEL);
    const v2_color_t ink = elrs_on_panel();
    int x = ELRS_LABEL_X;
    if (live) {
        /* a small "connected" pip, as the tool shows next to the device name;
         * it breathes between dim and full green so a live link looks alive */
        const int breath = elrs_tri(now, 1200, 256);
        v2_display_fill(x, 6, 7, 7,
                        elrs_blend(V2_GREEN, V2_PANEL, 120 + (breath * 136) / 256));
        x += 11;
    }
    v2_display_text(x, 3, title, 2, ink);
    if (right && right[0]) {
        v2_display_text_right(234, 7, right, 1, ink);
    }
    elrs_header_sweep(now);
}

/*
 * Four ascending signal bars with a brightness crest that climbs through them:
 * each bar brightens and fades in turn, so the wave reads as live traffic
 * rather than a blinking dot. The classic page has the antenna arc sweep, which
 * the ELRS layout has no room for.
 */
static void elrs_signal_bars(int x, int y_base, uint32_t now)
{
    const v2_color_t lit = elrs_on_panel();
    const v2_color_t panel = v2_theme_color_panel();
    for (int i = 0; i < 4; i++) {
        const int h = 4 + i * 3;
        int ph = (int)((now / 80u + (uint32_t)i * 3u) % 24u);
        if (ph > 12) {
            ph = 24 - ph;
        }
        /* dim enough to read as "unlit" at 0, full ink at the crest */
        const int w = 88 + (ph * 168) / 12;
        v2_display_fill(x + i * 6, y_base - h, 4, h, elrs_blend(lit, panel, w));
    }
}

/*
 * One list row. The selected row gets the tool's treatment: a tinted band and
 * an outlined chip around the value. While a value is being edited the chip is
 * filled instead of outlined, so the screen says "you are editing" (the classic
 * page uses an inverted chip plus a flowing hatch for the same thing).
 *
 * A value wider than the column is cut with a trailing ".." rather than
 * silently, because a value that ends in "N" and one cut from "NORMAL" look
 * alike otherwise.
 */
static void elrs_row(int y, const char *label, const char *value, bool selected,
                     bool editing, int vdx)
{
    if (selected) {
        /* Band starts at y, not y-1: y-1 is the separator rule of the row above,
         * and painting over it made selected rows lose their top divider. The
         * tint breathes slowly; the chip outline stays solid so the selection
         * never becomes ambiguous. */
        const int breath = elrs_tri(now_ms(), 2800, 28);
        v2_display_fill(2, y, LCD_H_RES - 4, ELRS_ROW_H - 1,
                        elrs_blend(V2_ORANGE, V2_BG, 28 + breath));
    }
    /*
     * Label ink is the theme text colour for both selected and unselected rows.
     * The dim colour reads at only ~3.3:1 on the light ELRS page, and the
     * official tool uses full-contrast labels anyway.
     */
    v2_display_text(ELRS_LABEL_X, y + 2, label, 1, V2_WHITE);

    /*
     * The value column starts where the label ends, so a long label cannot be
     * overlapped by its value. 6 px of gap keeps them visually separate.
     */
    const int label_w = v2_display_text_width(label, 1);
    const int min_x = ELRS_LABEL_X + label_w + 6;

    char text[24];
    snprintf(text, sizeof(text), "%s", value);
    const int room = ELRS_VALUE_RIGHT - min_x;
    int max_chars = room / 12;
    if (max_chars < 1) {
        max_chars = 1;
    }
    if ((int)strlen(text) > max_chars) {
        text[max_chars] = '\0';
        if (max_chars >= 3) {
            text[max_chars - 1] = '.';
            text[max_chars - 2] = '.';
        }
    }

    const int vw = v2_display_text_width(text, 1);
    int vx = ELRS_VALUE_RIGHT - vw + vdx;
    if (vx < min_x) vx = min_x;
    if (vx + vw > 236) vx = 236 - vw;
    if (selected) {
        int rx = vx - 4;
        int rw = vw + 8;
        if (rx < 2) {
            rw += rx - 2;
            rx = 2;
        }
        if (rx + rw > 236) {
            rw = 236 - rx;
        }
        v2_display_fill(rx, y, rw, ELRS_ROW_H - 3,
                        editing ? elrs_blend(V2_ORANGE, V2_BG,
                                             148 + elrs_tri(now_ms(), 900, 108))
                                : V2_ORANGE);
        if (editing) {
            /* inverted chip that breathes: the ELRS counterpart of the classic
             * page's flowing hatch stripes */
            v2_display_text(vx, y + 2, text, 1, V2_BG);
        } else {
            v2_display_fill(rx + 2, y + 2, rw - 4, ELRS_ROW_H - 7, V2_BG);
            v2_display_text(vx, y + 2, text, 1, V2_ORANGE);
        }
    } else {
        v2_display_text(vx, y + 2, text, 1, V2_ORANGE);
    }
}

/* Three outlined tiles along the bottom, captions centred by measurement. */
static void elrs_tiles(const char *a, const char *b, const char *c)
{
    const int y = 106;
    const int h = 26;
    const int w = 74;
    static const int xs[3] = { 4, 83, 162 };
    const char *labels[3] = { a, b, c };
    for (int i = 0; i < 3; i++) {
        v2_display_fill(xs[i], y, w, h, V2_BG);
        v2_display_rect(xs[i], y, w, h, V2_ORANGE);
        /*
         * Measure, then centre, and shrink to scale 1 only if it fits. A tile is
         * 74 px and a character is 12 px, so 6 characters (70 px) is the limit;
         * text_clip would silently truncate to "TX..." instead.
         */
        int tw = v2_display_text_width(labels[i], 1);
        if (tw > w - 4) {
            /* Too wide for this tile: shorten rather than overflow the border. */
            char buf[16];
            snprintf(buf, sizeof(buf), "%.6s", labels[i]);
            tw = v2_display_text_width(buf, 1);
            int tx = xs[i] + (w - tw) / 2;
            if (tx < xs[i] + 2) tx = xs[i] + 2;
            v2_display_text(tx, y + 9, buf, 1, V2_ORANGE);
        } else {
            int tx = xs[i] + (w - tw) / 2;
            v2_display_text(tx, y + 9, labels[i], 1, V2_ORANGE);
        }
    }
}

/* Bottom hint line on the ELRS pages: dim captions flush left and right, on the
 * row the quick page already uses for <PAGE>. Submenu pages name the real keys
 * here (OK RUN / < BACK), so the action on screen matches what the stick does. */
static void elrs_hint(const char *left, const char *right)
{
    if (left && left[0]) {
        v2_display_text(6, 124, left, 1, V2_G4);
    }
    if (right && right[0]) {
        v2_display_text_right(234, 124, right, 1, V2_G4);
    }
}

#define ELRS_ROW_Y(n) (ELRS_ROW_TOP + (n) * ELRS_ROW_H)

/*
 * An ELRS action tile: the treatment a selected row's value chip gets (accent
 * outline over a breathing band, accent text), a plain hairline box when not
 * selected, and a pulsing accent fill while `active` (the action is running:
 * binding, applying). Used on the few pages whose choices are buttons rather
 * than list rows.
 */
static void elrs_button(int x, int y, int w, int h, const char *label, int scale,
                        bool selected, bool active)
{
    const uint32_t now = now_ms();
    const int tw = v2_display_text_width(label, scale);
    const int tx = x + (w - tw) / 2;
    const int ty = y + (h - 7 * scale) / 2;
    if (active) {
        v2_display_fill(x, y, w, h,
                        elrs_blend(V2_ORANGE, V2_BG,
                                   148 + elrs_tri(now, 900, 108)));
        v2_display_text(tx, ty, label, scale, V2_BG);
    } else if (selected) {
        v2_display_fill(x, y, w, h,
                        elrs_blend(V2_ORANGE, V2_BG,
                                   28 + elrs_tri(now, 2800, 28)));
        v2_display_rect(x, y, w, h, V2_ORANGE);
        v2_display_text(tx, ty, label, scale, V2_ORANGE);
    } else {
        v2_display_rect(x, y, w, h, V2_G1);
        v2_display_text(tx, ty, label, scale, V2_WHITE);
    }
}

/* Short, fixed captions for the six quick pages, in the tool's idiom. */
static const char *elrs_quick_tag(int page)
{
    switch (page) {
    case 0: return "RF LINK";
    case 1: return "RF POWER";
    case 2: return "RF MODE";
    case 3: return "VTX";
    case 4: return "WIFI/BLE";
    case 5: return "BACKPACK";
    default: return "RF";
    }
}

/*
 * Device page: the tool's "configuration" screen. Device name and link state
 * in the header, the settings that matter at a glance as rows, model id in the
 * tile strip so it stays reachable.
 *
 * No antenna icon here: the classic page draws one, and it would overlap the
 * Antenna row this layout puts in the same place.
 */
static void draw_device_elrs(void)
{
    clear_page();
    const bool ok = s.status.connected;
    /* Name-matched rows come from the parameter cache. After a disconnect the
     * firmware resets that cache but the ids stay set, and param_get() still
     * returns a zeroed slot, which printed "0" instead of "--". */
    const bool have_params = ok && crsf_params_is_loaded(MODULE_ID);

    char right[24];
    if (ok) {
        snprintf(right, sizeof(right), "%s", s.rf_band);
    } else {
        strcpy(right, "NO LINK");
    }
    const char *name = (ok && s.status.device_name[0]) ? s.status.device_name : "NO MODULE";
    /* The header is 19 px tall and holds scale 2 text; a long name is clipped
     * by the same rule the classic page uses. */
    char head[24];
    snprintf(head, sizeof(head), "%.10s", name);
    elrs_header(head, right, ok);
    if (ok) {
        elrs_signal_bars(152, 16, now_ms());
    }

    char rate[24] = "--";
    char power[24] = "--";
    char tlm[24] = "--";
    char ant[24] = "--";
    crsf_param_field_t f;
    if (have_params && param_get(s.id_rate, &f)) param_value_text(&f, rate, sizeof(rate));
    if (have_params && param_get(s.id_power, &f)) param_value_text(&f, power, sizeof(power));
    if (have_params && param_get(s.id_tlm, &f)) param_value_text(&f, tlm, sizeof(tlm));
    if (s.rf_ant < 5) {
        static const char *const ants[] = { "Single", "AntDiv", "TrueDiv", "Gemini", "GemX" };
        strcpy(ant, ants[s.rf_ant]);
    }

    elrs_row(ELRS_ROW_TOP, "Rate", rate, true, false, 0);
    elrs_rule(ELRS_ROW_TOP + ELRS_ROW_H - 1);
    elrs_row(ELRS_ROW_TOP + ELRS_ROW_H, "Power", power, false, false, 0);
    elrs_rule(ELRS_ROW_TOP + 2 * ELRS_ROW_H - 1);
    elrs_row(ELRS_ROW_TOP + 2 * ELRS_ROW_H, "Telem", tlm, false, false, 0);
    elrs_rule(ELRS_ROW_TOP + 3 * ELRS_ROW_H - 1);
    elrs_row(ELRS_ROW_TOP + 3 * ELRS_ROW_H, "Antenna", ant, false, false, 0);

    /* Model id as a tile, so it is visible without opening the model page. */
    char model[8];
    if (ok) {
        snprintf(model, sizeof(model), "%02u", (unsigned)(crsf_driver_get_model_id() % 64));
    } else {
        strcpy(model, "--");
    }
    /* "TX Pwr" not "TX Power": a tile is 74 px, which is 6 characters, and
     * "%.6s" cut "TX Power" to the mid-word fragment "TX Pow". */
    elrs_tiles("TX Pwr", "VTX", model);
    draw_toast();
}

/*
 * Quick page: the tool's per-category settings page. The three rows are the
 * same ones the classic carousel shows, plus the selected value repeated large
 * underneath, which is how the tool presents the control being changed.
 */
static void draw_quick_elrs(void)
{
    clear_page();
    const int rows = s.quick_rows;
    if (rows <= 0) {
        s.hatch_w = 0;
        elrs_header(elrs_quick_tag(s.quick_page), "", false);
        draw_toast();
        return;
    }

    char right[16];
    if (s.quick_edit) {
        strcpy(right, "EDIT");
    } else {
        snprintf(right, sizeof(right), "%d/%d", s.quick_page + 1, 6);
    }
    elrs_header(elrs_quick_tag(s.quick_page), right, false);

    const int sel = s.quick_sel >= 0 && s.quick_sel < rows ? s.quick_sel : 0;

    /* Up to three rows fit above the hero block; the selected row is always
     * kept in the visible window, because a 135 px panel cannot scroll. */
    const int visible = rows < 3 ? rows : 3;
    int first = sel - 1;
    if (first < 0) first = 0;
    if (first + visible > rows) first = rows - visible;

    /* UP/DOWN row slide and LEFT/RIGHT chip slide: the same timing the classic
     * carousel uses, so a row change or a value change reads as movement rather
     * than a jump. */
    int rdy = 0;
    const int row_el = (int)(now_ms() - s.quick_sel_ms);
    if (s.quick_sel_ms != 0 && row_el >= 0 && row_el < V2_UI_VAL_MS &&
        s.quick_sel_from != s.quick_sel) {
        const int span = 40;
        rdy = s.quick_row_dir * (span - (span * row_el) / V2_UI_VAL_MS);
    }
    int vdx = 0;
    const int val_el = (int)(now_ms() - s.quick_val_ms);
    if (s.quick_val_ms != 0 && val_el >= 0 && val_el < V2_UI_VAL_MS) {
        const int span = 26;
        vdx = s.quick_val_dir * (span - (span * val_el) / V2_UI_VAL_MS);
    }

    for (int i = 0; i < visible; i++) {
        const int row = first + i;
        char val[24];
        /*
         * No temporary s.quick_sel mutation here: quick_row_value() already
         * compares its row argument against s.quick_sel to decide which row
         * shows the pending edit value. Setting s.quick_sel = row made every
         * row take the edit branch while editing.
         */
        quick_row_value(row, val, sizeof(val));
        const int y = ELRS_ROW_TOP + i * ELRS_ROW_H + rdy;
        const bool is_sel = (row == sel);
        elrs_row(y, quick_label(row), val, is_sel, is_sel && s.quick_edit,
                 is_sel ? vdx : 0);
        if (i + 1 < visible) {
            elrs_rule(y + ELRS_ROW_H - 1);
        }
    }

    /*
     * Hero block: the selected control, repeated large. It starts at y=70 so the
     * box ends above the <PAGE> hint (y=124), and the value is clipped at the
     * box edge: a 23-character option name otherwise ran to x=283.
     */
    char big[24];
    quick_row_value(sel, big, sizeof(big));

    int scale = 4;
    while (scale > 1 && v2_display_text_width(big, scale) > LCD_H_RES - 28) {
        scale--;
    }
    const int text_h = 7 * scale;
    const int hy = 70;
    const int box_h = text_h + 18;
    v2_display_fill(6, hy, LCD_H_RES - 12, box_h, V2_BG);
    /* while editing, the hero frame pulses: the static border was too quiet
     * a cue next to the classic page's flowing hatch stripes */
    v2_display_rect(6, hy, LCD_H_RES - 12, box_h,
                    s.quick_edit
                        ? elrs_blend(V2_ORANGE, V2_BG,
                                     148 + elrs_tri(now_ms(), 900, 108))
                        : V2_G1);
    v2_display_text(10, hy + 4, quick_label(sel), 1, V2_G3);
    v2_display_text_clip(10 + vdx, hy + 14, LCD_H_RES - 8, big, scale, V2_ORANGE);

    if (s.quick_edit) {
        /* LEFT/RIGHT adjust the value here, not the page: say so */
        elrs_hint("HOLD < BACK", "OK SAVE");
    } else {
        v2_display_text_right(234, 124, "<PAGE>", 1, V2_G4);
    }
    draw_toast();
}

/*
 * Model page: two rows (id and match) in the same idiom, with the id shown
 * large because that is the value being changed most often.
 */
static void draw_model_elrs(void)
{
    clear_page();
    elrs_header("Model", s.model_edit ? "EDIT" : "", s.status.connected);

    char id[8];
    snprintf(id, sizeof(id), "%02u", (unsigned)s.model_sel);
    const bool id_sel = s.model_row == 0;

    elrs_row(ELRS_ROW_TOP, "ID", id, id_sel, s.model_edit && id_sel, 0);
    elrs_rule(ELRS_ROW_TOP + ELRS_ROW_H - 1);
    elrs_row(ELRS_ROW_TOP + ELRS_ROW_H, "Match", s.mm_opt ? "ON" : "OFF",
             !id_sel, s.model_edit && !id_sel, 0);

    /*
     * The id repeated large, placed between the rows (ending y=51) and the
     * tile strip (starting y=106): box y=58..99, label at 61, id (scale 4,
     * 28 px tall) at 70..97. At scale 5 the digits reached y=116 and the tiles
     * painted over their bottom third.
     */
    v2_display_fill(6, 58, LCD_H_RES - 12, 42, V2_BG);
    v2_display_rect(6, 58, LCD_H_RES - 12, 42,
                    id_sel ? (s.model_edit
                                  ? elrs_blend(V2_ORANGE, V2_BG,
                                               148 + elrs_tri(now_ms(), 900, 108))
                                  : V2_ORANGE)
                           : V2_G1);
    v2_display_text(12, 61, "MODEL ID", 1, V2_G3);
    v2_display_text(12, 70, id, 4, id_sel ? V2_ORANGE : V2_WHITE);

    elrs_tiles(id_sel ? "ID" : "Match", "Send", "Back");
    draw_toast();
}

// Split a device name into at most max_lines rows of max_chars characters.
static int wrap_name(const char *name, int max_chars, char out[][24], int max_lines)
{
    int n = 0;
    const char *p = name;
    while (*p && n < max_lines) {
        while (*p == ' ') {
            p++;
        }
        if (!*p) {
            break;
        }
        const int len = (int)strlen(p);
        int take;
        if (len <= max_chars) {
            take = len;
        } else {
            take = max_chars;
            for (int k = max_chars; k > 0; k--) {
                if (p[k] == ' ') {
                    take = k;
                    break;
                }
            }
        }
        int c = 0;
        for (int k = 0; k < take && c < 23; k++) {
            out[n][c++] = p[k];
        }
        while (c > 0 && out[n][c - 1] == ' ') {
            c--;
        }
        out[n][c] = 0;
        n++;
        p += take;
        while (*p == ' ') {
            p++;
        }
    }
    if (n == 0) {
        out[0][0] = 0;
        n = 1;
    }
    return n;
}

static void draw_device(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_device_elrs();
        return;
    }
    clear_page();
    const bool module_ok = s.status.connected;

    // No header bar: the name block owns the top of the screen.
    const char *name = (module_ok && s.status.device_name[0]) ? s.status.device_name
                                                               : "NO MODULE";
    char lines[3][24];
    int nlines;
    int ns;
    // "NO MODULE" goes through the same ladder as a device name
    if (v2_display_text_width(name, 4) <= 146) {
        ns = 4;
        nlines = 1;
        strncpy(lines[0], name, 23);
        lines[0][23] = 0;
    } else if (strlen(name) <= 16) {
        // two rows of 8 characters at scale 3 (8 * 18 - 3 = 141 px)
        ns = 3;
        nlines = wrap_name(name, 8, lines, 2);
    } else if (strlen(name) <= 24) {
        ns = 2;
        nlines = wrap_name(name, 12, lines, 2);
    } else {
        ns = 1;
        nlines = wrap_name(name, 12, lines, 3);
    }

    const int line_h = 7 * ns;
    const int total_h = nlines * line_h + (nlines - 1) * 2;
    const int name_area_h = 60;
    const int name_top = module_ok ? (name_area_h - total_h) / 2 : 4;
    if (!module_ok) {
        // flush with the top of the white model box, height follows the text
        v2_display_fill(0, 0, 147, total_h + 8, V2_ORANGE);
    }
    for (int i = 0; i < nlines; i++) {
        const int y = name_top + i * (line_h + 2);
        const v2_color_t c = module_ok ? V2_ORANGE : V2_BG;
        // the lines were wrapped / width-checked to fit the 150 px name column,
        // so draw them whole: text_clip counts a full advance per glyph and
        // would drop the last character of a line that just fits.
        // bold (also for NO MODULE): repeat the pass right-ward by 2 px
        v2_display_text(6, y, lines[i], ns, c);
        v2_display_text(7, y, lines[i], ns, c);
        v2_display_text(8, y, lines[i], ns, c);
    }

    const int label_y = 64;
    v2_display_text(6, label_y, "RF", 1, V2_G3);
    v2_display_text(6, label_y + 13, s.rf_band, 3, V2_WHITE);   // centred on the icon
    v2_display_text(100, label_y, "ANT", 1, V2_G3);
    if (module_ok) {
        draw_antenna_icon(ANT_ICON_X, ANT_ICON_Y, s.rf_ant,
                          (int)((now_ms() / V2_UI_ANT_STEP_MS) % 3));
    } else {
        v2_display_fill(100, 86, 32, 2, V2_WHITE);   // "--" placeholder
    }

    char buf[24];
    snprintf(buf, sizeof(buf), "FW %u.%u.%u", s.status.fw_major, s.status.fw_minor,
             s.status.fw_revision);
    v2_display_text(6, 108, buf, 1, V2_G3);
    format_baud(buf, sizeof(buf), crsf_driver_get_current_baudrate());
    char baud_line[32];
    snprintf(baud_line, sizeof(baud_line), "BAUD %s", buf);
    v2_display_text(6, 120, baud_line, 1, V2_G3);

    // white model box runs the full screen height
    v2_display_fill(150, 0, 90, LCD_V_RES, V2_WHITE);
    box_text(150, 90, 8, "MODEL", 1, V2_BG);
    int ms = 6;
    if (module_ok) {
        snprintf(buf, sizeof(buf), "%02u", (unsigned)(crsf_driver_get_model_id() % 64));
    } else {
        strcpy(buf, "--");
    }
    // centre the number between the MODEL label (ends at 14) and the PRESS
    // block (starts at 96): rows 15..95, centre 55
    box_text(150, 90, 34 + (42 - ms * 7) / 2, buf, ms, module_ok ? V2_ORANGE : V2_G3);
    box_text(150, 90, 96, "PRESS", 1, V2_BG);
    box_text(150, 90, 108, "TO", 1, V2_BG);
    box_text(150, 90, 120, "SELECT", 1, V2_BG);
}

static void model_find_match(void)
{
    s.id_model_match = find_select_by_name("MODEL MATCH");
    s.mm_opt = 0;
    crsf_param_field_t f;
    if (s.id_model_match >= 0 &&
        crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)s.id_model_match, &f) &&
        field_type(&f) == PARAM_FIELD_SELECT) {
        const int c = select_count(f.values);
        if (c > 0) {
            s.mm_opt = (uint8_t)((uint32_t)f.value % (uint32_t)c);
        }
    }
}

static void quick_fill_disc(int cx, int cy, int r, v2_color_t c)
{
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r * r) {
                v2_display_pixel(cx + dx, cy + dy, c);
            }
        }
    }
}

static void quick_fill_round(int x, int y, int w, int h, int r, v2_color_t c)
{
    v2_display_fill(x + r, y, w - 2 * r, h, c);
    v2_display_fill(x, y + r, w, h - 2 * r, c);
    quick_fill_disc(x + r, y + r, r, c);
    quick_fill_disc(x + w - 1 - r, y + r, r, c);
    quick_fill_disc(x + r, y + h - 1 - r, r, c);
    quick_fill_disc(x + w - 1 - r, y + h - 1 - r, r, c);
}

static void model_write_match(uint8_t v)
{
    if (s.id_model_match < 0) {
        model_find_match();
    }
    if (s.id_model_match < 0) {
        if (!crsf_params_is_loaded(MODULE_ID)) {
            if (!s.load_requested) {
                crsf_driver_trigger_param_load();
                s.load_requested = true;
            }
            toast("LOADING PARAMS");
        } else {
            toast("NOT AVAILABLE");
        }
        return;
    }
    if (crsf_driver_write_param(MODULE_ID, (uint8_t)s.id_model_match, &v, 1)) {
        crsf_params_apply_write(MODULE_ID, (uint8_t)s.id_model_match, &v, 1);
        s.mm_opt = v;
        toast(v ? "MATCH ON" : "MATCH OFF");
    } else {
        toast("TX QUEUE FULL");
    }
}

// ------------------------------------------------------------- settings page

typedef enum {
    QK_RATE,
    QK_TELE,
    QK_SWCH,
    QK_LINK,    // Link Mode: Normal / MAVLink (ELRS 4.1+)
    QK_PWR,     // Max Power (dual-band pairs show the 2.4 GHz side)
    QK_BAND,    // RF Band: 2.4G / SubG / Dual
    QK_ANT,     // Antenna Mode: GEMI / ANT1 / ANT2 / SWCH
    QK_DYN,
    QK_FAN,
    // VTX Administrator folder
    QK_VTXB,    // Band/Enable
    QK_CHAN,    // Channel (uint8 1..8)
    QK_VTXP,    // Pwr Lvl
    QK_VTXPIT,  // Pitmode
    // WiFi Connectivity folder
    QK_WIFION,  // Enable WiFi (command)
    QK_WIFIRX,  // Enable Rx WiFi (command)
    QK_WIFIBP,  // Enable Backpack WiFi (command)
    QK_WIFIVRX, // Enable VRx WiFi (command)
    QK_BLE,     // BLE Joystick (command, ESP32 modules)
    // Backpack folder
    QK_BPEN,    // Backpack Off / On
    QK_DVR,     // DVR Rec
    QK_DVRST,   // DVR Srt Dly
    QK_DVRSP,   // DVR Stp Dly
    QK_HTEN,    // HT Enable
    QK_HTST,    // HT Start Channel
    QK_BPTEL,   // Telemetry: Off / ESPNow / WiFi
    QK_BVER,    // Version (info)
} quick_kind_t;

// One page is a list of parameter definitions: name in the CRSF tree, CRSF
// field type, and the row kind it is drawn as.
typedef struct {
    uint8_t kind;
    const char *name;
    uint8_t type;
} quick_param_def_t;

static const quick_param_def_t s_qk_page0[] = {
    {QK_TELE, "TELEM RATIO", PARAM_FIELD_SELECT},
    {QK_SWCH, "SWITCH MODE", PARAM_FIELD_SELECT},
    {QK_LINK, "LINK MODE", PARAM_FIELD_SELECT},
};

static const quick_param_def_t s_qk_page1[] = {
    {QK_PWR, "MAX POWER", PARAM_FIELD_SELECT},
    {QK_DYN, "DYNAMIC", PARAM_FIELD_SELECT},
    {QK_FAN, "FAN THRESH", PARAM_FIELD_SELECT},
};

static const quick_param_def_t s_qk_page2[] = {
    {QK_BAND, "RF BAND", PARAM_FIELD_SELECT},
    {QK_RATE, "PACKET RATE", PARAM_FIELD_SELECT},
    {QK_ANT, "ANTENNA MODE", PARAM_FIELD_SELECT},
};

static const quick_param_def_t s_qk_page3[] = {
    {QK_VTXB, "BAND/ENABLE", PARAM_FIELD_SELECT},
    {QK_CHAN, "CHANNEL", PARAM_FIELD_UINT8},
    {QK_VTXP, "PWR LVL", PARAM_FIELD_SELECT},
    {QK_VTXPIT, "PITMODE", PARAM_FIELD_SELECT},
};

static const quick_param_def_t s_qk_page4[] = {
    {QK_WIFION, "ENABLE WIFI", PARAM_FIELD_COMMAND},
    {QK_WIFIRX, "ENABLE RX WIFI", PARAM_FIELD_COMMAND},
    {QK_WIFIBP, "ENABLE BACKPACK WIFI", PARAM_FIELD_COMMAND},
    {QK_WIFIVRX, "ENABLE VRX WIFI", PARAM_FIELD_COMMAND},
    {QK_BLE, "BLE JOYSTICK", PARAM_FIELD_COMMAND},
};

static const quick_param_def_t s_qk_page5[] = {
    {QK_BPEN, "BACKPACK", PARAM_FIELD_SELECT},
    {QK_DVR, "DVR REC", PARAM_FIELD_SELECT},
    {QK_DVRST, "DVR SRT DLY", PARAM_FIELD_SELECT},
    {QK_DVRSP, "DVR STP DLY", PARAM_FIELD_SELECT},
    {QK_HTEN, "HT ENABLE", PARAM_FIELD_SELECT},
    {QK_HTST, "HT START CHANNEL", PARAM_FIELD_SELECT},
    {QK_BPTEL, "TELEMETRY", PARAM_FIELD_SELECT},
    {QK_BVER, "VERSION", PARAM_FIELD_INFO},
};

static const char *quick_label(int row)
{
    switch (s.quick_row_kind[row]) {
    case QK_RATE: return "RATE";
    case QK_TELE: return "TELE";
    case QK_SWCH: return "SWCH";
    case QK_LINK: return "LINK";
    case QK_PWR:  return "PWR";
    case QK_BAND: return "BAND";
    case QK_ANT:  return "ANT";
    case QK_DYN:  return "DYN";
    case QK_FAN:  return "FAN";
    case QK_VTXB: return "BAND";
    case QK_CHAN: return "CHAN";
    case QK_VTXP: return "PWR";
    case QK_VTXPIT: return "PIT";
    case QK_WIFION: return "WIFI";
    case QK_WIFIRX: return "RXWIFI";
    case QK_WIFIBP: return "BPWIFI";
    case QK_WIFIVRX: return "VRXWIFI";
    case QK_BLE:  return "BLE";
    case QK_BPEN: return "BKPAK";
    case QK_DVR:  return "DVR";
    case QK_DVRST: return "DVR SRT";
    case QK_DVRSP: return "DVR STP";
    case QK_HTEN: return "HT EN";
    case QK_HTST: return "HT ST";
    case QK_BPTEL: return "TLM";
    case QK_BVER: return "VER";
    default:      return "--";
    }
}

static const quick_param_def_t *quick_page_defs(int page, int *count)
{
    switch (page) {
    case 1:
        *count = (int)(sizeof(s_qk_page1) / sizeof(s_qk_page1[0]));
        return s_qk_page1;
    case 2:
        *count = (int)(sizeof(s_qk_page2) / sizeof(s_qk_page2[0]));
        return s_qk_page2;
    case 3:
        *count = (int)(sizeof(s_qk_page3) / sizeof(s_qk_page3[0]));
        return s_qk_page3;
    case 4:
        *count = (int)(sizeof(s_qk_page4) / sizeof(s_qk_page4[0]));
        return s_qk_page4;
    case 5:
        *count = (int)(sizeof(s_qk_page5) / sizeof(s_qk_page5[0]));
        return s_qk_page5;
    default:
        *count = (int)(sizeof(s_qk_page0) / sizeof(s_qk_page0[0]));
        return s_qk_page0;
    }
}

static int16_t quick_def_id(const quick_param_def_t *def)
{
    return def->type == PARAM_FIELD_INFO
               ? find_param_by_name_type_exact(def->name, def->type)
               : find_param_by_name_type(def->name, def->type);
}

/*
 * Slot shown at a row position of the current quick page. Without a theme
 * (v2_theme_quick_row_count() == 0) the rows keep the order of the page's
 * definition table, so slot == position and the page is exactly what it is
 * today. A theme lists the slots it wants in its own order; a position whose
 * entry is absent (0xFF) or names a slot this page does not have drops out.
 *
 * The mapping is applied once, where the rows are built: every consumer -
 * the value text, the draw path, the edit and save paths, the row stepping -
 * reads s.quick_row_slot[], which then holds the slot the user actually sees,
 * so a value edit always writes the row on screen.
 */
static int quick_row_slot_for(int page, int pos)
{
    if (v2_theme_quick_row_count() == 0) {
        return pos;
    }
    if (pos < 0 || pos >= V2_THEME_MAX_QUICK) {
        return -1;
    }
    int ndefs = 0;
    (void)quick_page_defs(page, &ndefs);
    const uint8_t slot = v2_theme_quick_row_at((uint8_t)pos);
    if (slot == V2_THEME_NO_BG || (int)slot >= ndefs) {
        return -1;
    }
    return (int)slot;
}

static int quick_row_slot_at(int pos)
{
    return quick_row_slot_for(s.quick_page, pos);
}

// A page is offered only when the module exposes at least one of its
// parameters (VTX folder, WiFi folder, Backpack folder, BLE Joystick).
static bool quick_page_available(int page)
{
    if (!crsf_params_is_loaded(MODULE_ID)) {
        return true;
    }
    int ndefs = 0;
    const quick_param_def_t *defs = quick_page_defs(page, &ndefs);
    // Availability must follow the theme's row mapping, not the raw definition
    // table: a page whose every visible position maps to a missing slot has no
    // rows even though the module does expose some of its parameters.
    for (int pos = 0; pos < ndefs; pos++) {
        const int slot = quick_row_slot_for(page, pos);
        if (slot >= 0 && quick_def_id(&defs[slot]) >= 0) {
            return true;
        }
    }
    return false;
}

// Every visible row maps onto one parameter slot of the page.
static void quick_find_params(void)
{
    int ndefs = 0;
    const quick_param_def_t *defs = quick_page_defs(s.quick_page, &ndefs);
    for (int i = 0; i < 8; i++) {
        s.quick_id[i] = -1;
        s.quick_opt[i] = 0;
        s.quick_cnt[i] = 0;
    }
    for (int i = 0; i < ndefs; i++) {
        s.quick_id[i] = quick_def_id(&defs[i]);
        crsf_param_field_t f;
        if (s.quick_id[i] < 0 ||
            !crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)s.quick_id[i], &f)) {
            continue;
        }
        const uint8_t type = field_type(&f);
        if (type == PARAM_FIELD_SELECT) {
            const int c = select_count(f.values);
            if (c > 0) {
                s.quick_cnt[i] = (uint8_t)c;
                s.quick_opt[i] = (uint8_t)((uint32_t)f.value % (uint32_t)c);
            }
        } else if (type == PARAM_FIELD_UINT8) {
            s.quick_cnt[i] = 1;
            s.quick_opt[i] = (uint8_t)f.value;
        }
    }

    // rows always present on their page
    const bool loaded = crsf_params_is_loaded(MODULE_ID);
    int n = 0;
    for (int pos = 0; pos < ndefs; pos++) {
        // the theme may reorder or drop positions; slot == pos without one
        const int i = quick_row_slot_at(pos);
        if (i < 0) {
            continue;
        }
        bool core = false;
        switch (defs[i].kind) {
        case QK_TELE:
        case QK_SWCH:
        case QK_RATE:
        case QK_PWR:
        case QK_DYN:
            core = true;
            break;
        default:
            break;
        }
        // optional rows drop out when the module does not expose them, but
        // only once the parameter list is known, otherwise they pop in late
        if (!core && loaded && s.quick_id[i] < 0) {
            continue;
        }
        s.quick_row_kind[n] = defs[i].kind;
        s.quick_row_slot[n] = (uint8_t)i;
        n++;
    }
    s.quick_rows = (uint8_t)n;
    if (s.quick_sel >= (int8_t)s.quick_rows) {
        s.quick_sel = (int8_t)(s.quick_rows - 1);
    }
    if (s.quick_sel < 0) {
        s.quick_sel = 0;
    }
}

static void quick_goto(int page)
{
    s.quick_page = (uint8_t)page;
    s.quick_sel = 0;
    s.quick_sel_ms = 0;
    s.quick_val_ms = 0;
    s.quick_edit = false;
    quick_find_params();
    s.scene = SC_QUICK;
    s.scene_ms = now_ms();
    if (!crsf_params_is_loaded(MODULE_ID) && !s.load_requested) {
        crsf_driver_trigger_param_load();
        s.load_requested = true;
    }
}

// number of quick pages: 0 (tele/swch) .. 5 (Backpack)
#define QUICK_PAGE_COUNT 6

/*
 * Fill seq with the effective quick page order and return its length.
 *
 * A theme names the pages it wants, in its order: entries that are not a
 * quick page and repeats are skipped, and a theme that names no valid page
 * leaves the built-in order in force. The override applies only when a theme
 * payload was actually parsed (v2_theme_ready()): the built-in page_order
 * names the master pages SC_DASH..SC_DEVICE, which are unreachable, and
 * reading those scene ids as quick page indices would reorder the carousel on
 * a device that has no theme installed.
 */
static int quick_page_seq(int *seq, bool *themed)
{
    static const int builtin[QUICK_PAGE_COUNT] = {2, 1, 0, 3, 4, 5};
    int n = 0;
    if (v2_theme_ready()) {
        const uint8_t count = v2_theme_page_count();
        for (uint8_t i = 0; i < count; i++) {
            const uint8_t page = v2_theme_page_at(i);
            if (page >= QUICK_PAGE_COUNT) {
                continue;       // not a quick page
            }
            bool dup = false;
            for (int k = 0; k < n; k++) {
                if (seq[k] == (int)page) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                seq[n++] = (int)page;
            }
        }
    }
    *themed = n > 0;
    if (n == 0) {
        for (int i = 0; i < QUICK_PAGE_COUNT; i++) {
            seq[i] = builtin[i];
        }
        n = QUICK_PAGE_COUNT;
    }
    return n;
}

// page order: 2 (band/rate/antenna) -> 1 (power) -> 0 (tele/swch) ->
// 3 (VTX) -> 4 (WiFi) -> 5 (Backpack), or the pages the theme names; pages
// the module does not offer are skipped, -1 means stepping past either end
// (back to the device page)
static int quick_page_step(int current, int dir)
{
    int seq[QUICK_PAGE_COUNT];
    bool themed = false;
    const int n = quick_page_seq(seq, &themed);
    int pos = dir > 0 ? -1 : n;
    for (int i = 0; i < n; i++) {
        if (seq[i] == current) {
            pos = i;
        }
    }
    for (int i = pos + dir; i >= 0 && i < n; i += dir) {
        if (quick_page_available(seq[i])) {
            return seq[i];
        }
    }
    return -1;
}

// A page can turn out empty once the parameter list is known: fall back to
// the first page the theme asks for, or to today's core page 0 without one.
static int quick_fallback_page(void)
{
    int seq[QUICK_PAGE_COUNT];
    bool themed = false;
    const int n = quick_page_seq(seq, &themed);
    if (!themed) {
        return 0;
    }
    // A theme may list a page the module does not expose (no VTX folder, no
    // Backpack). Landing on an empty page re-runs quick_goto() on every poll,
    // so fall back to the first page that actually has rows.
    for (int i = 0; i < n; i++) {
        if (quick_page_available(seq[i])) {
            return seq[i];
        }
    }
    return 0;
}

// "Max Power" options arrive as bare milliwatts: 1000/2000 read as 1W/2W
static void quick_power_fmt(const char *text, char *out, size_t n)
{
    char *end = NULL;
    const unsigned long mw = strtoul(text, &end, 10);
    if (end == text || *end != '\0') {
        snprintf(out, n, "%s", text);   // "MatchTX" and friends
        return;
    }
    if (mw < 1000) {
        snprintf(out, n, "%lumW", mw);
    } else if (mw % 1000 == 0) {
        snprintf(out, n, "%luW", mw / 1000);
    } else {
        snprintf(out, n, "%lu.%luW", mw / 1000, (mw % 1000) / 100);
    }
}

// Max Power options are bare mW; a CE dual-band pair "25/1000" shows its 2.4 GHz side
static void quick_power_text(const char *opt, char *out, size_t n)
{
    const char *slash = strchr(opt, '/');
    quick_power_fmt(slash ? slash + 1 : opt, out, n);
}

// "RF Band" options look like "915MHz;2.4GHz;X-Band"
static void quick_band_text(const char *opt, char *out, size_t n)
{
    if (strstr(opt, "2.4")) {
        snprintf(out, n, "2.4G");
    } else if (strstr(opt, "X-Band")) {
        snprintf(out, n, "Dual");
    } else if (strstr(opt, "MHz")) {
        snprintf(out, n, "SubG");
    } else {
        snprintf(out, n, "%s", opt[0] ? opt : "--");
    }
}

// "Antenna Mode" options: "Gemini;Ant 1;Ant 2;Switch"
static void quick_ant_text(const char *opt, char *out, size_t n)
{
    if (strstr(opt, "Gemini")) {
        snprintf(out, n, "GEMI");
    } else if (strstr(opt, "Ant 1") || strstr(opt, "Ant1")) {
        snprintf(out, n, "ANT1");
    } else if (strstr(opt, "Ant 2") || strstr(opt, "Ant2")) {
        snprintf(out, n, "ANT2");
    } else if (strstr(opt, "Switch")) {
        snprintf(out, n, "SWCH");
    } else {
        snprintf(out, n, "%s", opt[0] ? opt : "--");
    }
}

static void quick_row_value(int row, char *out, size_t n)
{
    const int i = s.quick_row_slot[row];
    const uint8_t kind = s.quick_row_kind[row];
    crsf_param_field_t f;
    if (i >= 8 || s.quick_id[i] < 0 || !crsf_params_is_loaded(MODULE_ID) ||
        !crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)s.quick_id[i], &f)) {
        snprintf(out, n, "--");
        return;
    }
    if (field_type(&f) == PARAM_FIELD_UINT8) {
        // Channel: show the pending number while editing
        if (s.quick_edit && s.quick_sel == row) {
            snprintf(out, n, "%u", (unsigned)s.quick_opt[i]);
        } else {
            param_value_text(&f, out, n);
        }
        return;
    }
    if (field_type(&f) == PARAM_FIELD_COMMAND) {
        // WiFi / BLE run until cancelled: after starting, the row offers STOP
        const bool stoppable = kind == QK_WIFION || kind == QK_BLE;
        if (stoppable && (f.command_status == 1 || f.command_status == 2)) {
            snprintf(out, n, "STOP");
        } else {
            snprintf(out, n, "RUN");
        }
        return;
    }
    if (field_type(&f) == PARAM_FIELD_SELECT && s.quick_cnt[i] > 0) {
        const bool editing_this = s.quick_edit && s.quick_sel == row;
        const int idx = editing_this
                            ? (int)s.quick_opt[i]
                            : (int)((uint32_t)f.value % s.quick_cnt[i]);
        char opt[44];
        opt[0] = 0;
        select_option(f.values, idx, opt, sizeof(opt));
        if (!opt[0]) {
            snprintf(out, n, "--");
            return;
        }
        switch (kind) {
        case QK_RATE: {
            char *full = strstr(opt, " Full");
            if (full) {
                full[1] = 'F';
                full[2] = 0;
            }
            snprintf(out, n, "%s", opt);
            break;
        }
        case QK_SWCH:
            snprintf(out, n, "%s", strstr(opt, "Hybrid") ? "HYB" : opt);
            break;
        case QK_LINK:
            snprintf(out, n, "%s", strstr(opt, "MAV") ? "MAVL" : "NORM");
            break;
        case QK_PWR:
            quick_power_text(opt, out, n);
            break;
        case QK_BAND:
            quick_band_text(opt, out, n);
            break;
        case QK_ANT:
            quick_ant_text(opt, out, n);
            break;
        case QK_VTXB:
            snprintf(out, n, "%s", strstr(opt, "Disabled") ? "OFF" : opt);
            break;
        case QK_VTXP:
            snprintf(out, n, "%s", strcmp(opt, "-") == 0 ? "NONE" : opt);
            break;
        default:
            snprintf(out, n, "%s", opt);
            break;
        }
    } else {
        param_value_text(&f, out, n);
        if (kind == QK_BVER && out[0] == 0) {
            snprintf(out, n, "NOT FOUND");
        }
    }
}


// Two-word labels ("DVR SRT", "HT ST") look too airy with the font's
// fixed-width space; draw them with a half-width gap and measure them the
// same way so the layout still matches the pixels.
static int quick_word_gap(int scale)
{
    return scale == 1 ? 6 : 3 * scale;
}

static int quick_label_width(const char *t, int scale)
{
    const int gap = quick_word_gap(scale);
    int w = 0;
    bool first = true;
    while (t && *t) {
        const char *e = strchr(t, ' ');
        size_t len = e ? (size_t)(e - t) : strlen(t);
        char word[32];
        if (len >= sizeof(word)) {
            len = sizeof(word) - 1;
        }
        memcpy(word, t, len);
        word[len] = 0;
        if (!first) {
            w += gap;
        }
        w += v2_display_text_width(word, scale);
        first = false;
        if (!e) {
            break;
        }
        t = e + 1;
    }
    return w;
}

static void quick_draw_label(int x, int y, int max_x, const char *t, int scale,
                             v2_color_t c)
{
    const int gap = quick_word_gap(scale);
    bool first = true;
    while (t && *t) {
        const char *e = strchr(t, ' ');
        size_t len = e ? (size_t)(e - t) : strlen(t);
        char word[32];
        if (len >= sizeof(word)) {
            len = sizeof(word) - 1;
        }
        memcpy(word, t, len);
        word[len] = 0;
        if (!first) {
            x += gap;
        }
        if (x >= max_x) {
            break;
        }
        v2_display_text_clip(x, y, max_x, word, scale, c);
        x += v2_display_text_width(word, scale);
        first = false;
        if (!e) {
            break;
        }
        t = e + 1;
    }
}

// Diagonal hatch rectangle under the selected row. The stripes are lit
// where (x + y - phase) mod 5 is 0 or 1, so the pattern flows right as the
// phase grows. Repainting the rect on its own (s.hatch_x/y/w) lets the UI
// loop refresh just this band while a value is being edited.
static void quick_draw_hatch(int x, int y, int w, int h, int phase)
{
    v2_display_fill(x, y, w, h, V2_BG);
    for (int yy = 0; yy < h; yy++) {
        for (int xx = 0; xx < w; xx++) {
            int v = (xx + yy - phase) % 5;
            if (v < 0) {
                v += 5;
            }
            if (v < 2) {
                v2_display_fill(x + xx, y + yy, 1, 1, V2_ORANGE);
            }
        }
    }
}

// Wide-body variant of the label helpers: each glyph pixel is pw x ph screen
// pixels, so the grey rows can be stretched while staying the same height.
static void quick_draw_label_wb(int x, int y, int max_x, const char *t, int pw,
                                int ph, v2_color_t c)
{
    const int gap = 3 * pw;
    bool first = true;
    while (t && *t) {
        const char *e = strchr(t, ' ');
        size_t len = e ? (size_t)(e - t) : strlen(t);
        char word[32];
        if (len >= sizeof(word)) {
            len = sizeof(word) - 1;
        }
        memcpy(word, t, len);
        word[len] = 0;
        if (!first) {
            x += gap;
        }
        if (x >= max_x) {
            break;
        }
        v2_display_text_stretch_clip(x, y, max_x, word, pw, ph, c);
        x += v2_display_text_width_stretch(word, pw);
        first = false;
        if (!e) {
            break;
        }
        t = e + 1;
    }
}

// True while the row's command reports executing (the module pushed an
// lcsClick / lcsExecuting status). Only WiFi / BLE can be cancelled.
static bool quick_row_running(int row)
{
    const uint8_t kind = s.quick_row_kind[row];
    if (kind != QK_WIFION && kind != QK_BLE) {
        return false;
    }
    const int i = s.quick_row_slot[row];
    crsf_param_field_t f;
    return s.quick_id[i] >= 0 &&
           crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)s.quick_id[i], &f) &&
           (f.command_status == 1 || f.command_status == 2);
}

// The WiFi / BLE commands are long-running: while their status says
// executing, the handset stays locked on a dedicated status page.
static bool mode_cmd_running(int16_t id)
{
    crsf_param_field_t f;
    return id >= 0 &&
           crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)id, &f) &&
           (f.command_status == 1 || f.command_status == 2);
}

static int16_t mode_cmd_id(bool wifi)
{
    return find_param_by_name_type(wifi ? "ENABLE WIFI" : "BLE JOYSTICK",
                                   PARAM_FIELD_COMMAND);
}

static void enter_mode_page(bool wifi, uint8_t cmd_id)
{
    s.lock_cmd_id = (int8_t)cmd_id;
    s.lock_armed = true;
    s.lock_grace_until = now_ms() + 1500;
    scene_slide(wifi ? SC_WIFI : SC_BLE, 1, 1);
}

// CENTER on the locked page cancels the mode: the module leaves WiFi / BLE
// and reboots back to setup mode.
static void stop_mode(void)
{
    int16_t id = s.lock_cmd_id;
    if (id < 0) {
        id = mode_cmd_id(s.scene == SC_WIFI);
    }
    if (id < 0) {
        toast("NOT AVAILABLE");
        return;
    }
    uint8_t cancel = 5;   // lcsCancel
    if (crsf_driver_write_param(MODULE_ID, (uint8_t)id, &cancel, 1)) {
        toast("STOPPED");
        s.lock_armed = true;
        // lcsCancel reboots the module ~400 ms later: hold the page across
        // the drop-out and leave only when it is back in setup mode
        s.lock_grace_until = now_ms() + 1200;
    } else {
        toast("TX QUEUE FULL");
    }
}

// Crowded pages (VTX, WiFi, Backpack) scroll as a three-item carousel -
// previous / selected / next - with the selected option to the right of its
// label. The left rail has one tick per visible row, so the scale always
// lines up with the three texts. At most three items are ever on screen.
static void draw_quick_carousel(int rows)
{
    const int sel = s.quick_sel >= 0 && s.quick_sel < rows ? s.quick_sel : 0;
    const int prev = rows > 1 ? (sel - 1 + rows) % rows : -1;
    const int next = rows > 1 ? (sel + 1) % rows : -1;

    const int x_text = 34;
    const int y_prev = 11;
    const int y_sel = 67;   // panel centre, so the middle block sits dead centre
    const int y_next = 110;

    const char *name = quick_label(sel);
    char val[44];
    quick_row_value(sel, val, sizeof(val));

    // value to the right of the label; keep the selected name as large as
    // possible, then the value, dropping each a step only when the pair
    // would not fit across
    static const int name_scales[3] = {4, 3, 2};
    int nscale = 2;
    int vscale = 2;
    int nw = 0;
    int vw = 0;
    bool fits = false;
    for (int i = 0; i < 3 && !fits; i++) {
        nscale = name_scales[i];
        nw = quick_label_width(name, nscale);
        for (vscale = 3; vscale >= 2; vscale--) {
            vw = v2_display_text_width(val, vscale);
            if (x_text + nw + 10 + vw + 10 <= 236) {
                fits = true;
                break;
            }
        }
    }
    if (!fits) {
        nscale = 2;
        vscale = 2;
        nw = v2_display_text_width(name, nscale);
        vw = v2_display_text_width(val, vscale);
    }
    const int name_y = y_sel - (7 * nscale) / 2;
    const int vx = x_text + nw + 10;
    const int vy = y_sel - (7 * vscale) / 2;
    const int vh = 7 * vscale + 10;

    // counter sits exactly halfway between the row above and the label
    const int y_cnt = (name_y + 21) / 2;

    // UP/DOWN switch: the whole column slides one step in the key's direction
    int rdy = 0;
    const int row_el = (int)(now_ms() - s.quick_sel_ms);
    if (s.quick_sel_ms != 0 && row_el >= 0 && row_el < V2_UI_VAL_MS &&
        s.quick_sel_from != s.quick_sel) {
        const int span = 40;
        rdy = s.quick_row_dir * (span - (span * row_el) / V2_UI_VAL_MS);
    }

    // rail: a tick centred on each grey option, the arrow on the selected one
    tri_left(16, y_sel + rdy, V2_RED);
    if (rows > 1) {
        v2_display_fill(16, y_prev + 6 + rdy, 8, 2, V2_G4);
        v2_display_fill(16, y_next + 6 + rdy, 8, 2, V2_G4);
        quick_draw_label_wb(x_text, y_prev + rdy, 232, quick_label(prev), 4, 2,
                            V2_G4);
    }

    // the counter stays, even on a page with a single row (01/01)
    char cnt[16];
    char total[16];
    snprintf(cnt, sizeof(cnt), "%02u", (unsigned)(sel + 1));
    snprintf(total, sizeof(total), "/%02u", (unsigned)rows);
    v2_display_text(x_text, y_cnt + rdy, cnt, 1, V2_RED);
    v2_display_text(x_text + v2_display_text_width(cnt, 1) + 2, y_cnt + rdy, total,
                    1, V2_G4);

    // mirrored hatch block: the 01/0x line flipped across the selected row,
    // a rectangle of diagonal orange lines; it slides with the same rdy as
    // the rows during an UP/DOWN switch. While the row is being edited the
    // stripes flow left to right (time based, so the speed is frame-rate
    // independent).
    const int hatch_w = v2_display_text_width(cnt, 1) + 2 +
                        v2_display_text_width(total, 1);
    const int hatch_y = 2 * y_sel - (y_cnt + 6) + rdy;
    const int phase = s.quick_edit ? (int)(now_ms() / V2_UI_HATCH_STEP_MS) : 0;
    s.hatch_x = (int16_t)x_text;
    s.hatch_y = (int16_t)hatch_y;
    s.hatch_w = (int16_t)hatch_w;
    quick_draw_hatch(x_text, hatch_y, hatch_w, 7, phase);

    quick_draw_label(x_text, name_y + rdy, 234, name, nscale, V2_WHITE);

    // value frame: outlined while browsing, inverted while editing or while
    // the command is running (WiFi / BLE active, press again to stop)
    // option switch: the value chip slides in from the key's direction
    int vdx = 0;
    const int val_el = (int)(now_ms() - s.quick_val_ms);
    if (s.quick_val_ms != 0 && val_el >= 0 && val_el < V2_UI_VAL_MS) {
        const int span = 26;
        vdx = s.quick_val_dir * (span - (span * val_el) / V2_UI_VAL_MS);
    }
    const bool inverted = s.quick_edit || quick_row_running(sel);
    quick_fill_round(vx - 5 + vdx, vy - 5 + rdy, vw + 10, vh, 5, V2_ORANGE);
    if (!inverted) {
        quick_fill_round(vx - 3 + vdx, vy - 3 + rdy, vw + 6, vh - 4, 4, V2_BG);
    }
    v2_display_text_clip(vx + vdx, vy + rdy, 238, val, vscale,
                         inverted ? V2_BG : V2_WHITE);

    if (rows > 1) {
        quick_draw_label_wb(x_text, y_next + rdy, 232, quick_label(next), 4, 2,
                            V2_G4);
    }
}

static void draw_quick(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_quick_elrs();
        return;
    }
    clear_page();
    // orange rule down the left edge: 6 px in, 4 px clear top and bottom,
    // 1 px wide
    v2_display_fill(6, 4, 1, LCD_V_RES - 8, V2_ORANGE);

    const int rows = s.quick_rows;
    if (rows <= 0) {
        s.hatch_w = 0;
        draw_toast();
        return;
    }
    // every page uses the carousel layout, single-row pages included
    // (01/01 counter, no neighbours) - VTX and Backpack are no exception
    draw_quick_carousel(rows);

    // section tag: orange, top-right corner, drawn last so the sliding rows
    // pass underneath it; pages 1 and 0 tag themselves power and link
    const char *tag = "RF MODE";
    if (s.quick_page == 1) {
        tag = "RF POWER";
    } else if (s.quick_page == 0) {
        tag = "RF LINK";
    } else if (s.quick_page == 3) {
        tag = "VTX";
    } else if (s.quick_page == 4) {
        tag = "WIFI/BLE";
    } else if (s.quick_page == 5) {
        tag = "BACKPACK";
    }
    // wide-body: 2 x 1 px glyph cells, the 01/05 counter proportions; a
    // second pass one row down thickens the strokes to 2 x 2 px
    const int tag_x = 236 - v2_display_text_width_stretch(tag, 2);
    v2_display_text_stretch(tag_x, 0, tag, 2, 1, V2_ORANGE);
    v2_display_text_stretch(tag_x, 1, tag, 2, 1, V2_ORANGE);
    // page tag, bottom-right corner in grey
    const int page_x = 236 - v2_display_text_width_stretch("<PAGE>", 2);
    v2_display_text_stretch(page_x, 127, "<PAGE>", 2, 1, V2_G4);
    v2_display_text_stretch(page_x, 128, "<PAGE>", 2, 1, V2_G4);
    draw_toast();
}


// The model page keeps the settings-page idiom: carousel column, counter,
// hatched block and corner tags. Its two rows are the model ID and the
// match switch, labelled ID and MATCH.
static const char *model_label(int row)
{
    return row == 0 ? "ID" : "MATCH";
}

static void model_row_value(int row, char *out, size_t len)
{
    if (row == 0) {
        snprintf(out, len, "%02u", (unsigned)s.model_sel);
    } else {
        snprintf(out, len, "%s", s.mm_opt ? "ON" : "OFF");
    }
}

static void draw_model(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_model_elrs();
        return;
    }
    clear_page();
    // orange rule down the left edge, as on the settings pages
    v2_display_fill(6, 4, 1, LCD_V_RES - 8, V2_ORANGE);

    const int rows = 2;
    const int sel = s.model_row == 0 ? 0 : 1;
    // only two rows: the unselected one sits on its own side of the list -
    // MATCH below a selected ID, ID above a selected MATCH, never both
    const int prev = sel - 1;
    const int next = sel + 1;

    const int x_text = 34;
    const int y_prev = 11;
    const int y_sel = 67;   // panel centre
    const int y_next = 110;

    const char *name = model_label(sel);
    char val[8];
    model_row_value(sel, val, sizeof(val));

    // label as large as possible, then the value, dropping each a step only
    // when the pair would not fit across
    static const int name_scales[3] = {4, 3, 2};
    int nscale = 2;
    int vscale = 2;
    int nw = 0;
    int vw = 0;
    bool fits = false;
    for (int i = 0; i < 3 && !fits; i++) {
        nscale = name_scales[i];
        nw = quick_label_width(name, nscale);
        for (vscale = 3; vscale >= 2; vscale--) {
            vw = v2_display_text_width(val, vscale);
            if (x_text + nw + 10 + vw + 10 <= 236) {
                fits = true;
                break;
            }
        }
    }
    if (!fits) {
        nscale = 2;
        vscale = 2;
        nw = v2_display_text_width(name, nscale);
        vw = v2_display_text_width(val, vscale);
    }
    const int name_y = y_sel - (7 * nscale) / 2;
    const int vx = x_text + nw + 10;
    const int vy = y_sel - (7 * vscale) / 2;
    const int vh = 7 * vscale + 10;

    // counter sits exactly halfway between the row above and the label
    const int y_cnt = (name_y + 21) / 2;

    // UP/DOWN switch: the whole column slides one step in the key's direction
    int rdy = 0;
    const int row_el = (int)(now_ms() - s.model_row_ms);
    if (s.model_row_ms != 0 && row_el >= 0 && row_el < V2_UI_VAL_MS &&
        s.model_row_from != (int8_t)s.model_row) {
        const int span = 40;
        const int d = (s.model_row > s.model_row_from) ? 1 : -1;
        rdy = d * (span - (span * row_el) / V2_UI_VAL_MS);
    }

    tri_left(16, y_sel + rdy, V2_RED);
    if (prev >= 0) {
        v2_display_fill(16, y_prev + 6 + rdy, 8, 2, V2_G4);
        quick_draw_label_wb(x_text, y_prev + rdy, 232, model_label(prev), 4, 2,
                            V2_G4);
    }

    char cnt[16];
    char total[16];
    snprintf(cnt, sizeof(cnt), "%02u", (unsigned)(sel + 1));
    snprintf(total, sizeof(total), "/%02u", (unsigned)rows);
    v2_display_text(x_text, y_cnt + rdy, cnt, 1, V2_RED);
    v2_display_text(x_text + v2_display_text_width(cnt, 1) + 2, y_cnt + rdy,
                    total, 1, V2_G4);

    // mirrored hatch block; the stripes flow while the row is being edited
    const int hatch_w = v2_display_text_width(cnt, 1) + 2 +
                        v2_display_text_width(total, 1);
    const int hatch_y = 2 * y_sel - (y_cnt + 6) + rdy;
    const int phase = s.model_edit ? (int)(now_ms() / V2_UI_HATCH_STEP_MS) : 0;
    s.hatch_x = (int16_t)x_text;
    s.hatch_y = (int16_t)hatch_y;
    s.hatch_w = (int16_t)hatch_w;
    quick_draw_hatch(x_text, hatch_y, hatch_w, 7, phase);

    quick_draw_label(x_text, name_y + rdy, 234, name, nscale, V2_WHITE);

    // value frame: outlined while browsing, inverted while being edited
    const bool inverted = s.model_edit;
    quick_fill_round(vx - 5, vy - 5 + rdy, vw + 10, vh, 5, V2_ORANGE);
    if (!inverted) {
        quick_fill_round(vx - 3, vy - 3 + rdy, vw + 6, vh - 4, 4, V2_BG);
    }
    v2_display_text_clip(vx, vy + rdy, 238, val, vscale,
                         inverted ? V2_BG : V2_WHITE);

    if (next < rows) {
        v2_display_fill(16, y_next + 6 + rdy, 8, 2, V2_G4);
        quick_draw_label_wb(x_text, y_next + rdy, 232, model_label(next), 4, 2,
                            V2_G4);
    }

    // corner tags, drawn last so the sliding rows pass underneath
    const int tag_x = 236 - v2_display_text_width_stretch("MODEL", 2);
    v2_display_text_stretch(tag_x, 0, "MODEL", 2, 1, V2_ORANGE);
    v2_display_text_stretch(tag_x, 1, "MODEL", 2, 1, V2_ORANGE);
    const int back_x = 236 - v2_display_text_width_stretch("<BACK>", 2);
    v2_display_text_stretch(back_x, 127, "<BACK>", 2, 1, V2_G4);
    v2_display_text_stretch(back_x, 128, "<BACK>", 2, 1, V2_G4);
}

// Command rows have no value: CENTER fires them straight away.
static bool quick_kind_command(uint8_t kind)
{
    switch (kind) {
    case QK_WIFION:
    case QK_WIFIRX:
    case QK_WIFIBP:
    case QK_WIFIVRX:
    case QK_BLE:
        return true;
    default:
        return false;
    }
}

static void quick_run_command(int row)
{
    const int i = s.quick_row_slot[row];
    if (s.quick_id[i] < 0) {
        toast("NOT AVAILABLE");
        return;
    }
    // CRSF commands are step machines: arg 0 (lcsIdle) does nothing, 4 is
    // lcsConfirmed and executes at once. While WiFi / BLE reports executing
    // (command_status), the same press sends lcsCancel: the module leaves
    // WiFi/BLE and reboots back to normal operation.
    const uint8_t kind = s.quick_row_kind[row];
    const bool stoppable = kind == QK_WIFION || kind == QK_BLE;
    uint8_t payload = 4;
    crsf_param_field_t f;
    if (stoppable &&
        crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)s.quick_id[i], &f) &&
        (f.command_status == 1 || f.command_status == 2)) {
        payload = 5;   // lcsCancel
    }
    if (crsf_driver_write_param(MODULE_ID, (uint8_t)s.quick_id[i], &payload, 1)) {
        if (payload == 4 && (kind == QK_WIFION || kind == QK_BLE)) {
            // long-running modes get their own locked status page
            enter_mode_page(kind == QK_WIFION, (uint8_t)s.quick_id[i]);
        }
        toast(payload == 5 ? "STOPPED" : "SENT");
    } else {
        toast("TX QUEUE FULL");
    }
}

static void quick_save(void)
{
    if (s.quick_sel < 0 || s.quick_sel >= (int8_t)s.quick_rows) {
        toast("NOT AVAILABLE");
        return;
    }
    const int i = s.quick_row_slot[s.quick_sel];
    crsf_param_field_t f;
    const bool have = s.quick_id[i] >= 0 &&
                      crsf_params_get_field_snapshot(MODULE_ID,
                                                     (uint8_t)s.quick_id[i], &f);
    const uint8_t type = have ? field_type(&f) : 0;
    if (!have ||
        (type != PARAM_FIELD_SELECT && type != PARAM_FIELD_UINT8) ||
        (type == PARAM_FIELD_SELECT && s.quick_cnt[i] == 0)) {
        toast("NOT AVAILABLE");
        return;
    }
    const uint8_t payload = s.quick_opt[i];
    if (crsf_driver_write_param(MODULE_ID, (uint8_t)s.quick_id[i], &payload, 1)) {
        crsf_params_apply_write(MODULE_ID, (uint8_t)s.quick_id[i], &payload, 1);
        if (s.quick_page == 3) {
            // VTX values only reach the VTX after the Send VTx command, so
            // confirm a change and push it in one go
            const int16_t send = find_param_by_name_type("SEND VTX",
                                                         PARAM_FIELD_COMMAND);
            if (send >= 0) {
                uint8_t go = 4;   // lcsConfirmed
                (void)crsf_driver_write_param(MODULE_ID, (uint8_t)send, &go, 1);
            }
            toast("SENT");
        } else {
            toast("SAVED");
        }
        schedule_param_refresh();
        if (s.quick_row_kind[s.quick_sel] == QK_BAND ||
            s.quick_row_kind[s.quick_sel] == QK_LINK) {
            // band re-filters Packet Rate; Link Mode is refused while an RX is
            // connected: reload promptly so the UI shows the real value
            s.reload_due_ms = now_ms() + 300;
        }
    } else {
        toast("TX QUEUE FULL");
    }
}

// ------------------------------------------------------------- binding page

static bool module_uid_supported(void)
{
    // The MSP-over-CRSF endpoint (UID read / bind phrase) landed in ELRS 4.1.
    return s.status.connected &&
           (s.status.fw_major > 4 ||
            (s.status.fw_major == 4 && s.status.fw_minor >= 1));
}

static int16_t find_command_by_name(const char *needle)
{
    const uint8_t count = crsf_params_get_count(MODULE_ID);
    for (uint8_t id = 1; id <= count && id < CRSF_PARAM_MAX; id++) {
        crsf_param_field_t f;
        if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
            continue;
        }
        if (field_type(&f) != PARAM_FIELD_COMMAND) {
            continue;
        }
        if (name_contains(f.name, needle)) {
            return (int16_t)id;
        }
    }
    return -1;
}

static void binding_bind(void)
{
    if (!crsf_params_is_loaded(MODULE_ID)) {
        if (!s.load_requested) {
            crsf_driver_trigger_param_load();
            s.load_requested = true;
        }
        toast("LOADING PARAMS");
        return;
    }
    const int16_t id = find_command_by_name("BIND");
    if (id < 0) {
        toast("NOT AVAILABLE");
        return;
    }
    // lcsClick: the Bind command's handler executes on any value below
    // lcsCancel, but 0 (lcsIdle) would be ignored
    const uint8_t start = 1;
    if (crsf_driver_write_param(MODULE_ID, (uint8_t)id, &start, 1)) {
        // invert the BIND button while the module runs its binding sequence
        s.bind_flash_until = now_ms() + 5000;
        toast("BINDING");
    } else {
        toast("TX QUEUE FULL");
    }
}

static void bind_box(int x, int y, int w, int h, bool selected, bool filled)
{
    // 2 px ring: orange when preselected, dim grey otherwise; filled = inverted
    quick_fill_round(x, y, w, h, 5, (selected || filled) ? V2_ORANGE : V2_G1);
    if (!filled) {
        quick_fill_round(x + 2, y + 2, w - 4, h - 4, 4, V2_BG);
    }
}

static void bind_word_line(int x, int y, int w, const char *t, int scale, v2_color_t c)
{
    v2_display_text(x + (w - v2_display_text_width(t, scale)) / 2, y, t, scale, c);
}

/*
 * Bind page in the ELRS idiom: UID (when the module exposes it) as an info
 * row, then one row per action. A running bind turns its value chip into the
 * same pulsing accent fill an edited chip uses, and shows RUNNING, so the
 * screen says the module is busy instead of leaving a still button behind.
 */
static void draw_binding_elrs(void)
{
    clear_page();
    const bool uid_ok = module_uid_supported();
    const int sel = uid_ok ? s.bind_sel : 1;
    const bool flashing = (int32_t)(now_ms() - s.bind_flash_until) < 0;

    char pos[8] = "";
    if (uid_ok) {
        snprintf(pos, sizeof(pos), "%d/2", sel == 0 ? 2 : 1);
    }
    elrs_header("Bind", pos, s.status.connected);

    int y = ELRS_ROW_TOP;
    if (uid_ok) {
        char hex[20];
        if (s.status.uid_valid) {
            snprintf(hex, sizeof(hex), "%02X%02X%02X%02X%02X%02X",
                     s.status.uid[0], s.status.uid[1], s.status.uid[2],
                     s.status.uid[3], s.status.uid[4], s.status.uid[5]);
        } else {
            strcpy(hex, "------------");
        }
        elrs_row(y, "UID", hex, false, false, 0);
        elrs_rule(y + ELRS_ROW_H - 1);
        y += ELRS_ROW_H;
    }

    elrs_row(y, "Bind", flashing ? "RUNNING" : "RUN", sel == 1, flashing, 0);
    if (uid_ok) {
        elrs_rule(y + ELRS_ROW_H - 1);
        elrs_row(y + ELRS_ROW_H, "Phrase", "SET", sel == 0, false, 0);
    }

    if (flashing) {
        elrs_hint("", "");
    } else if (uid_ok && sel == 0) {
        elrs_hint("HOLD < BACK", "OK SET");
    } else {
        elrs_hint("HOLD < BACK", "OK BIND");
    }
    draw_toast();
}

static void draw_binding(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_binding_elrs();
        return;
    }
    clear_page();
    const bool uid_ok = module_uid_supported();
    const int sel = uid_ok ? s.bind_sel : 1;

    if (uid_ok) {
        v2_display_text_center(4, "UID", 1, V2_ORANGE);
        char hex[20];
        if (s.status.uid_valid) {
            snprintf(hex, sizeof(hex), "%02X%02X%02X%02X%02X%02X",
                     s.status.uid[0], s.status.uid[1], s.status.uid[2],
                     s.status.uid[3], s.status.uid[4], s.status.uid[5]);
        } else {
            strcpy(hex, "------------");
        }
        bind_word_line(0, 14, LCD_H_RES, hex, 2, V2_WHITE);
    }

    // two equal-height frames filling the rest of the screen
    const int box_y = 36;
    const int box_h = LCD_V_RES - box_y - 5;
    const bool flashing = (int32_t)(now_ms() - s.bind_flash_until) < 0;

    if (uid_ok) {
        // grey borders first, then the orange selection ring on top; the ring
        // slides between the two boxes when the selection changes. BIND sits
        // on the left, SET BINDING PHRASE on the right.
        bind_box(6, box_y, 110, box_h, false, false);
        bind_box(124, box_y, 110, box_h, false, false);
        const int ring_to = (sel == 0) ? 124 : 6;
        int ring_x = ring_to;
        const uint32_t el = now_ms() - s.sel_anim_ms;
        if (s.sel_anim_ms != 0 && (int32_t)(el - V2_UI_SEL_MS) < 0) {
            const int ring_from = (s.sel_from == 0) ? 124 : 6;
            ring_x = ring_from + (ring_to - ring_from) * (int)el / V2_UI_SEL_MS;
        }
        bind_box(ring_x, box_y, 110, box_h, true, false);
        if (flashing) {
            bind_box(6, box_y, 110, box_h, false, true);
        }

        const v2_color_t pc = sel == 0 ? V2_WHITE : V2_G3;
        const int lh = 7 * 2;
        const int gap = 10;
        const int step = lh + gap;
        const int lines_h = 3 * lh + 2 * gap;
        const int ty = box_y + (box_h - lines_h) / 2;
        bind_word_line(124, ty, 110, "SET", 2, pc);
        bind_word_line(124, ty + step, 110, "BINDING", 2, pc);
        bind_word_line(124, ty + 2 * step, 110, "PHRASE", 2, pc);
        bind_word_line(6, box_y + (box_h - 7 * 3) / 2, 110, "BIND", 3,
                       flashing ? V2_BG : (sel == 1 ? V2_WHITE : V2_G3));
    } else {
        bind_box(65, box_y, 110, box_h, true, flashing);
        bind_word_line(65, box_y + (box_h - 7 * 3) / 2, 110, "BIND", 3,
                       flashing ? V2_BG : V2_WHITE);
    }
}

static const char *keypad_label(int i)
{
    static const char *const labels[12] = {
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "RTN", "0", "OK"
    };
    return labels[i];
}

/*
 * Binding phrase keypad in the ELRS idiom: six boxes for the phrase (the next
 * one breathes so the cursor is obvious) over a 3 x 4 grid of keys whose
 * selection uses the pulsing accent fill of an active chip.
 */
static void draw_keypad_elrs(void)
{
    clear_page();
    const uint32_t now = now_ms();
    char right[8];
    snprintf(right, sizeof(right), "%u/6", (unsigned)s.phrase_len);
    elrs_header("Phrase", right, false);

    const int sw = 30;
    const int gap = 6;
    const int x0 = (LCD_H_RES - (6 * sw + 5 * gap)) / 2;
    const int sy = 23;
    const int sh = 18;
    for (int k = 0; k < 6; k++) {
        const int x = x0 + k * (sw + gap);
        const bool filled = k < (int)s.phrase_len;
        const bool cursor = k == (int)s.phrase_len;
        if (cursor) {
            v2_display_fill(x, sy, sw, sh,
                            elrs_blend(V2_ORANGE, V2_BG,
                                       30 + elrs_tri(now, 1400, 30)));
        }
        v2_display_rect(x, sy, sw, sh, cursor ? V2_ORANGE : V2_G1);
        char t[2] = { filled ? s.phrase[k] : '-', 0 };
        const int tw = v2_display_text_width(t, 2);
        v2_display_text(x + (sw - tw) / 2, sy + (sh - 14) / 2, t, 2,
                        (filled || cursor) ? V2_ORANGE : V2_G3);
    }

    const int top = 47;
    const int kw = 74;
    const int kh = 16;
    const int kgap = 2;
    static const int colx[3] = { 4, 83, 162 };
    const int pulse = elrs_tri(now, 900, 108);
    for (int i = 0; i < 12; i++) {
        const int x = colx[i % 3];
        const int y = top + (i / 3) * (kh + kgap);
        const bool sel = (i == s.key_sel);
        const char *t = keypad_label(i);
        if (sel) {
            v2_display_fill(x, y, kw, kh,
                            elrs_blend(V2_ORANGE, V2_BG, 148 + pulse));
        } else {
            v2_display_rect(x, y, kw, kh, V2_G1);
        }
        const int tw = v2_display_text_width(t, 2);
        v2_display_text(x + (kw - tw) / 2, y + (kh - 14) / 2, t, 2,
                        sel ? V2_BG : V2_WHITE);
    }
    elrs_hint("HOLD < BACK", "OK TYPE");
    draw_toast();
}

static void draw_keypad(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_keypad_elrs();
        return;
    }
    clear_page();

    // six phrase slots on the top strip
    const int adv = 18;
    const int x0 = (LCD_H_RES - (6 * adv - 3)) / 2;
    for (int k = 0; k < 6; k++) {
        const bool filled = k < (int)s.phrase_len;
        const char t[2] = { filled ? s.phrase[k] : '-', 0 };
        v2_display_text(x0 + k * adv, 6, t, 3, filled ? V2_WHITE : V2_G2);
    }
    v2_display_hline(0, 31, LCD_H_RES, V2_G1);

    // 3 x 4 key grid
    const int top = 34;
    const int cw = LCD_H_RES / 3;
    const int ch = (LCD_V_RES - top) / 4;
    for (int c = 1; c < 3; c++) {
        v2_display_fill(c * cw, top, 2, 4 * ch, V2_G1);
    }
    for (int r = 1; r < 4; r++) {
        v2_display_fill(0, top + r * ch, LCD_H_RES, 2, V2_G1);
    }
    for (int i = 0; i < 12; i++) {
        const int cx = (i % 3) * cw;
        const int cy = top + (i / 3) * ch;
        const bool sel = (i == s.key_sel);
        if (sel) {
            quick_fill_round(cx + 2, cy + 2, cw - 4, ch - 4, 4, V2_ORANGE);
        }
        const char *t = keypad_label(i);
        const int sc = (i == 9 || i == 11) ? 2 : 3;
        const int tw = v2_display_text_width(t, sc);
        v2_display_text(cx + (cw - tw) / 2, cy + (ch - 7 * sc) / 2, t, sc,
                        sel ? V2_BG : V2_WHITE);
    }
}

static void keypad_press(void)
{
    if (s.key_sel == 9) {          // RTN, bottom-left
        if (s.phrase_len > 0) {
            s.phrase_len--;
            s.phrase[s.phrase_len] = 0;
        } else {
            // nothing to delete: RTN leaves the keypad
            scene_slide(SC_BINDING, 0, -1);
        }
        return;
    }
    if (s.key_sel == 11) {         // OK, bottom-right
        if (s.phrase_len == 0) {
            toast("ENTER PHRASE");
            return;
        }
        if (crsf_driver_set_bind_phrase(s.phrase, s.phrase_len)) {
            toast("PHRASE SENT");
        } else {
            toast("SEND FAILED");
        }
        scene_slide(SC_BINDING, 0, -1);
        return;
    }
    if (s.phrase_len < 6) {
        s.phrase[s.phrase_len++] =
            (s.key_sel == 10) ? '0' : (char)('1' + s.key_sel);
        s.phrase[s.phrase_len] = 0;
    }
}

/* What the value column of one parameter-menu row shows. */
static void menu_row_value(int row, char *out, size_t n)
{
    const uint8_t id = s.menu_ids[row];
    if (id == MENU_ID_RELOAD) {
        snprintf(out, n, "RELOAD");
        return;
    }
    if (id == MENU_ID_BACK) {
        snprintf(out, n, "< BACK");
        return;
    }
    if (id == MENU_ID_ALL) {
        snprintf(out, n, "ALL PARAMS");
        return;
    }
    crsf_param_field_t f;
    if (crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
        const uint8_t t = field_type(&f);
        if (t == PARAM_FIELD_FOLDER) {
            snprintf(out, n, "OPEN >");
        } else if (t == PARAM_FIELD_COMMAND) {
            snprintf(out, n, "RUN");
        } else if (t == PARAM_FIELD_STRING) {
            snprintf(out, n, "%.12s", f.string_value);
        } else {
            param_value_text(&f, out, n);
        }
    } else {
        out[0] = '\0';
    }
}

/* Parameter browser in the ELRS idiom: a window of rows around the selection,
 * with an ELRS header naming the folder instead of the classic carousel. */
static void draw_menu_elrs(void)
{
    clear_page();
    char right[24] = "";
    if (s.menu_n > 0) {
        snprintf(right, sizeof(right), "%d/%d", s.menu_sel + 1, s.menu_n);
    }
    char title[24] = "Menu";
    if (s.menu_n == 0) {
        elrs_header(title, right, s.status.connected);
        v2_display_text_center(50, s.params_loaded ? "NO PARAMETERS"
                                                   : "LOADING PARAMS",
                               2, s.params_loaded ? V2_G3 : V2_ORANGE);
        elrs_hint("", "OK RELOAD");
        draw_toast();
        return;
    }
    if (s.menu_dir == MENU_DIR_ALL) {
        snprintf(title, sizeof(title), "All params");
    } else if (s.menu_dir != 0) {
        crsf_param_field_t dirf;
        if (crsf_params_get_field_snapshot(MODULE_ID, s.menu_dir, &dirf)) {
            snprintf(title, sizeof(title), "%.13s", dirf.name);
        }
    }
    elrs_header(title, right, s.status.connected);

    const int visible = s.menu_n < 4 ? s.menu_n : 4;
    int first = s.menu_sel - 1;
    if (first < 0) first = 0;
    if (first + visible > s.menu_n) first = s.menu_n - visible;
    for (int i = 0; i < visible; i++) {
        const int row = first + i;
        const char *nm = s.menu_names[row];
        char label[16];
        if (strlen(nm) > 11) {
            snprintf(label, sizeof(label), "%.9s..", nm);
        } else {
            snprintf(label, sizeof(label), "%.11s", nm);
        }
        char value[24];
        menu_row_value(row, value, sizeof(value));
        const bool sel = row == s.menu_sel;
        const int y = ELRS_ROW_Y(i);
        elrs_row(y, label, value, sel, false, 0);
        if (i + 1 < visible) {
            elrs_rule(y + ELRS_ROW_H - 1);
        }
    }
    elrs_hint("LEFT BACK", "OK OPEN");
    draw_toast();
}

static void draw_menu(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_menu_elrs();
        return;
    }
    clear_page();
    draw_corner_brackets();
    dotted_vline(4, 8, 118, 2, 4, V2_G1);

    if (s.menu_n == 0) {
        v2_display_text_center(56, s.params_loaded ? "NO PARAMETERS" : "LOADING PARAMS",
                               2, s.params_loaded ? V2_G3 : V2_ORANGE);
        v2_display_text_center(120, "OK RELOAD", 1, V2_G2);
        draw_toast();
        return;
    }

    char now[40] = "";
    char cnt[12];
    char total[12];

    const int prev = (s.menu_sel - 1 + s.menu_n) % s.menu_n;
    const int next = (s.menu_sel + 1) % s.menu_n;

    if (s.menu_dir == MENU_DIR_ALL) {
        v2_display_text(26, 1, "ALL PARAMS", 1, V2_G3);
    } else if (s.menu_dir != 0) {
        crsf_param_field_t dirf;
        if (crsf_params_get_field_snapshot(MODULE_ID, s.menu_dir, &dirf)) {
            v2_display_text_clip(26, 1, 232, dirf.name, 1, V2_G3);
        }
    }

    v2_display_text_clip(26, 10, 232, s.menu_names[prev], 2, V2_G2);

    snprintf(cnt, sizeof(cnt), "%02d", s.menu_sel + 1);
    snprintf(total, sizeof(total), "/%02d", s.menu_n);
    v2_display_text(26, 28, cnt, 2, V2_RED);
    v2_display_text(26 + v2_display_text_width(cnt, 2) + 2, 28, total, 2, V2_G1);

    const int arrow_y = 56;
    v2_display_hline(8, arrow_y, 10, V2_WHITE);
    tri_left(18, arrow_y, V2_RED);
    int name_scale = 3;
    if (v2_display_text_width(s.menu_names[s.menu_sel], 3) > 200) {
        name_scale = 2;
    }
    v2_display_text_clip(34, name_scale == 3 ? 46 : 50, 234,
                         s.menu_names[s.menu_sel], name_scale, V2_WHITE);

    crsf_param_field_t f;
    if (s.menu_ids[s.menu_sel] == MENU_ID_RELOAD) {
        snprintf(now, sizeof(now), "NOW RELOAD");
    } else if (s.menu_ids[s.menu_sel] == MENU_ID_BACK) {
        snprintf(now, sizeof(now), "< BACK");
    } else if (crsf_params_get_field_snapshot(MODULE_ID, s.menu_ids[s.menu_sel], &f)) {
        if (field_type(&f) == PARAM_FIELD_FOLDER) {
            snprintf(now, sizeof(now), "ENTER >");
        } else {
            char val[32];
            param_value_text(&f, val, sizeof(val));
            snprintf(now, sizeof(now), "NOW %s", val);
        }
    }
    if (now[0]) {
        v2_display_text_clip(34, 78, 232, now, 2, V2_G3);
    } else if (s.menu_n <= 1) {
        v2_display_text(34, 78, "NO ITEMS IN FOLDER", 1, V2_ORANGE);
    }

    v2_display_text_clip(34, 102, 232, s.menu_names[next], 2, V2_G1);
}

static void format_edit_value(char *out, size_t n)
{
    const uint8_t type = field_type(&s.edit_field);
    if (type == PARAM_FIELD_SELECT) {
        char opt[40];
        if (select_option(s.edit_field.values, (int)s.edit_sel, opt, sizeof(opt))) {
            snprintf(out, n, "%s", opt);
        } else {
            snprintf(out, n, "%ld", (long)s.edit_sel);
        }
    } else if (type == PARAM_FIELD_FLOAT) {
        const int32_t raw = s.edit_raw;
        snprintf(out, n, "%.*f", s.edit_field.decimals,
                 (double)raw / (double)(s.edit_field.decimals == 1 ? 10 :
                                s.edit_field.decimals == 2 ? 100 :
                                s.edit_field.decimals == 3 ? 1000 : 1));
    } else if (type == PARAM_FIELD_INT8 || type == PARAM_FIELD_INT16 ||
               type == PARAM_FIELD_INT32) {
        snprintf(out, n, "%ld", (long)s.edit_raw);
    } else {
        snprintf(out, n, "%lu", (unsigned long)s.edit_raw);
    }
}

/*
 * Value editor in the ELRS idiom: the field name in the header, the value in a
 * pulsing accent frame (same "being edited" cue as the quick page's hero), the
 * neighbouring options dimmed around it and the scale with an accent pointer.
 */
static void draw_value_elrs(void)
{
    clear_page();
    const uint32_t now = now_ms();
    char title[24];
    snprintf(title, sizeof(title), "%.13s", s.edit_field.name);
    char right[24] = "";
    if (s.menu_n > 0) {
        snprintf(right, sizeof(right), "%d/%d", (int)(s.menu_sel + 1), (int)s.menu_n);
    }
    elrs_header(title, right, s.status.connected);

    char val[48];
    format_edit_value(val, sizeof(val));
    int scale = 4;
    if (v2_display_text_width(val, scale) > 210) {
        scale = 3;
    }
    const int hy = 23;
    const int hero_h = 7 * scale + 16;
    v2_display_fill(6, hy, LCD_H_RES - 12, hero_h, V2_BG);
    v2_display_rect(6, hy, LCD_H_RES - 12, hero_h,
                    elrs_blend(V2_ORANGE, V2_BG, 148 + elrs_tri(now, 900, 108)));
    const int tw = v2_display_text_width(val, scale);
    v2_display_text((LCD_H_RES - tw) / 2, hy + (hero_h - 7 * scale) / 2, val,
                    scale, V2_ORANGE);
    if (s.edit_field.unit[0]) {
        const int ux = (LCD_H_RES + tw) / 2 + 6;
        if (ux + v2_display_text_width(s.edit_field.unit, 1) <= 232) {
            v2_display_text(ux, hy + hero_h - 7 - 2, s.edit_field.unit, 1,
                            V2_G3);
        }
    }

    const uint8_t type = field_type(&s.edit_field);
    char left[32] = "";
    char right_txt[32] = "";
    int frac = 0;
    if (type == PARAM_FIELD_SELECT) {
        const int count = select_count(s.edit_field.values);
        if (count > 1) {
            select_option(s.edit_field.values,
                          (int)((s.edit_sel + count - 1) % count), left,
                          sizeof(left));
            select_option(s.edit_field.values,
                          (int)((s.edit_sel + 1) % count), right_txt,
                          sizeof(right_txt));
            frac = (int)s.edit_sel * 100 / (count - 1);
        }
    } else if (type == PARAM_FIELD_FLOAT) {
        snprintf(left, sizeof(left), "%.*f", s.edit_field.decimals,
                 (double)s.edit_field.float_min);
        snprintf(right_txt, sizeof(right_txt), "%.*f", s.edit_field.decimals,
                 (double)s.edit_field.float_max);
        if (s.edit_field.max > s.edit_field.min) {
            frac = (int)((int64_t)(s.edit_raw - s.edit_field.min) * 100 /
                         (s.edit_field.max - s.edit_field.min));
        }
    } else if (type != PARAM_FIELD_STRING && type != PARAM_FIELD_COMMAND) {
        snprintf(left, sizeof(left), "%ld", (long)s.edit_field.min);
        snprintf(right_txt, sizeof(right_txt), "%ld", (long)s.edit_field.max);
        if (s.edit_field.max > s.edit_field.min) {
            frac = (int)((int64_t)(s.edit_raw - s.edit_field.min) * 100 /
                         (s.edit_field.max - s.edit_field.min));
        }
    }

    const int ny = 70;
    if (left[0]) {
        v2_display_text_clip(8, ny, 104, left, 2, V2_G3);
    }
    if (right_txt[0]) {
        const int w = v2_display_text_width(right_txt, 2);
        int x = LCD_H_RES - 8 - w;
        if (x < 132) {
            x = 132;
        }
        v2_display_text_clip(x, ny, 234, right_txt, 2, V2_G3);
    }
    elrs_rule(90);

    const bool is_numeric = (type == PARAM_FIELD_UINT8 || type == PARAM_FIELD_INT8 ||
                             type == PARAM_FIELD_UINT16 || type == PARAM_FIELD_INT16 ||
                             type == PARAM_FIELD_UINT32 || type == PARAM_FIELD_INT32 ||
                             type == PARAM_FIELD_FLOAT);
    const bool has_scale = (type == PARAM_FIELD_SELECT) || is_numeric;
    if (has_scale) {
        if (frac < 0) frac = 0;
        if (frac > 100) frac = 100;
        int ofrac = s.edit_orig_frac;
        if (ofrac < 0) ofrac = 0;
        if (ofrac > 100) ofrac = 100;

        const int ty_bar = 113;
        const int head_y = 96;
        const int line_top = 100;
        const int tick_top = 104;
        const int count = (type == PARAM_FIELD_SELECT)
                              ? select_count(s.edit_field.values)
                              : 0;

        v2_display_fill(20, ty_bar, 200, 2, V2_G1);
        const int tick_h = ty_bar - tick_top;
        if (type == PARAM_FIELD_SELECT && count > 1) {
            for (int i = 0; i < count; i++) {
                const int x = 20 + (200 * i) / (count - 1);
                v2_display_fill(x - 1, tick_top, 2, tick_h, V2_G3);
            }
        } else {
            for (int i = 0; i <= 10; i++) {
                v2_display_fill(20 + 20 * i - 1, tick_top, 2, tick_h, V2_G3);
            }
        }

        int px;
        int ox;
        if (type == PARAM_FIELD_SELECT && count > 1) {
            px = 20 + (200 * (int)s.edit_sel) / (count - 1);
            ox = 20 + (200 * s.edit_orig_sel) / (count - 1);
        } else {
            px = 20 + 200 * frac / 100;
            ox = 20 + 200 * ofrac / 100;
        }
        /* where the module currently has the value */
        v2_display_fill(ox - 3, head_y, 6, 4, V2_WHITE);
        /* the accent pointer: line down to the track, triangle beneath */
        v2_display_fill(px - 2, line_top, 4, ty_bar - line_top, V2_ORANGE);
        for (int i = 0; i < 6; i++) {
            v2_display_fill(px - 2 - i, ty_bar + 2 + i, 4 + 2 * i, 1, V2_ORANGE);
        }
    } else if (type == PARAM_FIELD_COMMAND) {
        v2_display_text_center(100, "PRESS OK TO RUN", 1, V2_ORANGE);
    }

    elrs_hint("HOLD < BACK", "OK SAVE");
    draw_toast();
}

static void draw_value(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_value_elrs();
        return;
    }
    clear_page();
    v2_display_text_clip(6, 2, 196, s.edit_field.name, 2, V2_WHITE);

    char cnt_cur[12];
    char cnt_tot[12];
    snprintf(cnt_cur, sizeof(cnt_cur), "%d", (int)(s.menu_sel + 1));
    snprintf(cnt_tot, sizeof(cnt_tot), "/%d", (int)s.menu_n);
    v2_display_text_right(236, 2, cnt_tot, 2, V2_WHITE);
    v2_display_text_right(236 - v2_display_text_width(cnt_tot, 2) - 2, 2,
                          cnt_cur, 2, V2_RED);
    v2_display_hline(0, HDR_H - 1, LCD_H_RES, V2_G3);

    char val[48];
    format_edit_value(val, sizeof(val));
    int scale = 4;
    if (v2_display_text_width(val, 4) > 210) {
        scale = 3;
    }
    v2_display_text_center(34, val, scale, V2_WHITE);

    // Neighbour values clipped at the screen edges, like the reference.
    const uint8_t type = field_type(&s.edit_field);
    char left[32] = "";
    char right[32] = "";
    int frac = 0;
    if (type == PARAM_FIELD_SELECT) {
        const int count = select_count(s.edit_field.values);
        if (count > 1) {
            select_option(s.edit_field.values, (int)((s.edit_sel + count - 1) % count),
                          left, sizeof(left));
            select_option(s.edit_field.values, (int)((s.edit_sel + 1) % count),
                          right, sizeof(right));
            frac = (int)s.edit_sel;
            if (count > 1) {
                frac = frac * 100 / (count - 1);
            }
        }
    } else if (type == PARAM_FIELD_FLOAT) {
        snprintf(left, sizeof(left), "%.*f", s.edit_field.decimals, (double)s.edit_field.float_min);
        snprintf(right, sizeof(right), "%.*f", s.edit_field.decimals, (double)s.edit_field.float_max);
        if (s.edit_field.max > s.edit_field.min) {
            frac = (int)((int64_t)(s.edit_raw - s.edit_field.min) * 100 /
                         (s.edit_field.max - s.edit_field.min));
        }
    } else if (type != PARAM_FIELD_STRING && type != PARAM_FIELD_COMMAND) {
        snprintf(left, sizeof(left), "%ld", (long)s.edit_field.min);
        snprintf(right, sizeof(right), "%ld", (long)s.edit_field.max);
        if (s.edit_field.max > s.edit_field.min) {
            frac = (int)((int64_t)(s.edit_raw - s.edit_field.min) * 100 /
                         (s.edit_field.max - s.edit_field.min));
        }
    }

    if (left[0]) {
        const int w = v2_display_text_width(left, 2);
        v2_display_text(8 - w / 2, 52, left, 2, V2_G2);
    }
    if (right[0]) {
        const int w = v2_display_text_width(right, 2);
        v2_display_text(LCD_H_RES - 8 - w / 2, 52, right, 2, V2_G2);
    }

    const int vtop = 34;
    const int vbot = vtop + 7 * scale;

    if (s.edit_field.unit[0]) {
        const int vw = v2_display_text_width(val, scale);
        const int ux = (LCD_H_RES + vw) / 2 + 6;
        if (ux + v2_display_text_width(s.edit_field.unit, 1) <= 236) {
            v2_display_text(ux, vbot - 7, s.edit_field.unit, 1, V2_G3);
        }
    }

    const bool is_numeric = (type == PARAM_FIELD_UINT8 || type == PARAM_FIELD_INT8 ||
                             type == PARAM_FIELD_UINT16 || type == PARAM_FIELD_INT16 ||
                             type == PARAM_FIELD_UINT32 || type == PARAM_FIELD_INT32 ||
                             type == PARAM_FIELD_FLOAT);
    const bool has_scale = (type == PARAM_FIELD_SELECT) || is_numeric;

    if (has_scale) {
        if (frac < 0) frac = 0;
        if (frac > 100) frac = 100;
        int ofrac = s.edit_orig_frac;
        if (ofrac < 0) ofrac = 0;
        if (ofrac > 100) ofrac = 100;

        const int ty = 109;
        const int count = (type == PARAM_FIELD_SELECT) ? select_count(s.edit_field.values) : 0;
        const int head_y = 80;
        const int line_top = head_y + 5;      // red pointer top
        const int tick_top = line_top + 5;    // grey ticks 5 px shorter than the red line

        // Grey baseline, 2 px thick.
        v2_display_fill(0, ty, LCD_H_RES, 2, V2_G3);

        // Grey ticks: one per option, rising from the baseline and stopping
        // 2 px below the top of the red pointer.
        const int tick_h = (ty - 1) - tick_top + 1;
        if (type == PARAM_FIELD_SELECT && count > 1) {
            for (int i = 0; i < count; i++) {
                const int x = 20 + (200 * i) / (count - 1);
                v2_display_fill(x - 2, tick_top, 4, tick_h, V2_G3);
            }
        } else {
            for (int i = 0; i <= 10; i++) {
                const int x = 20 + 20 * i;
                v2_display_fill(x - 2, tick_top, 4, tick_h, V2_G3);
            }
        }

        int px;
        int ox;
        if (type == PARAM_FIELD_SELECT && count > 1) {
            px = 20 + (200 * (int)s.edit_sel) / (count - 1);
            ox = 20 + (200 * s.edit_orig_sel) / (count - 1);
        } else {
            px = 20 + 200 * frac / 100;
            ox = 20 + 200 * ofrac / 100;
        }

        // White square: value currently saved in the module.
        v2_display_fill(ox - 2, head_y, 4, 4, V2_WHITE);

        // Red pointer: 2 px taller than the grey ticks, triangle below.
        if (ty - 1 > line_top) {
            v2_display_fill(px - 2, line_top, 4, (ty - 1) - line_top, V2_RED);
        }
        for (int i = 0; i < 6; i++) {
            v2_display_fill(px - 2 - i, ty + 2 + i, 4 + 2 * i, 1, V2_RED);
        }
    } else if (type == PARAM_FIELD_COMMAND) {
        v2_display_text_center(86, "PRESS OK TO RUN", 1, V2_ORANGE);
    }

    v2_display_text(6, 126, "HOLD < BACK", 1, V2_WHITE);
    v2_display_text_right(234, 126, "OK SAVE", 1, V2_WHITE);
    draw_toast();
}

/* Bind-in-progress page in the ELRS idiom: header with the elapsed timer, a
 * breathing title and rings whose bright one travels outward. */
static void draw_bind_elrs(void)
{
    clear_page();
    const uint32_t now = now_ms();
    const uint32_t secs = (now - s.scene_ms) / 1000U;
    char t[16];
    snprintf(t, sizeof(t), "T+%02lu", (unsigned long)secs);
    elrs_header("Binding", t, true);

    v2_display_text(8, 42, "BINDING", 3,
                    elrs_blend(V2_ORANGE, V2_BG, 148 + elrs_tri(now, 900, 108)));
    const int cx = 180;
    const int cy = 74;
    const int ph = (int)((now / 140u) % 4u);
    for (int i = 0; i < 4; i++) {
        const int r = 8 + i * 12;
        const bool hot = ((ph + i) % 4) == 3;
        draw_circle(cx, cy, r, hot ? V2_ORANGE : V2_G1);
    }
    v2_display_fill(cx - 3, cy - 3, 7, 7, V2_ORANGE);

    v2_display_text(8, 86, "put the RX in", 1, V2_G3);
    v2_display_text(8, 98, "bind mode", 1, V2_G3);
    elrs_hint("OK HOME", "");
    draw_toast();
}

static void draw_bind(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_bind_elrs();
        return;
    }
    clear_page();
    v2_display_fill(8, 16, 6, 6, V2_RED);
    v2_display_text(8, 26, "BINDING", 3, V2_WHITE);

    char t[16];
    const uint32_t secs = (now_ms() - s.scene_ms) / 1000U;
    snprintf(t, sizeof(t), "T+%02lu", (unsigned long)secs);
    v2_display_text(8, 54, t, 2, V2_RED);

    const int cx = 180;
    const int cy = 68;
    draw_circle(cx, cy, 18, V2_G2);
    draw_circle(cx, cy, 32, V2_G2);
    draw_circle(cx, cy, 46, V2_G1);
    draw_circle(cx, cy, 60, V2_G1);
    draw_circle(cx, cy, 9, V2_WHITE);
    v2_display_fill(cx - 3, cy - 3, 7, 7, V2_RED);

    v2_display_text(8, 104, "put the RX in", 1, V2_G3);
    v2_display_text(8, 116, "bind mode", 1, V2_G3);
    draw_toast();
}

static uint8_t s_qr_temp[qrcodegen_BUFFER_LEN_FOR_VERSION(6)];
static uint8_t s_qr_code[qrcodegen_BUFFER_LEN_FOR_VERSION(6)];
static const char *s_qr_src;
static bool s_qr_ok;

// Encode once per payload; the module WiFi page and the OTA page use
// different texts, so the cache is keyed on the literal pointer.
static bool qr_prepare(const char *text)
{
    if (s_qr_src != text) {
        s_qr_ok = qrcodegen_encodeText(text, s_qr_temp, s_qr_code,
                                       qrcodegen_Ecc_LOW, 1, 6,
                                       qrcodegen_Mask_AUTO, true);
        s_qr_src = text;
    }
    return s_qr_ok;
}

// Draw the QR block in the left column and return its width, so the text
// column can be placed after it.
static int draw_qr_block(const char *text)
{
    const int qx = 6;
    const int qy = 16;
    int qw = 74;   // fallback layout width if the encoder fails
    if (qr_prepare(text)) {
        const int size = qrcodegen_getSize(s_qr_code);
        const int total = size + 4;   // 2-module quiet zone instead of 4
        int scale = 116 / total;      // as large as the left column allows
        if (scale < 2) {
            scale = 2;
        }
        qw = total * scale;
        v2_display_fill(qx, qy, qw, qw, V2_WHITE);
        for (int y = 0; y < size; y++) {
            for (int x = 0; x < size; x++) {
                if (qrcodegen_getModule(s_qr_code, x, y)) {
                    v2_display_fill(qx + (x + 2) * scale, qy + (y + 2) * scale,
                                    scale, scale, V2_BG);
                }
            }
        }
    } else {
        v2_display_text(qx + 4, 40, "QR FAILED", 2, V2_RED);
    }
    return qw;
}

/*
 * QR block in ELRS colours. The classic version paints the paper with V2_WHITE
 * and the modules with V2_BG; in the ELRS palette V2_WHITE is the dark ink, so
 * the code would come out inverted. Pick the lighter of the two for paper here,
 * so a phone camera always sees dark modules on a light field.
 */
static int elrs_draw_qr_block(const char *text, int qx, int qy, int max_px)
{
    int qw = max_px;
    if (qr_prepare(text)) {
        const int size = qrcodegen_getSize(s_qr_code);
        const int total = size + 4;
        int scale = max_px / total;
        if (scale < 2) {
            scale = 2;
        }
        qw = total * scale;
        const bool light_bg = elrs_luma(V2_BG) >= elrs_luma(V2_WHITE);
        const v2_color_t paper = light_bg ? V2_BG : V2_WHITE;
        const v2_color_t ink = light_bg ? V2_WHITE : V2_BG;
        v2_display_fill(qx, qy, qw, qw, paper);
        for (int y = 0; y < size; y++) {
            for (int x = 0; x < size; x++) {
                if (qrcodegen_getModule(s_qr_code, x, y)) {
                    v2_display_fill(qx + (x + 2) * scale, qy + (y + 2) * scale,
                                    scale, scale, ink);
                }
            }
        }
    } else {
        v2_display_text(qx + 2, qy + 24, "QR FAILED", 1, V2_RED);
    }
    return qw;
}

/* Module WiFi hotspot page in the ELRS idiom: QR on the left, the join details
 * as accent values on the right, OK STOP on the hint row. */
static void draw_wifi_elrs(void)
{
    clear_page();
    elrs_header("WiFi", "HOTSPOT", s.status.connected);

    const int qw = elrs_draw_qr_block("WIFI:T:WPA;S:ExpressLRS TX;P:expresslrs;;",
                                      6, 23, 90);
    const int tx = 6 + qw + 8;
    int ty = 21;
    v2_display_text(tx, ty, "SSID", 1, V2_G3);
    v2_display_text(tx, ty + 9, "ExpressLRS", 2, V2_ORANGE);
    v2_display_text(tx, ty + 23, "TX", 2, V2_ORANGE);
    v2_display_text(tx, ty + 41, "PASSWORD", 1, V2_G3);
    v2_display_text(tx, ty + 50, "expresslrs", 2, V2_ORANGE);
    v2_display_text(tx, ty + 68, "THEN OPEN", 1, V2_G3);
    v2_display_text_clip(tx, ty + 77, 234, OTA_WIFI_ADDR, 2, V2_ORANGE);

    elrs_hint("OK STOP", "SCAN TO JOIN");
    draw_toast();
}

static void draw_wifi(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_wifi_elrs();
        return;
    }
    clear_page();

    const int qx = 6;
    const int qw = draw_qr_block("WIFI:T:WPA;S:ExpressLRS TX;P:expresslrs;;");

    // right column: three label/value groups on one spacing grid - 3 px
    // between the lines of a group, 7 px between groups
    const int tx = qx + qw + 6;
    const int gap = 3;
    const int grp = 7;
    int ty = 14;
    v2_display_text(tx, ty, "SSID", 1, V2_G3);
    ty += 7 + gap;
    v2_display_text(tx, ty, "ExpressLRS", 2, V2_WHITE);
    ty += 14 + gap;
    v2_display_text(tx, ty, "TX", 2, V2_WHITE);
    ty += 14 + grp;
    v2_display_text(tx, ty, "PASSWORD", 1, V2_G3);
    ty += 7 + gap;
    v2_display_text(tx, ty, "expresslrs", 2, V2_WHITE);
    ty += 14 + grp;
    v2_display_text(tx, ty, "THEN OPEN", 1, V2_G3);
    ty += 7 + gap;
    v2_display_text(tx, ty, OTA_WIFI_ADDR, 2, V2_WHITE);
    v2_display_text(6, 127, "OK STOP", 1, V2_G2);
    draw_toast();
}

// Idle helper (no RF module): offer the helper's own firmware update
// hotspot. Same layout as the module WiFi page; the bottom line reports
// upload progress and the page is locked while an upload runs.
/* Helper OTA hotspot page in the ELRS idiom, same layout as the module WiFi
 * page; upload progress fills a slim accent bar over a dim track. */
static void draw_ota_wifi_elrs(void)
{
    clear_page();
    elrs_header("Update", "HOTSPOT", false);

    const int qw = elrs_draw_qr_block("WIFI:T:WPA;S:" OTA_WIFI_SSID
                                      ";P:" OTA_WIFI_PASSWORD ";;",
                                      6, 23, 90);
    const int tx = 6 + qw + 8;
    int ty = 21;
    v2_display_text(tx, ty, "SSID", 1, V2_G3);
    v2_display_text(tx, ty + 9, "ELRS", 2, V2_ORANGE);
    v2_display_text(tx, ty + 23, "HELPER", 2, V2_ORANGE);
    v2_display_text(tx, ty + 41, "PASSWORD", 1, V2_G3);
    v2_display_text_clip(tx, ty + 50, 234, OTA_WIFI_PASSWORD, 2, V2_ORANGE);
    v2_display_text(tx, ty + 68, "THEN OPEN", 1, V2_G3);
    v2_display_text_clip(tx, ty + 77, 234, OTA_WIFI_ADDR, 2, V2_ORANGE);

    if (ota_wifi_done()) {
        elrs_hint("UPDATE OK", "");
    } else if (ota_wifi_busy()) {
        char line[24];
        const int pct = ota_wifi_percent();
        if (pct >= 0) {
            snprintf(line, sizeof(line), "UPDATING %d%%", pct);
        } else {
            strcpy(line, "UPDATING");
        }
        elrs_hint(line, "");
        const int fill = pct >= 0 ? (228 * pct) / 100 : 0;
        v2_display_fill(6, 119, 228, 2, V2_G1);
        v2_display_fill(6, 119, fill, 2,
                        elrs_blend(V2_ORANGE, V2_G1,
                                   120 + elrs_tri(now_ms(), 700, 120)));
    } else {
        elrs_hint("OK CLOSE", "");
    }
    draw_toast();
}

static void draw_ota_wifi(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_ota_wifi_elrs();
        return;
    }
    clear_page();

    const int qx = 6;
    const int qw = draw_qr_block("WIFI:T:WPA;S:" OTA_WIFI_SSID
                                 ";P:" OTA_WIFI_PASSWORD ";;");

    const int tx = qx + qw + 6;
    const int gap = 3;
    const int grp = 7;
    int ty = 14;
    v2_display_text(tx, ty, "SSID", 1, V2_G3);
    ty += 7 + gap;
    v2_display_text(tx, ty, "ELRS", 2, V2_WHITE);
    ty += 14 + gap;
    v2_display_text(tx, ty, "HELPER", 2, V2_WHITE);
    ty += 14 + grp;
    v2_display_text(tx, ty, "PASSWORD", 1, V2_G3);
    ty += 7 + gap;
    v2_display_text(tx, ty, OTA_WIFI_PASSWORD, 2, V2_WHITE);
    ty += 14 + grp;
    v2_display_text(tx, ty, "THEN OPEN", 1, V2_G3);
    ty += 7 + gap;
    v2_display_text(tx, ty, OTA_WIFI_ADDR, 2, V2_WHITE);

    if (ota_wifi_done()) {
        v2_display_text(6, 127, "UPDATE OK", 1, V2_ORANGE);
    } else if (ota_wifi_busy()) {
        char line[24];
        const int pct = ota_wifi_percent();
        if (pct >= 0) {
            snprintf(line, sizeof(line), "UPDATING %d%%", pct);
        } else {
            snprintf(line, sizeof(line), "UPDATING");
        }
        v2_display_text(6, 127, line, 1, V2_ORANGE);
    } else {
        v2_display_text(6, 127, "OK CLOSE", 1, V2_G2);
    }
    draw_toast();
}

// Locked while BLE joystick is running: status + centred stick indicator.
// Gamepad icon: bottom-right corner, as large as the centred title leaves
// room for. The stick dot wanders between random targets; a grey tether ties
// it to the cross centre. While it glides, the UI loop repaints this square.
#define GAME_ICON_X 154
#define GAME_ICON_Y 49
#define GAME_ICON_BS 80
#define PAD_REACH 26     // stick travel from the cross centre, px

// LIVE banner: the word flanked by two flowing hatch blocks
#define LIVE_TX 43
#define LIVE_TY 96
#define LIVE_BLK_X 6    // flush with the OK STOP text
#define LIVE_BLK_Y 96
#define LIVE_BLK_W 33   // 4 px clear of the word on each side
#define LIVE_BLK_H 21   // same height as the LIVE glyphs
#define LIVE_BLK2_X 116 // right edge 148: 5 px clear of the icon frame

static void live_hatch(int phase)
{
    quick_draw_hatch(LIVE_BLK_X, LIVE_BLK_Y, LIVE_BLK_W, LIVE_BLK_H, phase);
    quick_draw_hatch(LIVE_BLK2_X, LIVE_BLK_Y, LIVE_BLK_W, LIVE_BLK_H, phase);
}

static void live_hatch_flush(void)
{
    for (int by = LIVE_BLK_Y; by < LIVE_BLK_Y + LIVE_BLK_H; by += 8) {
        const int h = (by + 8 <= LIVE_BLK_Y + LIVE_BLK_H)
                          ? 8
                          : LIVE_BLK_Y + LIVE_BLK_H - by;
        v2_display_flush_strip(LIVE_BLK_X, by, LIVE_BLK_W, h, 0);
        v2_display_flush_strip(LIVE_BLK2_X, by, LIVE_BLK_W, h, 0);
    }
}

static uint32_t pad_rand(void)
{
    s.pad_rng = s.pad_rng * 1664525u + 1013904223u;
    return s.pad_rng >> 16;
}

// Glide progress: smoothstep from the start offset to the target, so the
// dot eases out of one target and settles into the next instead of running
// at a constant speed.
static void pad_pos(uint32_t now, int *dx, int *dy)
{
    const uint32_t el = now - s.pad_t0;
    if (s.pad_dur == 0 || el >= s.pad_dur) {
        *dx = s.pad_x1;
        *dy = s.pad_y1;
        return;
    }
    const int t = (int)el;
    const int d = (int)s.pad_dur;
    const int num = t * t * (3 * d - 2 * t);   // 3t^2 - 2t^3, scaled by d^3
    const int den = d * d * d;
    const int f = (int)((int64_t)num * 1024 / den);   // 0..1024
    *dx = s.pad_x0 + ((int)s.pad_x1 - s.pad_x0) * f / 1024;
    *dy = s.pad_y0 + ((int)s.pad_y1 - s.pad_y0) * f / 1024;
}

// Pick the next wander target once the current glide and rest are over. Both
// the full draw and the strip refresh call this; the time checks keep it
// idempotent within a frame.
static void pad_tick(uint32_t now)
{
    const uint32_t el = now - s.pad_t0;
    if (s.pad_dur != 0 && el < s.pad_dur) {
        return;
    }
    if ((int32_t)(now - s.pad_next_ms) < 0) {
        return;
    }
    if (s.pad_rng == 0) {
        s.pad_rng = now | 1u;
    }
    s.pad_x0 = s.pad_x1;
    s.pad_y0 = s.pad_y1;
    int nx = 0;
    int ny = 0;
    for (int i = 0; i < 8; i++) {
        const int tx = (int)(pad_rand() % (2 * PAD_REACH + 1)) - PAD_REACH;
        const int ty = (int)(pad_rand() % (2 * PAD_REACH + 1)) - PAD_REACH;
        if (tx * tx + ty * ty <= PAD_REACH * PAD_REACH) {
            nx = tx;
            ny = ty;
            break;
        }
    }
    s.pad_x1 = (int8_t)nx;
    s.pad_y1 = (int8_t)ny;
    s.pad_t0 = now;
    s.pad_dur = (uint16_t)(220 + pad_rand() % 260);   // 220..479 ms glide
    s.pad_next_ms = now + s.pad_dur + pad_rand() % 120;
}

static void pad_line(int x0, int y0, int x1, int y1, v2_color_t c)
{
    const int dx = abs(x1 - x0);
    const int dy = -abs(y1 - y0);
    const int sx = x0 < x1 ? 1 : -1;
    const int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    while (1) {
        v2_display_fill(x0, y0, 2, 2, c);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        const int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

static void draw_gamepad_icon(uint32_t now)
{
    const int bx = GAME_ICON_X;
    const int by = GAME_ICON_Y;
    const int bs = GAME_ICON_BS;
    // the stick flow repaints only this square, so clear it first
    v2_display_fill(bx, by, bs, bs, V2_BG);
    quick_fill_round(bx, by, bs, bs, 12, V2_ORANGE);
    quick_fill_round(bx + 2, by + 2, bs - 4, bs - 4, 10, V2_PANEL);
    const int cx = bx + bs / 2;
    const int cy = by + bs / 2;
    dotted_hline(bx + 8, cy, bs - 16, 2, 3, V2_G3);
    dotted_hline(bx + 8, cy + 1, bs - 16, 2, 3, V2_G3);
    dotted_vline(cx, by + 8, bs - 16, 2, 3, V2_G3);
    dotted_vline(cx + 1, by + 8, bs - 16, 2, 3, V2_G3);

    pad_tick(now);
    int dx;
    int dy;
    pad_pos(now, &dx, &dy);
    // grey tether from the cross centre out to the stick dot
    pad_line(cx, cy, cx + dx, cy + dy, V2_G3);
    quick_fill_disc(cx + dx, cy + dy, 6, V2_ORANGE);
}

/* BLE gamepad page in the ELRS idiom. The gamepad icon rect and the two LIVE
 * hatch blocks keep their classic coordinates on purpose: the strip-flush fast
 * path in v2_ui_task repaints exactly those rectangles while the stick glides. */
static void draw_ble_status_elrs(void)
{
    clear_page();
    const uint32_t now = now_ms();
    elrs_header("Gamepad", "BLE", true);

    v2_display_text(6, 28, "BLUETOOTH", 1, V2_G3);
    v2_display_text(6, 39, "JOYSTICK", 2, V2_WHITE);

    draw_gamepad_icon(now);

    const int live_phase = (int)(now / V2_UI_HATCH_STEP_MS);
    live_hatch(live_phase);
    s.live_phase = live_phase;
    v2_display_text(LIVE_TX, LIVE_TY, "LIVE", 3,
                    elrs_blend(V2_ORANGE, V2_BG, 148 + elrs_tri(now, 900, 108)));

    elrs_hint("OK STOP", "");
    draw_toast();
}

static void draw_ble_status(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_ble_status_elrs();
        return;
    }
    clear_page();

    // title with a short orange dash either side, the group centred
    const int title_w = v2_display_text_width("GAMEPAD", 4);
    const int dash_w = 14;
    const int dash_gap = 8;
    const int gx = (LCD_H_RES - (title_w + 2 * (dash_w + dash_gap))) / 2;
    v2_display_fill(gx, 28, dash_w, 4, V2_ORANGE);
    v2_display_text(gx + dash_w + dash_gap, 16, "GAMEPAD", 4, V2_WHITE);
    v2_display_fill(gx + dash_w + dash_gap + title_w + dash_gap, 28, dash_w, 4,
                    V2_ORANGE);

    // subtitle on two lines in the normal font, flush left
    v2_display_text(24, 51, "BLUETOOTH", 2, V2_G3);
    v2_display_text(30, 75, "JOYSTICK", 2, V2_G3);

    draw_gamepad_icon(now_ms());

    // LIVE flanked by flowing hatch blocks
    const int live_phase = (int)(now_ms() / V2_UI_HATCH_STEP_MS);
    live_hatch(live_phase);
    s.live_phase = live_phase;
    v2_display_text(LIVE_TX, LIVE_TY, "LIVE", 3, V2_ORANGE);

    v2_display_text(6, 127, "OK STOP", 1, V2_G2);
    draw_toast();
}

// ------------------------------------------------------------- profiles

#define PROFILE_SLOTS 3
#define PROFILE_MAX_FIELDS 64
#define PROFILE_NAME_LEN 16
#define PROFILE_LABEL_LEN 20
#define PROFILE_DEVICE_LEN 24
#define P_OFF_TYPE (PROFILE_NAME_LEN + PROFILE_LABEL_LEN)
#define P_OFF_LEN (P_OFF_TYPE + 1)
#define P_OFF_VALUE (P_OFF_LEN + 1)
#define PROFILE_ENTRY_LEN (P_OFF_VALUE + 4)
#define PROFILE_VERSION 2
#define PROFILE_BTN_ANIM_MS 60   // Overwrite/Apply preselection slide

// Slots store parameter values by NAME (and, for selects, by option label)
// instead of by field id: CRSF ids are assigned per firmware build and shift
// whenever features are compiled in or out, so ids are not portable.
typedef struct __attribute__((packed)) {
    uint8_t version;
    uint8_t count;
    uint8_t model;      // model id at save time (informational only)
    uint8_t band;       // 1 = 2.4 GHz, 2 = 900 MHz, 0 = unknown
    uint8_t fw_major;
    uint8_t fw_minor;
    uint8_t fw_revision;
    uint8_t reserved;
    char device[PROFILE_DEVICE_LEN];
    uint8_t e[PROFILE_MAX_FIELDS][PROFILE_ENTRY_LEN];
} profile_blob_t;

static uint8_t s_prof_valid[PROFILE_SLOTS];
static uint8_t s_prof_model[PROFILE_SLOTS];
static char s_prof_dev[PROFILE_SLOTS][PROFILE_DEVICE_LEN];
static profile_blob_t s_prof_scratch;
static profile_blob_t s_apply_blob;
static bool s_apply_active;
static uint8_t s_apply_idx;
static uint8_t s_apply_ok;
static uint8_t s_apply_tries;
static uint32_t s_apply_next_ms;

static void profile_copy_str(char *dst, size_t cap, const char *src)
{
    if (cap == 0) {
        return;
    }
    size_t n = src ? strlen(src) : 0;
    if (n >= cap) {
        n = cap - 1;
    }
    if (n > 0) {
        memcpy(dst, src, n);
    }
    dst[n] = 0;
}

static void profile_nvs_key(uint8_t slot, char key[4])
{
    key[0] = 'p';
    key[1] = (char)('0' + slot);
    key[2] = 0;
}

static bool profile_read_slot(uint8_t slot, profile_blob_t *out)
{
    if (slot >= PROFILE_SLOTS) {
        return false;
    }
    nvs_handle_t h;
    if (nvs_open("profiles", NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    char key[4];
    profile_nvs_key(slot, key);
    size_t len = sizeof(*out);
    const esp_err_t err = nvs_get_blob(h, key, out, &len);
    nvs_close(h);
    return err == ESP_OK && len >= 8 && out->version == PROFILE_VERSION &&
           out->count <= PROFILE_MAX_FIELDS;
}

static bool profile_write_slot(uint8_t slot, const profile_blob_t *b)
{
    if (slot >= PROFILE_SLOTS) {
        return false;
    }
    nvs_handle_t h;
    if (nvs_open("profiles", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    char key[4];
    profile_nvs_key(slot, key);
    esp_err_t err = nvs_set_blob(h, key, b, sizeof(*b));
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err == ESP_OK;
}

static void profiles_refresh_meta(void)
{
    for (int i = 0; i < PROFILE_SLOTS; i++) {
        s_prof_valid[i] = 0;
        s_prof_model[i] = 0;
        s_prof_dev[i][0] = 0;
        if (profile_read_slot((uint8_t)i, &s_prof_scratch)) {
            s_prof_valid[i] = 1;
            s_prof_model[i] = s_prof_scratch.model;
            profile_copy_str(s_prof_dev[i], sizeof(s_prof_dev[i]),
                             s_prof_scratch.device);
        }
    }
}

static uint8_t profile_field_len(uint8_t type)
{
    switch (type) {
    case PARAM_FIELD_SELECT:
    case PARAM_FIELD_UINT8:
    case PARAM_FIELD_INT8:
        return 1;
    case PARAM_FIELD_UINT16:
    case PARAM_FIELD_INT16:
        return 2;
    case PARAM_FIELD_UINT32:
    case PARAM_FIELD_INT32:
        return 4;
    // FLOAT is skipped: the cache keeps a scaled integer while the wire
    // format is IEEE-754, so a raw copy would corrupt the value.
    default:
        return 0;
    }
}

// ---- name and option helpers

static void profile_norm(char *dst, size_t dst_len, const char *src)
{
    if (dst_len == 0) {
        return;
    }
    size_t o = 0;
    for (const char *p = src; p && *p && o + 1 < dst_len; p++) {
        char c = *p;
        if (c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 'a');
        }
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            dst[o++] = c;
        }
    }
    dst[o] = 0;
}

static bool profile_name_matches(const char *a, const char *b)
{
    char na[24];
    char nb[24];
    profile_norm(na, sizeof(na), a);
    profile_norm(nb, sizeof(nb), b);
    if (!na[0] || !nb[0]) {
        return false;
    }
    if (strcmp(na, nb) == 0) {
        return true;
    }
    const bool telem_a = strcmp(na, "telemratio") == 0 ||
                         strcmp(na, "telemetryratio") == 0;
    const bool telem_b = strcmp(nb, "telemratio") == 0 ||
                         strcmp(nb, "telemetryratio") == 0;
    if (telem_a && telem_b) {
        return true;
    }
    const bool ant_a = strcmp(na, "antennamode") == 0 ||
                       strcmp(na, "antmode") == 0;
    const bool ant_b = strcmp(nb, "antennamode") == 0 ||
                       strcmp(nb, "antmode") == 0;
    return ant_a && ant_b;
}

static uint8_t profile_band_token(const char *s)
{
    char n[32];
    profile_norm(n, sizeof(n), s);
    if (strstr(n, "24ghz") || strstr(n, "24g")) {
        return 1;
    }
    if (strstr(n, "900") || strstr(n, "915") || strstr(n, "868")) {
        return 2;
    }
    return 0;
}

static bool profile_select_label(const crsf_param_field_t *f, uint8_t index,
                                 char *out, size_t out_len)
{
    if (out_len == 0) {
        return false;
    }
    out[0] = 0;
    const char *p = f->values;
    if (!p || !p[0]) {
        return false;
    }
    for (uint8_t i = 0;; i++) {
        const char *sep = strchr(p, ';');
        size_t n = sep ? (size_t)(sep - p) : strlen(p);
        if (i == index) {
            if (n >= out_len) {
                n = out_len - 1;
            }
            if (n > 0) {
                memcpy(out, p, n);
            }
            out[n] = 0;
            return true;
        }
        if (!sep) {
            return false;
        }
        p = sep + 1;
    }
}

// Resolve an option label on the target device. Exact labels win; otherwise
// "250Hz" matches "250Hz 2.4GHz" (and vice versa) with the stored band used
// as a tie-breaker on dual-band option lists.
static int profile_label_index(const crsf_param_field_t *f, const char *label,
                               uint8_t prefer_band)
{
    if (!f || !label) {
        return -1;
    }
    char want[PROFILE_LABEL_LEN + 1];
    profile_norm(want, sizeof(want), label);
    if (!want[0]) {
        return -1;
    }

    const int count = select_count(f->values);
    int best = -1;
    int best_score = -1;
    char opt[PROFILE_LABEL_LEN + 1];
    for (int i = 0; i < count; i++) {
        if (!profile_select_label(f, (uint8_t)i, opt, sizeof(opt))) {
            break;
        }
        char norm[PROFILE_LABEL_LEN + 1];
        profile_norm(norm, sizeof(norm), opt);
        if (!norm[0]) {
            continue;
        }
        int score = -1;
        if (strcmp(norm, want) == 0) {
            score = 4;
        } else if (strlen(want) >= 2 && strstr(norm, want)) {
            score = 2;   // "250Hz" inside "250Hz 2.4GHz"
        } else if (strlen(norm) >= 2 && strncmp(want, norm, strlen(norm)) == 0) {
            score = 1;   // "250Hz 2.4GHz" starts with "250Hz"
        }
        if (score < 0) {
            continue;
        }
        if (prefer_band) {
            const uint8_t tok = profile_band_token(opt);
            if (tok == prefer_band) {
                score += 3;
            } else if (tok != 0) {
                score -= 1;
            }
        }
        if (score > best_score) {
            best_score = score;
            best = i;
        }
    }
    return best;
}

static int profile_option_contains(const crsf_param_field_t *f, const char *needle)
{
    const int count = select_count(f->values);
    char opt[PROFILE_LABEL_LEN + 1];
    for (int i = 0; i < count; i++) {
        if (!profile_select_label(f, (uint8_t)i, opt, sizeof(opt))) {
            break;
        }
        char norm[PROFILE_LABEL_LEN + 1];
        profile_norm(norm, sizeof(norm), opt);
        if (strstr(norm, needle)) {
            return i;
        }
    }
    return -1;
}

// Band of the source device: option labels first, then a packet-rate
// heuristic (2.4 GHz builds offer 500 Hz and faster, 900 MHz tops out at
// 200 Hz).
static uint8_t profile_rate_band(const crsf_param_field_t *f)
{
    char lbl[PROFILE_LABEL_LEN + 1];
    if (profile_select_label(f, (uint8_t)f->value, lbl, sizeof(lbl))) {
        const uint8_t tok = profile_band_token(lbl);
        if (tok) {
            return tok;
        }
    }
    if (strstr(f->values, "500") || strstr(f->values, "1000")) {
        return 1;
    }
    if (strstr(f->values, "200")) {
        return 2;
    }
    return 0;
}

static bool profile_collect(profile_blob_t *b)
{
    memset(b, 0, sizeof(*b));
    b->version = PROFILE_VERSION;
    b->model = (uint8_t)(crsf_driver_get_model_id() % 64);
    const crsf_status_t *st = crsf_driver_get_status();
    if (st) {
        profile_copy_str(b->device, sizeof(b->device), st->device_name);
        b->fw_major = st->fw_major;
        b->fw_minor = st->fw_minor;
        b->fw_revision = st->fw_revision;
    }
    b->band = profile_band_token(b->device);

    const uint8_t n = crsf_params_get_count(MODULE_ID);
    bool rate_seen = false;
    for (uint8_t id = 1; id <= n && id < CRSF_PARAM_MAX &&
                         b->count < PROFILE_MAX_FIELDS; id++) {
        crsf_param_field_t f;
        if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
            continue;
        }
        const uint8_t type = field_type(&f);
        const uint8_t len = profile_field_len(type);
        if (len == 0) {
            continue;
        }
        if (type == PARAM_FIELD_SELECT && select_count(f.values) <= 0) {
            continue;
        }

        char norm[24];
        profile_norm(norm, sizeof(norm), f.name);
        if (strcmp(norm, "modelmatch") == 0 || strcmp(norm, "modelid") == 0) {
            continue;   // device-local binding setting, not portable
        }
        if (!rate_seen && strcmp(norm, "packetrate") == 0) {
            rate_seen = true;
            const uint8_t rb = profile_rate_band(&f);
            if (rb) {
                b->band = rb;
            }
        }

        uint8_t *e = b->e[b->count];
        memset(e, 0, PROFILE_ENTRY_LEN);
        profile_copy_str((char *)e, PROFILE_NAME_LEN, f.name);
        if (type == PARAM_FIELD_SELECT) {
            profile_select_label(&f, (uint8_t)f.value,
                                 (char *)(e + PROFILE_NAME_LEN), PROFILE_LABEL_LEN);
        }
        e[P_OFF_TYPE] = type;
        e[P_OFF_LEN] = len;
        uint8_t *d = e + P_OFF_VALUE;
        const uint32_t v = f.value;
        if (len == 1) {
            d[0] = (uint8_t)v;
        } else if (len == 2) {
            d[0] = (uint8_t)(v >> 8);
            d[1] = (uint8_t)v;
        } else {
            d[0] = (uint8_t)(v >> 24);
            d[1] = (uint8_t)(v >> 16);
            d[2] = (uint8_t)(v >> 8);
            d[3] = (uint8_t)v;
        }
        b->count++;
    }
    return b->count > 0;
}

static bool profile_do_save(void)
{
    if (!crsf_params_is_loaded(MODULE_ID)) {
        toast("LOADING PARAMS");
        return false;
    }
    if (!profile_collect(&s_prof_scratch)) {
        toast("NO PARAMS");
        return false;
    }
    if (!profile_write_slot(s.profile_slot, &s_prof_scratch)) {
        toast("SAVE FAILED");
        return false;
    }
    profiles_refresh_meta();
    toast("SAVED");
    return true;
}

// Find the target field by name (never by id). For selects the option label
// must also resolve, which disambiguates same-named fields such as the VTX
// band (A/B/E/F/R) and an RF band (2.4G/900M).
static int profile_lookup_field(const char *name, uint8_t type, const char *label,
                                uint8_t band, crsf_param_field_t *out, int *sel_index)
{
    const uint8_t n = crsf_params_get_count(MODULE_ID);
    for (uint8_t id = 1; id <= n && id < CRSF_PARAM_MAX; id++) {
        crsf_param_field_t f;
        if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
            continue;
        }
        if (field_type(&f) != type) {
            continue;
        }
        if (!profile_name_matches(name, f.name)) {
            continue;
        }
        if (type == PARAM_FIELD_SELECT) {
            const int idx = profile_label_index(&f, label, band);
            if (idx < 0) {
                continue;
            }
            *out = f;
            if (sel_index) {
                *sel_index = idx;
            }
            return id;
        }
        *out = f;
        return id;
    }
    return -1;
}

static bool profile_value_in_range(uint8_t type, const uint8_t *v, uint8_t len,
                                   const crsf_param_field_t *f)
{
    if (f->max <= f->min) {
        return true;   // module did not give a usable range
    }
    const uint32_t be32 = ((uint32_t)v[0] << 24) | ((uint32_t)v[1] << 16) |
                          ((uint32_t)v[2] << 8) | v[3];
    int64_t x;
    switch (type) {
    case PARAM_FIELD_UINT8:
        x = v[0];
        break;
    case PARAM_FIELD_INT8:
        x = (int8_t)v[0];
        break;
    case PARAM_FIELD_UINT16:
        if (len < 2) {
            return false;
        }
        x = ((uint16_t)v[0] << 8) | v[1];
        break;
    case PARAM_FIELD_INT16:
        if (len < 2) {
            return false;
        }
        x = (int16_t)(((uint16_t)v[0] << 8) | v[1]);
        break;
    case PARAM_FIELD_UINT32:
        if (len < 4) {
            return false;
        }
        x = (int64_t)(uint32_t)be32;
        break;
    case PARAM_FIELD_INT32:
        if (len < 4) {
            return false;
        }
        x = (int32_t)be32;
        break;
    default:
        return true;
    }
    return x >= (int64_t)f->min && x <= (int64_t)f->max;
}

static bool profile_has_antenna_entry(const profile_blob_t *b)
{
    for (uint8_t i = 0; i < b->count; i++) {
        char norm[24];
        profile_norm(norm, sizeof(norm), (const char *)b->e[i]);
        if (strstr(norm, "antenna")) {
            return true;
        }
    }
    return false;
}

static bool profile_has_band_entry(const profile_blob_t *b)
{
    for (uint8_t i = 0; i < b->count; i++) {
        const uint8_t *e = b->e[i];
        char norm[24];
        profile_norm(norm, sizeof(norm), (const char *)e);
        if (strcmp(norm, "band") && strcmp(norm, "rfband") &&
            strcmp(norm, "radioband")) {
            continue;
        }
        if (profile_band_token((const char *)(e + PROFILE_NAME_LEN)) != 0) {
            return true;
        }
    }
    return false;
}

static void profile_queue_select(uint8_t id, uint8_t index)
{
    uint8_t v = index;
    if (crsf_driver_write_param(MODULE_ID, id, &v, 1)) {
        crsf_params_apply_write(MODULE_ID, id, &v, 1);
    }
}

// Fill in settings the source device did not have: a single-antenna source
// leaves the target's antenna mode at "Switch", and a single-band source
// keeps its band when the target exposes an RF band select.
static void profile_apply_defaults(const profile_blob_t *b)
{
    bool band_done = profile_has_band_entry(b);
    bool ant_done = profile_has_antenna_entry(b);
    const uint8_t n = crsf_params_get_count(MODULE_ID);
    for (uint8_t id = 1; id <= n && id < CRSF_PARAM_MAX; id++) {
        crsf_param_field_t f;
        if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
            continue;
        }
        if (field_type(&f) != PARAM_FIELD_SELECT) {
            continue;
        }
        char norm[24];
        profile_norm(norm, sizeof(norm), f.name);

        if (!ant_done && strstr(norm, "antenna")) {
            ant_done = true;
            const int idx = profile_option_contains(&f, "switch");
            if (idx >= 0 && (int)f.value != idx) {
                profile_queue_select(id, (uint8_t)idx);
            }
            continue;
        }
        if (!band_done && b->band != 0 &&
            (strcmp(norm, "band") == 0 || strcmp(norm, "rfband") == 0 ||
             strcmp(norm, "radioband") == 0)) {
            band_done = true;
            const int idx = profile_label_index(
                &f, b->band == 1 ? "2.4G" : "900M", b->band);
            if (idx < 0 || (int)f.value == idx) {
                continue;
            }
            char opt[PROFILE_LABEL_LEN + 1];
            if (profile_select_label(&f, (uint8_t)idx, opt, sizeof(opt)) &&
                profile_band_token(opt) == b->band) {
                profile_queue_select(id, (uint8_t)idx);
            }
        }
    }
}

static void profile_start_apply(void)
{
    s_apply_idx = 0;
    s_apply_ok = 0;
    s_apply_tries = 0;
    s_apply_active = true;
    s_apply_next_ms = now_ms();
    profile_apply_defaults(&s_apply_blob);
}

static void profile_apply_abort(const char *msg)
{
    s_apply_active = false;
    s_apply_tries = 0;
    toast(msg);
    scene_slide(SC_PROFILE, 1, -1);
}

// Paced restore: the CRSF write queue is only four deep, so one entry is
// queued every ~35 ms and the UI shows the progress.
static void profile_apply_step(uint32_t now)
{
    if (!s_apply_active) {
        return;
    }
    if (!time_due(now, s_apply_next_ms)) {
        return;
    }
    if (!crsf_params_is_loaded(MODULE_ID)) {
        profile_apply_abort("DISCONNECTED");
        return;
    }
    if (s_apply_idx >= s_apply_blob.count) {
        s_apply_active = false;
        toast("APPLIED");
        schedule_param_refresh();
        scene_slide(SC_PROFILE, 1, -1);
        return;
    }

    const uint8_t *e = s_apply_blob.e[s_apply_idx];
    const uint8_t type = e[P_OFF_TYPE];
    const uint8_t len = e[P_OFF_LEN];
    crsf_param_field_t f;
    int sel = -1;
    const int id = profile_lookup_field(
        (const char *)e, type,
        type == PARAM_FIELD_SELECT ? (const char *)(e + PROFILE_NAME_LEN) : NULL,
        s_apply_blob.band, &f, &sel);
    uint8_t payload[4] = {0};
    uint8_t out_len = 0;
    if (id >= 0) {
        if (type == PARAM_FIELD_SELECT) {
            payload[0] = (uint8_t)sel;
            out_len = 1;
        } else if (len >= 1 && len <= 4 &&
                   profile_value_in_range(type, e + P_OFF_VALUE, len, &f)) {
            memcpy(payload, e + P_OFF_VALUE, len);
            out_len = len;
        }
    }
    if (id < 0 || out_len == 0) {
        s_apply_idx++;
        s_apply_next_ms = now + 10;
        return;
    }
    if (!crsf_driver_write_param(MODULE_ID, (uint8_t)id, payload, out_len)) {
        // queue full: retry, but do not let one entry stall the whole apply
        if (++s_apply_tries > 50) {
            s_apply_tries = 0;
            s_apply_idx++;
        }
        s_apply_next_ms = now + 20;
        return;
    }
    s_apply_tries = 0;
    crsf_params_apply_write(MODULE_ID, (uint8_t)id, payload, out_len);
    s_apply_ok++;
    s_apply_idx++;
    s_apply_next_ms = now + 35;
}

static void profile_button_bg(int x, int y, int w, int h, v2_color_t ring)
{
    quick_fill_round(x, y, w, h, 7, ring);
    quick_fill_round(x + 2, y + 2, w - 4, h - 4, 5, V2_BG);
}

static void profile_button_label(int x, int y, int w, int h, const char *label,
                                 v2_color_t color)
{
    const int tw = v2_display_text_width(label, 2);
    v2_display_text(x + (w - tw) / 2, y + (h - 14) / 2, label, 2, color);
}

static void profile_button(int x, int y, int w, int h, bool sel, const char *label,
                           int scale)
{
    quick_fill_round(x, y, w, h, 7, sel ? V2_ORANGE : V2_G1);
    quick_fill_round(x + 2, y + 2, w - 4, h - 4, 5, V2_BG);
    const int tw = v2_display_text_width(label, scale);
    v2_display_text(x + (w - tw) / 2, y + (h - 7 * scale) / 2, label, scale,
                    sel ? V2_WHITE : V2_G3);
}

// Scale-1 label with a 1 px gap between glyphs: "PROFILE" then fits inside
// one 80 px wide column.
static void profile_label(int x, int y, const char *text, v2_color_t color)
{
    char one[2] = {0, 0};
    for (const char *p = text; *p != 0; p++) {
        one[0] = *p;
        v2_display_text(x, y, one, 1, color);
        x += 11;
    }
}

/*
 * Profiles overview in the ELRS idiom: one row per slot with its saved model in
 * the value chip, the selected row's chip sliding in on a change (the same
 * slide as the quick pages), and a hero card under the list with the selected
 * slot's source device or EMPTY.
 */
static void draw_profile_elrs(void)
{
    clear_page();
    const uint32_t now = now_ms();
    char pos[8];
    snprintf(pos, sizeof(pos), "%u/%u", (unsigned)(s.profile_sel + 1),
             (unsigned)PROFILE_SLOTS);
    elrs_header("Profiles", pos, s.status.connected);

    int vdx = 0;
    const int el = (int)(now - s.profile_sel_ms);
    if (s.profile_sel_ms != 0 && el >= 0 && el < V2_UI_VAL_MS) {
        const int span = 26;
        vdx = s.profile_sel_dir * (span - (span * el) / V2_UI_VAL_MS);
    }
    for (int i = 0; i < PROFILE_SLOTS; i++) {
        const bool sel = s.profile_sel == i;
        char label[12];
        snprintf(label, sizeof(label), "Slot %d", i + 1);
        char value[16];
        if (s_prof_valid[i]) {
            snprintf(value, sizeof(value), "M%02u SAVED",
                     (unsigned)s_prof_model[i]);
        } else {
            strcpy(value, "EMPTY");
        }
        const int y = ELRS_ROW_Y(i);
        elrs_row(y, label, value, sel, false, sel ? vdx : 0);
        if (i + 1 < PROFILE_SLOTS) {
            elrs_rule(y + ELRS_ROW_H - 1);
        }
    }

    const int sel = s.profile_sel;
    const int hy = 70;
    const int box_h = 46;
    v2_display_fill(6, hy, LCD_H_RES - 12, box_h, V2_BG);
    v2_display_rect(6, hy, LCD_H_RES - 12, box_h, V2_G1);
    v2_display_text(10, hy + 4, "PROFILE", 1, V2_G3);
    if (s_prof_valid[sel]) {
        const char *name = s_prof_dev[sel][0] ? s_prof_dev[sel] : "SAVED";
        v2_display_text_clip(10, hy + 16, LCD_H_RES - 8, name, 2, V2_ORANGE);
    } else {
        v2_display_text(10, hy + 14, "EMPTY", 4, V2_G2);
    }
    elrs_hint("DOWN BACK", "OK OPEN");
    draw_toast();
}

/* One profile slot: the saved identity as rows and the two actions as tiles
 * (OVERWRITE / APPLY), or EMPTY over a SAVE tile when the slot holds nothing. */
static void draw_profile_slot_elrs(void)
{
    clear_page();
    const bool valid = s_prof_valid[s.profile_slot] != 0;
    char title[16];
    snprintf(title, sizeof(title), "Slot %u", (unsigned)(s.profile_slot + 1));
    elrs_header(title, valid ? "SAVED" : "EMPTY", s.status.connected);

    if (valid) {
        const char *dev = s_prof_dev[s.profile_slot][0]
                              ? s_prof_dev[s.profile_slot]
                              : "--";
        elrs_row(ELRS_ROW_TOP, "Device", dev, false, false, 0);
        elrs_rule(ELRS_ROW_TOP + ELRS_ROW_H - 1);
        char model[12];
        snprintf(model, sizeof(model), "M%02u",
                 (unsigned)s_prof_model[s.profile_slot]);
        elrs_row(ELRS_ROW_Y(1), "Model", model, false, false, 0);

        const int by = 66;
        const int bh = 34;
        elrs_button(5, by, 114, bh, "OVERWRITE", 2, s.profile_btn == 0, false);
        elrs_button(121, by, 114, bh, "APPLY", 2, s.profile_btn == 1, false);
        elrs_hint("< BACK", "OK GO");
    } else {
        v2_display_fill(6, 34, LCD_H_RES - 12, 44, V2_BG);
        v2_display_rect(6, 34, LCD_H_RES - 12, 44, V2_G1);
        const int tw = v2_display_text_width("EMPTY", 4);
        v2_display_text((LCD_H_RES - tw) / 2, 34 + (44 - 28) / 2, "EMPTY", 4,
                        V2_G2);
        elrs_button(40, 86, 160, 32, "SAVE", 2, true, false);
        elrs_hint("< BACK", "OK SAVE");
    }
    draw_toast();
}

/* Confirmation page in the ELRS idiom: the action in the header, the question
 * as two centred lines over a CONFIRM tile; the running apply shows its count
 * and a progress bar. */
static void draw_profile_confirm_elrs(void)
{
    clear_page();
    elrs_header("Confirm", s.profile_confirm ? "APPLY" : "SAVE",
                s.status.connected);

    if (s_apply_active) {
        v2_display_text_center(32, "APPLYING", 3,
                               elrs_blend(V2_ORANGE, V2_BG,
                                          148 + elrs_tri(now_ms(), 900, 108)));
        char t[16];
        snprintf(t, sizeof(t), "%u/%u", (unsigned)s_apply_ok,
                 (unsigned)s_apply_blob.count);
        v2_display_text_center(62, t, 4, V2_WHITE);
        const int bar_w = 200;
        const int filled = s_apply_blob.count
                               ? (int)((uint32_t)s_apply_idx * bar_w /
                                       s_apply_blob.count)
                               : bar_w;
        v2_display_fill(20, 102, bar_w, 8, V2_G1);
        v2_display_fill(20, 102, filled, 8, V2_ORANGE);
        draw_toast();
        return;
    }

    if (s.profile_confirm == 0) {
        if (s_prof_valid[s.profile_slot]) {
            v2_display_text_center(30, "OVERWRITE", 3, V2_WHITE);
            v2_display_text_center(56, "THIS SLOT", 3, V2_WHITE);
        } else {
            v2_display_text_center(30, "SAVE TO", 3, V2_WHITE);
            v2_display_text_center(56, "THIS SLOT", 3, V2_WHITE);
        }
    } else {
        v2_display_text_center(30, "APPLY TO", 3, V2_WHITE);
        v2_display_text_center(56, "CURRENT MODEL", 3, V2_WHITE);
    }
    elrs_button(40, 90, 160, 30, "CONFIRM", 2, true, false);
    elrs_hint("< BACK", "OK GO");
    draw_toast();
}

static void draw_profile(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_profile_elrs();
        return;
    }
    clear_page();

    // three rounded cards with a 3 px gap; "PROFILE" is condensed to fit
    const int w = 78;
    const int gap = 3;
    const int h = LCD_V_RES - 8;
    const int y0 = 4;
    int dx = 0;
    const int sel_el = (int)(now_ms() - s.profile_sel_ms);
    if (s.profile_sel_ms != 0 && sel_el >= 0 && sel_el < V2_UI_VAL_MS) {
        const int span = 14;
        dx = s.profile_sel_dir * (span - (span * sel_el) / V2_UI_VAL_MS);
    }
    for (int i = 0; i < PROFILE_SLOTS; i++) {
        const int x = i * (w + gap) + dx;
        const bool sel = s.profile_sel == i;
        quick_fill_round(x, y0, w, h, 10, sel ? V2_ORANGE : V2_G2);
        quick_fill_round(x + 1, y0 + 1, w - 2, h - 2, 9,
                         sel ? V2_PANEL : V2_BG);

        profile_label(x + (w - 76) / 2, y0 + 18, "PROFILE", sel ? V2_WHITE : V2_G3);

        char t[8];
        snprintf(t, sizeof(t), "%d", i + 1);
        v2_display_text(x + (w - v2_display_text_width(t, 5)) / 2, y0 + 37, t, 5,
                        sel ? V2_ORANGE : V2_WHITE);

        if (s_prof_valid[i]) {
            snprintf(t, sizeof(t), "M%02u", (unsigned)s_prof_model[i]);
            v2_display_text(x + (w - v2_display_text_width(t, 2)) / 2, y0 + 81, t, 2,
                            V2_WHITE);
            v2_display_text(x + (w - v2_display_text_width("SAVED", 1)) / 2,
                            y0 + 101, "SAVED", 1, V2_G3);
        } else {
            v2_display_text(x + (w - v2_display_text_width("EMPTY", 1)) / 2,
                            y0 + 87, "EMPTY", 1, V2_G3);
        }
    }

    draw_toast();
}

static void draw_profile_slot(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_profile_slot_elrs();
        return;
    }
    clear_page();

    const bool valid = s_prof_valid[s.profile_slot] != 0;
    if (valid) {
        // source device name on the left, the saved model number on the right
        char num[8];
        snprintf(num, sizeof(num), "%u", (unsigned)s_prof_model[s.profile_slot]);
        const int num_w = v2_display_text_width(num, 4);
        v2_display_text_right(228, 8, num, 4, V2_ORANGE);
        if (s_prof_dev[s.profile_slot][0]) {
            const int name_max = 228 - num_w - 10;
            if (name_max > 20) {
                v2_display_text_clip(12, 15, name_max, s_prof_dev[s.profile_slot], 2,
                                     V2_WHITE);
            }
        }
        const int by0 = 48;
        const int by1 = 88;
        const int bh = 34;
        int ring_y = -1;
        const int bel = (int)(now_ms() - s.profile_btn_ms);
        if (s.profile_btn_ms != 0 && bel >= 0 && bel < PROFILE_BTN_ANIM_MS &&
            s.profile_btn_from != s.profile_btn) {
            const int y_from = s.profile_btn_from ? by1 : by0;
            const int y_to = s.profile_btn == 1 ? by1 : by0;
            ring_y = y_from + (y_to - y_from) * bel / PROFILE_BTN_ANIM_MS;
        }
        if (ring_y >= 0) {
            // neutral buttons, then one orange ring slides across them
            profile_button_bg(20, by0, 200, bh, V2_G1);
            profile_button_bg(20, by1, 200, bh, V2_G1);
            quick_fill_round(20, ring_y, 200, bh, 7, V2_ORANGE);
            quick_fill_round(22, ring_y + 2, 196, bh - 4, 5, V2_BG);
            profile_button_label(20, by0, 200, bh, "OVERWRITE",
                                 s.profile_btn == 0 ? V2_WHITE : V2_G3);
            profile_button_label(20, by1, 200, bh, "APPLY",
                                 s.profile_btn == 1 ? V2_WHITE : V2_G3);
        } else {
            profile_button(20, by0, 200, bh, s.profile_btn == 0, "OVERWRITE", 2);
            profile_button(20, by1, 200, bh, s.profile_btn == 1, "APPLY", 2);
        }
    } else {
        // larger and vertically centered together with the SAVE button
        v2_display_text_center(24, "EMPTY", 4, V2_WHITE);
        profile_button(20, 68, 200, 44, true, "SAVE", 3);
    }

    v2_display_text(6, 127, "< BACK", 1, V2_G2);
    draw_toast();
}

static void draw_profile_confirm(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_profile_confirm_elrs();
        return;
    }
    clear_page();

    if (s_apply_active) {
        v2_display_text_center(30, "APPLYING", 3, V2_ORANGE);
        char t[16];
        snprintf(t, sizeof(t), "%u/%u", (unsigned)s_apply_ok,
                 (unsigned)s_apply_blob.count);
        v2_display_text_center(62, t, 3, V2_WHITE);
        const int bar_w = 200;
        const int filled = s_apply_blob.count
                               ? (int)((uint32_t)s_apply_idx * bar_w / s_apply_blob.count)
                               : bar_w;
        v2_display_fill(20, 96, bar_w, 6, V2_G1);
        v2_display_fill(20, 96, filled, 6, V2_ORANGE);
        draw_toast();
        return;
    }

    // large two-line action label above a centered confirm button
    if (s.profile_confirm == 0) {
        if (s_prof_valid[s.profile_slot]) {
            v2_display_text_center(18, "OVERWRITE", 3, V2_WHITE);
            v2_display_text_center(45, "THIS SLOT", 3, V2_WHITE);
        } else {
            v2_display_text_center(18, "SAVE TO", 3, V2_WHITE);
            v2_display_text_center(45, "THIS SLOT", 3, V2_WHITE);
        }
    } else {
        v2_display_text_center(18, "APPLY TO", 3, V2_WHITE);
        v2_display_text_center(45, "CURRENT MODEL", 3, V2_WHITE);
    }

    profile_button(20, 82, 200, 34, true, "CONFIRM", 2);

    v2_display_text(6, 127, "< BACK", 1, V2_G2);
    draw_toast();
}

// ---------------------------------------------------------------- monitor

static void draw_mon_home(void)
{
    clear_page();
    const bool fresh = monitor_fresh();
    const bool rf = link_fresh();

    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        elrs_header(fresh ? "Sniffer" : "No Link", "RX ONLY", fresh);
    } else {
        draw_topbar(fresh ? "SNIFFER" : "NO LINK", V2_ORANGE, "RX ONLY", V2_ORANGE);
    }

    dotted_vline(112, 22, 84, 2, 4, V2_G1);
    v2_display_text(6, 24, "LQ", 2, V2_G3);
    const int lq = rf ? s.link.uplink_lq : 0;
    if (rf) {
        char num[8];
        snprintf(num, sizeof(num), "%d", lq);
        v2_display_text(2, 38, num, 6, V2_WHITE);
    } else {
        v2_display_text(2, 38, "---", 6, V2_G1);
    }
    seg_bar(4, 84, 104, 4, 16, rf ? lq * 16 / 100 : 0, V2_WHITE, V2_G1);

    char buf[24];
    if (rf) {
        snprintf(buf, sizeof(buf), "-%udBm", (unsigned)s.link.uplink_rssi1);
    } else {
        snprintf(buf, sizeof(buf), "NO SIGNAL");
    }
    v2_display_text(4, 92, buf, 2, V2_G3);

    v2_display_text(118, 25, "RADIO", 2, V2_G3);
    snprintf(buf, sizeof(buf), "%lu/s", (unsigned long)s.radio_fps);
    draw_value_right(234, 20, buf, 182);
    dotted_hline(118, 46, 118, 2, 4, V2_G1);

    v2_display_text(118, 51, "MOD", 2, V2_G3);
    snprintf(buf, sizeof(buf), "%lu/s", (unsigned long)s.module_fps);
    draw_value_right(234, 48, buf, 158);
    dotted_hline(118, 72, 118, 2, 4, V2_G1);

    v2_display_text(118, 77, "SNR", 2, V2_G3);
    if (rf) {
        snprintf(buf, sizeof(buf), "%d", s.link.uplink_snr);
    } else {
        snprintf(buf, sizeof(buf), "--");
    }
    draw_value_right(234, 72, buf, 158);

    v2_display_hline(0, 110, LCD_H_RES, V2_G1);
    if (rf && s.hist_count > 1) {
        draw_graph(4, 112, 226, 20, s.hist_lq, 0, 100, true, V2_ORANGE);
    } else {
        draw_noise(2, 112, 236, 20);
        v2_display_text_center(114, s.radio_fps == 0 ? "NO HANDSET" : "NO SIGNAL", 2, V2_RED);
    }
}

static void draw_mon_stats(void)
{
    clear_page();
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        elrs_header("Stats", "", monitor_fresh());
    } else {
        draw_topbar("STATS", V2_ORANGE, "", V2_G3);
    }

    char baud[10];
    fmt_baud(s.listen_baud, baud, sizeof(baud));

    char buf[64];
    snprintf(buf, sizeof(buf), "RADIO   %lu", (unsigned long)s.mon.radio_frames);
    v2_display_text(6, 24, buf, 1, V2_WHITE);
    snprintf(buf, sizeof(buf), "MODULE  %lu", (unsigned long)s.mon.module_frames);
    v2_display_text(6, 34, buf, 1, V2_WHITE);
    snprintf(buf, sizeof(buf), "CRC %lu  OTHER %lu",
             (unsigned long)s.mon.crc_errors, (unsigned long)s.mon.other_frames);
    v2_display_text(6, 44, buf, 1, s.mon.crc_errors ? V2_RED : V2_G3);
    snprintf(buf, sizeof(buf), "RATE %lu/%lu", (unsigned long)s.radio_fps,
             (unsigned long)s.module_fps);
    v2_display_text(6, 54, buf, 1, V2_WHITE);
    snprintf(buf, sizeof(buf), "RX BYTES %lu", (unsigned long)s.status.rx_total_bytes);
    v2_display_text(6, 64, buf, 1, V2_G3);
    snprintf(buf, sizeof(buf), "LISTEN %s", baud);
    v2_display_text(6, 74, buf, 1, V2_ORANGE);
    snprintf(buf, sizeof(buf), "BAUD %lu", (unsigned long)crsf_driver_get_current_baudrate());
    v2_display_text(6, 84, buf, 1, V2_G3);

    char a1[12], a2[12];
    fmt_age(s.mon.last_radio_tick, a1, sizeof(a1));
    fmt_age(s.mon.last_module_tick, a2, sizeof(a2));
    snprintf(buf, sizeof(buf), "LAST R %s M %s", a1, a2);
    v2_display_text(6, 94, buf, 1, V2_G3);

    v2_display_text(6, 110, "OK BAUD  UP/DN LEFT", 1, V2_G2);
}

static void draw_mon_channels(void)
{
    clear_page();
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        elrs_header("Channels", "", rc_fresh());
    } else {
        draw_topbar("CHANNELS", V2_ORANGE, "", V2_G3);
    }

    if (!rc_fresh()) {
        draw_noise(4, 30, 232, 80);
        v2_display_text_center(60, "NO RC FRAMES", 2, V2_G3);
        v2_display_text(6, 120, "UP/DN PAGE", 1, V2_G2);
        return;
    }

    const int base_y = 110;
    const int top_y = 40;
    for (int i = 0; i < 16; i++) {
        const int x = 6 + i * 14;
        int v = s.mon.channels[i];
        if (v < 172) v = 172;
        if (v > 1811) v = 1811;
        int h = (v - 172) * (base_y - top_y) / (1811 - 172);
        v2_display_fill(x, base_y - h, 9, h, V2_ORANGE);
        v2_display_hline(x, base_y, 9, V2_G2);
    }
    v2_display_text(6, 126, "UP/DN PAGE", 1, V2_G2);
}

static void draw_mon_raw(void)
{
    clear_page();
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        elrs_header("Raw", "", monitor_fresh());
    } else {
        draw_topbar("SNIFFER", V2_ORANGE, "", V2_G3);
    }

    if (!s.mon.total_frames) {
        v2_display_text_center(56, "NO FRAMES", 2, V2_G3);
        return;
    }

    char buf[64];
    const char *dir = s.mon.last_dest == MODULE_ID ? "RADIO>MOD" :
                      (s.mon.last_dest == RADIO_ID ? "MOD>RADIO" : "OTHER");
    snprintf(buf, sizeof(buf), "TYPE %02X  LEN %u", s.mon.last_type, s.mon.last_len);
    v2_display_text(6, 24, buf, 1, V2_WHITE);
    v2_display_text(6, 34, dir, 1, V2_G3);

    const int per_row = 6;
    for (int row = 0; row < 6; row++) {
        if (row * per_row >= s.mon.last_len) {
            break;
        }
        char line[64];
        int p = 0;
        for (int i = 0; i < per_row; i++) {
            const int idx = row * per_row + i;
            if (idx < s.mon.last_len) {
                p += snprintf(line + p, sizeof(line) - p, "%02X ", s.mon.last_frame[idx]);
            } else {
                p += snprintf(line + p, sizeof(line) - p, "   ");
            }
        }
        v2_display_text(6, 48 + row * 10, line, 1, V2_G3);
    }
    v2_display_text(6, 120, "UP/DN PAGE", 1, V2_G2);
}

static void draw_splash(void)
{
    v2_display_clear(V2_BG);
    v2_display_fill(8, 30, 6, 60, V2_ORANGE);
    v2_display_text(24, 26, "ELRS HELPER", 3, V2_WHITE);
    v2_display_text(24, 62, "HANDSET / SNIFFER", 1, V2_G3);
    v2_display_text(24, 78, s.monitor ? "SILENT MONITOR" : "MASTER MODE", 2,
                    s.monitor ? V2_ORANGE : V2_GREEN);
    v2_display_text(24, 108, "ST7789 240x135", 1, V2_G3);
    /* boot progress: fills over the splash's own lifetime, so the first thing
     * the screen does is move rather than sit on a still logo */
    const uint32_t now = now_ms();
    uint32_t elapsed = now - (s.splash_until - V2_UI_SPLASH_MS);
    if (elapsed > V2_UI_SPLASH_MS) {
        elapsed = V2_UI_SPLASH_MS;
    }
    const int fill = (int)((elapsed * 120u) / V2_UI_SPLASH_MS);
    v2_display_fill(24, 122, 120, 3, V2_G1);
    v2_display_fill(24, 122, fill, 3, V2_ORANGE);
    v2_display_flush();
}

static void draw_scene(void)
{
    paint_background();

    switch (s.scene) {
    case SC_SPLASH: draw_splash(); break;
    case SC_DASH: draw_dash(); break;
    case SC_LINK: draw_link(); break;
    case SC_SCOPE: draw_scope(); break;
    case SC_HOPS: draw_hops(); break;
    case SC_DEVICE: draw_device(); break;
    case SC_MODEL: draw_model(); break;
    case SC_QUICK: draw_quick(); break;
    case SC_BINDING: draw_binding(); break;
    case SC_KEYPAD: draw_keypad(); break;
    case SC_MENU: draw_menu(); break;
    case SC_VALUE: draw_value(); break;
    case SC_STREDIT: draw_stredit(); break;
    case SC_BIND: draw_bind(); break;
    case SC_WIFI: draw_wifi(); break;
    case SC_BLE: draw_ble_status(); break;
    case SC_OTA_WIFI: draw_ota_wifi(); break;
    case SC_PROFILE: draw_profile(); break;
    case SC_PROFILE_SLOT: draw_profile_slot(); break;
    case SC_PROFILE_CONFIRM: draw_profile_confirm(); break;
    case SC_MON_HOME: draw_mon_home(); break;
    case SC_MON_STATS: draw_mon_stats(); break;
    case SC_MON_CHANNELS: draw_mon_channels(); break;
    case SC_MON_RAW: draw_mon_raw(); break;
    case SC_MON_DEVICE: draw_device(); break;
    default: break;
    }
}

// ---------------------------------------------------------------- actions

static void go_home(void)
{
    s.scene = s.monitor ? SC_MON_HOME : SC_DEVICE;
    s.scene_ms = now_ms();
}

static void listen_baud_cycle(void)
{
    static const uint32_t table[] = {115200, 400000, 416000, 921600, 1870000, 3750000, 5250000};
    size_t idx = 0;
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if (table[i] == s.listen_baud) {
            idx = i;
            break;
        }
    }
    idx = (idx + 1) % (sizeof(table) / sizeof(table[0]));
    s.listen_baud = table[idx];
    halfduplex_uart_set_baudrate(s.listen_baud);
    char txt[24];
    char baud[10];
    fmt_baud(s.listen_baud, baud, sizeof(baud));
    snprintf(txt, sizeof(txt), "LISTEN %s", baud);
    toast(txt);
}

static void monitor_page_step(int dir)
{
    static const scene_t pages[] = {SC_MON_HOME, SC_MON_STATS, SC_MON_CHANNELS,
                                    SC_MON_RAW, SC_MON_DEVICE};
    int idx = 0;
    for (int i = 0; i < 5; i++) {
        if (pages[i] == s.scene) idx = i;
    }
    idx = (idx + dir + 5) % 5;
    s.scene = pages[idx];
    s.scene_ms = now_ms();
}

static void open_editor(void)
{
    if (s.menu_n == 0) {
        return;
    }
    crsf_param_field_t f;
    if (!crsf_params_get_field_snapshot(MODULE_ID, s.menu_ids[s.menu_sel], &f)) {
        return;
    }
    if (field_type(&f) == PARAM_FIELD_STRING) {
        toast("READ ONLY");
        return;
    }
    s.edit_id = s.menu_ids[s.menu_sel];
    s.edit_field = f;
    s.edit_raw = (int32_t)f.value;
    s.edit_sel = (int32_t)f.value;
    s.edit_orig_frac = 0;
    s.edit_orig_sel = (int)f.value;
    if (field_type(&f) == PARAM_FIELD_SELECT) {
        const int count = select_count(f.values);
        if (count > 1) {
            s.edit_orig_frac = (int)((uint32_t)f.value % (uint32_t)count) * 100 / (count - 1);
        }
    } else if (f.max > f.min) {
        s.edit_orig_frac = (int)((int64_t)((int32_t)f.value - f.min) * 100 /
                                 (f.max - f.min));
    }
    ESP_LOGI(TAG, "edit id=%u type=%u count=%d min=%ld max=%ld val=%ld",
             (unsigned)s.edit_id, (unsigned)field_type(&f),
             select_count(f.values), (long)f.min, (long)f.max, (long)f.value);
    s.scene = SC_VALUE;
    s.scene_ms = now_ms();
}

static void send_command(uint8_t field_id)
{
    // lcsConfirmed: execute instead of sending the idle step
    const uint8_t status = 4;
    if (crsf_driver_write_param(MODULE_ID, field_id, &status, 1)) {
        toast("COMMAND SENT");
        schedule_param_refresh();
    } else {
        toast("TX QUEUE FULL");
    }
}

static void adjust_edit(int dir)
{
    const uint8_t type = field_type(&s.edit_field);
    if (type == PARAM_FIELD_SELECT) {
        const int count = select_count(s.edit_field.values);
        if (count <= 0) {
            return;
        }
        s.edit_sel = (s.edit_sel + dir + count) % count;
        return;
    }

    if (type == PARAM_FIELD_FLOAT || type == PARAM_FIELD_UINT8 ||
        type == PARAM_FIELD_INT8 || type == PARAM_FIELD_UINT16 ||
        type == PARAM_FIELD_INT16 || type == PARAM_FIELD_UINT32 ||
        type == PARAM_FIELD_INT32) {
        int32_t step = s.edit_field.step;
        if (step <= 0) {
            step = 1;
        }
        int64_t v = (int64_t)s.edit_raw + (int64_t)dir * step;
        if (s.edit_field.max > s.edit_field.min) {
            if (v < s.edit_field.min) v = s.edit_field.min;
            if (v > s.edit_field.max) v = s.edit_field.max;
        }
        s.edit_raw = (int32_t)v;
    }
}

static void save_edit(void)
{
    uint8_t payload[8];
    size_t len = 0;
    const uint8_t type = field_type(&s.edit_field);

    switch (type) {
    case PARAM_FIELD_SELECT:
        payload[0] = (uint8_t)s.edit_sel;
        len = 1;
        break;
    case PARAM_FIELD_UINT8:
    case PARAM_FIELD_INT8:
        payload[0] = (uint8_t)s.edit_raw;
        len = 1;
        break;
    case PARAM_FIELD_UINT16:
    case PARAM_FIELD_INT16:
        payload[0] = (uint8_t)((uint16_t)s.edit_raw >> 8);
        payload[1] = (uint8_t)((uint16_t)s.edit_raw & 0xFF);
        len = 2;
        break;
    case PARAM_FIELD_UINT32:
    case PARAM_FIELD_INT32:
    case PARAM_FIELD_FLOAT: {
        const uint32_t raw = (uint32_t)s.edit_raw;
        payload[0] = (uint8_t)(raw >> 24);
        payload[1] = (uint8_t)(raw >> 16);
        payload[2] = (uint8_t)(raw >> 8);
        payload[3] = (uint8_t)raw;
        len = 4;
        break;
    }
    case PARAM_FIELD_COMMAND: {
        payload[0] = 4;   // lcsConfirmed, not the no-op idle step
        len = 1;
        break;
    }
    default:
        toast("NOT WRITABLE");
        return;
    }

    if (crsf_driver_write_param(MODULE_ID, s.edit_id, payload, len)) {
        crsf_params_apply_write(MODULE_ID, s.edit_id, payload, len);
        toast("SAVED");
        s.scene = SC_MENU;
        if (type == PARAM_FIELD_SELECT || type == PARAM_FIELD_COMMAND) {
            // A select can unhide other parameters (Backpack, VTX band...).
            schedule_param_refresh();
        }
    } else {
        toast("TX QUEUE FULL");
    }
}

static void menu_move(int dir)
{
    if (s.menu_n <= 0) {
        return;
    }
    s.menu_sel = (s.menu_sel + dir + s.menu_n) % s.menu_n;
    s.menu_top = s.menu_sel;
}

static const char s_charset[] =
    " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.";

static void open_string_editor(void)
{
    crsf_param_field_t f;
    if (!crsf_params_get_field_snapshot(MODULE_ID, s.menu_ids[s.menu_sel], &f)) {
        return;
    }
    s.edit_id = s.menu_ids[s.menu_sel];
    s.edit_field = f;
    size_t len = strlen(f.string_value);
    if (len >= sizeof(s.edit_str)) {
        len = sizeof(s.edit_str) - 1;
    }
    memcpy(s.edit_str, f.string_value, len);
    s.edit_str[len] = '\0';
    s.edit_max = f.string_max_len ? f.string_max_len : 32;
    if (s.edit_max > sizeof(s.edit_str) - 1) {
        s.edit_max = sizeof(s.edit_str) - 1;
    }
    if (s.edit_max > 56) {   // 0x2D frame limit: 6 + len <= 64
        s.edit_max = 56;
    }
    s.edit_pos = (uint8_t)len;
    s.scene = SC_STREDIT;
    s.scene_ms = now_ms();
}

static void string_char_step(int dir)
{
    const size_t len = strlen(s.edit_str);
    if (s.edit_pos > len) {
        s.edit_pos = (uint8_t)len;
    }
    const char cur = s.edit_pos < len ? s.edit_str[s.edit_pos] : ' ';
    const char *p = strchr(s_charset, cur);
    int idx = p ? (int)(p - s_charset) : 0;
    const int n = (int)strlen(s_charset);
    idx = (idx + dir + n) % n;
    const char c = s_charset[idx];

    if (s.edit_pos < len) {
        s.edit_str[s.edit_pos] = c;
    } else if (len < s.edit_max) {
        s.edit_str[len] = c;
        s.edit_str[len + 1] = '\0';
        s.edit_pos = (uint8_t)(len + 1);
    }
}

static void save_string(void)
{
    uint8_t payload[64];
    const size_t len = strlen(s.edit_str);
    memcpy(payload, s.edit_str, len);
    payload[len] = 0;

    if (crsf_driver_write_param(MODULE_ID, s.edit_id, payload, len + 1)) {
        crsf_params_apply_write(MODULE_ID, s.edit_id, payload, len + 1);
        toast("SAVED");
        s.scene = SC_MENU;
    } else {
        toast("TX QUEUE FULL");
    }
}

/* String editor in the ELRS idiom: header with name and length, a window of the
 * text with a breathing accent caret under the cursor, and the current
 * character large beside the key legend. */
static void draw_stredit_elrs(void)
{
    clear_page();
    const uint32_t now = now_ms();
    const size_t len = strlen(s.edit_str);
    char title[24];
    snprintf(title, sizeof(title), "%.13s", s.edit_field.name);
    char right[24];
    snprintf(right, sizeof(right), "%u/%u", (unsigned)len, (unsigned)s.edit_max);
    elrs_header(title, right, s.status.connected);

    uint8_t pos = s.edit_pos;
    if (pos > len) {
        pos = (uint8_t)len;
    }
    int start = 0;
    if (pos > 17) {
        start = pos - 17;
    }
    int x = 6;
    for (int k = 0; k < 18; k++) {
        const size_t i = (size_t)start + (size_t)k;
        if (i > len) {
            break;
        }
        const bool present = i < len;
        const bool caret = i == pos;
        if (caret) {
            v2_display_fill(x - 1, 42, 12, 3,
                            elrs_blend(V2_ORANGE, V2_BG,
                                       148 + elrs_tri(now, 900, 108)));
        }
        if (present) {
            char one[2] = { s.edit_str[i], 0 };
            v2_display_text(x, 26, one, 2, V2_WHITE);
        }
        x += 12;
    }

    v2_display_text(6, 58, "CHAR", 1, V2_G3);
    char cur[2] = { pos < len ? s.edit_str[pos] : ' ', 0 };
    v2_display_text(44, 54, cur, 4,
                    elrs_blend(V2_ORANGE, V2_BG,
                               148 + elrs_tri(now, 900, 108)));
    v2_display_text(6, 96, "LEFT/RIGHT MOVE", 1, V2_G3);
    v2_display_text(6, 108, "UP/DOWN CHANGE", 1, V2_G3);
    elrs_hint("HOLD < BACK", "OK SAVE");
    draw_toast();
}

static void draw_stredit(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_stredit_elrs();
        return;
    }
    clear_page();
    v2_display_text_clip(6, 2, 190, s.edit_field.name, 2, V2_WHITE);
    v2_display_text_right(236, 2, "STRING", 1, V2_G3);
    v2_display_hline(0, HDR_H - 1, LCD_H_RES, V2_G1);

    const size_t len = strlen(s.edit_str);
    uint8_t pos = s.edit_pos;
    if (pos > len) {
        pos = (uint8_t)len;
    }
    int start = 0;
    if (pos > 18) {
        start = pos - 18;
    }

    int x = 6;
    for (size_t i = (size_t)start; i <= len && i < (size_t)start + 20; i++) {
        char one[2] = { i < len ? s.edit_str[i] : ' ', 0 };
        v2_display_text(x, 30, one, 2, i < len ? V2_WHITE : V2_G2);
        if (i == pos) {
            v2_display_fill(x - 1, 46, 12, 2, V2_ORANGE);
        }
        x += 12;
    }

    v2_display_text(6, 56, "CHAR", 1, V2_G3);
    char cur[2] = { pos < len ? s.edit_str[pos] : ' ', 0 };
    v2_display_text(44, 52, cur, 2, V2_ORANGE);

    char buf[24];
    snprintf(buf, sizeof(buf), "%u/%u", (unsigned)len, (unsigned)s.edit_max);
    v2_display_text_right(236, 56, buf, 2, V2_G3);

    v2_display_text(6, 100, "LEFT/RIGHT MOVE", 1, V2_G3);
    v2_display_text(6, 112, "UP/DOWN CHANGE", 1, V2_G3);
    v2_display_text(6, 124, "OK SAVE   HOLD LEFT CANCEL", 1, V2_G2);
    draw_toast();
}

static void menu_go_up(void)
{
    if (s.menu_dir == 0) {
        go_home();
        return;
    }

    uint8_t restore_sel = 0;
    bool restore = false;
    if (s.menu_stack_n > 0) {
        s.menu_stack_n--;
        s.menu_dir = s.menu_stack_dir[s.menu_stack_n];
        restore_sel = s.menu_stack_sel[s.menu_stack_n];
        restore = true;
    } else if (s.menu_dir == MENU_DIR_ALL) {
        s.menu_dir = 0;
    } else {
        crsf_param_field_t f;
        if (crsf_params_get_field_snapshot(MODULE_ID, s.menu_dir, &f)) {
            s.menu_dir = f.parent;
        } else {
            s.menu_dir = 0;
        }
    }

    rebuild_menu();
    if (restore && restore_sel < s.menu_n) {
        s.menu_sel = restore_sel;
    }
}

static void menu_enter(void)
{
    if (s.menu_n == 0) {
        s.params_loaded = false;
        s.load_requested = true;
        crsf_driver_trigger_param_load();
        toast("RELOADING PARAMS");
        return;
    }

    const uint8_t id = s.menu_ids[s.menu_sel];
    if (id == MENU_ID_RELOAD) {
        s.menu_dir = 0;
        s.menu_stack_n = 0;
        s.params_loaded = false;
        s.load_requested = true;
        crsf_driver_trigger_param_load();
        toast("RELOADING PARAMS");
        return;
    }
    if (id == MENU_ID_BACK) {
        menu_go_up();
        return;
    }
    if (id == MENU_ID_ALL) {
        if (s.menu_stack_n < MENU_STACK_MAX) {
            s.menu_stack_dir[s.menu_stack_n] = s.menu_dir;
            s.menu_stack_sel[s.menu_stack_n] = (uint8_t)s.menu_sel;
            s.menu_stack_n++;
        }
        s.menu_dir = MENU_DIR_ALL;
        rebuild_menu();
        if (s.menu_n > 1) {
            s.menu_sel = 1;
        }
        return;
    }

    crsf_param_field_t f;
    if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
        return;
    }
    const uint8_t t = field_type(&f);
    if (t == PARAM_FIELD_FOLDER) {
        if (s.menu_stack_n < MENU_STACK_MAX) {
            s.menu_stack_dir[s.menu_stack_n] = s.menu_dir;
            s.menu_stack_sel[s.menu_stack_n] = (uint8_t)s.menu_sel;
            s.menu_stack_n++;
        }
        s.menu_dir = id;
        rebuild_menu();
        if (s.menu_n > 1) {
            s.menu_sel = 1;   // first actual item, not BACK
        }
        return;
    }
    if (t == PARAM_FIELD_COMMAND) {
        const bool is_bind = name_contains(f.name, "BIND");
        const bool is_wifi = name_contains(f.name, "WIFI");
        send_command(id);
        if (is_bind) {
            s.scene = SC_BIND;
            s.scene_ms = now_ms();
        } else if (is_wifi) {
            s.scene = SC_WIFI;
            s.scene_ms = now_ms();
        }
        return;
    }
    if (t == PARAM_FIELD_STRING) {
        open_string_editor();
        return;
    }
    open_editor();
}

// Open the helper's update hotspot and lock the screen on its QR page. The
// caller has already checked that no RF module is attached and the UI was
// idle; a failed start waits for the next idle window.
static void ota_scene_enter(uint32_t now)
{
    s.ota_return_scene = s.scene;
    if (s.ota_return_scene == SC_SPLASH || s.ota_return_scene == SC_OTA_WIFI) {
        s.ota_return_scene = SC_DEVICE;
    }
    if (!ota_wifi_start()) {
        toast("WIFI FAILED");
        s.last_input_ms = now;
        return;
    }
    s.ota_restart_ms = 0;
    scene_slide(SC_OTA_WIFI, 1, 1);
    s.last_input_ms = now;
}

static void ota_scene_leave(void)
{
    ota_wifi_stop();
    s.ota_restart_ms = 0;
    scene_t back = s.ota_return_scene;
    if (back == SC_OTA_WIFI || back == SC_SPLASH) {
        back = SC_DEVICE;
    }
    scene_slide(back, 1, -1);
    s.last_input_ms = now_ms();
}

static void handle_key(const v2_key_event_t *ev)
{
    const bool press = ev->evt == V2_KEY_EVT_PRESS;
    const bool repeat = ev->evt == V2_KEY_EVT_REPEAT;
    const bool longp = ev->evt == V2_KEY_EVT_LONG;

    s.last_input_ms = now_ms();

    if (s.scene == SC_OTA_WIFI) {
        // An upload owns the page: keys do nothing until it finishes. When
        // idle, CENTER closes the hotspot early.
        if (ota_wifi_busy() || s.ota_restart_ms != 0) {
            return;
        }
        if (ev->key == V2_KEY_CENTER && press) {
            ota_scene_leave();
        }
        return;
    }

    if (s.scene == SC_SPLASH) {
        if (press) {
            go_home();
        }
        return;
    }

    if (s.scene == SC_MODEL) {
        if (s.model_edit) {
            // editing: LEFT/RIGHT changes the value, OK applies; no
            // long-press return while a row is selected
            if ((ev->key == V2_KEY_LEFT || ev->key == V2_KEY_RIGHT) &&
                (press || repeat)) {
                if (s.model_row == 0) {
                    const int d = (ev->key == V2_KEY_RIGHT) ? 1 : -1;
                    s.model_sel = (uint8_t)((s.model_sel + d + 64) % 64);
                    s.model_val_ms = now_ms();
                } else if (press) {
                    s.mm_opt ^= 1;
                    s.model_val_ms = now_ms();
                }
            } else if (ev->key == V2_KEY_CENTER && press) {
                if (s.model_row == 0) {
                    if (!s.status.connected) {
                        toast("NO MODULE");
                    } else {
                        crsf_driver_send_model_id(s.model_sel);
                        toast("MODEL SENT");
                    }
                } else {
                    model_write_match(s.mm_opt);
                }
                s.model_edit = false;
            }
            return;
        }
        // browsing: UP/DOWN switch rows, a short LEFT or RIGHT goes back
        if (ev->key == V2_KEY_UP || ev->key == V2_KEY_DOWN) {
            if (press || repeat) {
                const uint8_t prev = s.model_row;
                s.model_row = (uint8_t)(s.model_row ^ 1);
                if (prev != s.model_row) {
                    s.model_row_from = (int8_t)prev;
                    s.model_row_ms = now_ms();
                }
            }
        } else if (ev->key == V2_KEY_CENTER && press) {
            s.model_edit = true;
        } else if ((ev->key == V2_KEY_LEFT || ev->key == V2_KEY_RIGHT) &&
                   press) {
            scene_ripple(SC_DEVICE, -1);
        }
        return;
    }

    if (s.scene == SC_QUICK) {
        if (s.quick_edit) {
            if (ev->key == V2_KEY_LEFT && longp) {
                s.quick_edit = false;
                scene_slide(SC_DEVICE, 1, -1);
                return;
            }
            if (ev->key == V2_KEY_LEFT || ev->key == V2_KEY_RIGHT) {
                const int i = s.quick_row_slot[s.quick_sel];
                if ((press || repeat) && s.quick_id[i] >= 0) {
                    crsf_param_field_t f;
                    if (crsf_params_get_field_snapshot(
                            MODULE_ID, (uint8_t)s.quick_id[i], &f)) {
                        const int d = (ev->key == V2_KEY_RIGHT) ? 1 : -1;
                        const uint8_t type = field_type(&f);
                        const uint8_t prev_opt = s.quick_opt[i];
                        if (type == PARAM_FIELD_SELECT && s.quick_cnt[i] > 0) {
                            s.quick_opt[i] = (uint8_t)select_step(
                                f.values, s.quick_opt[i], d, s.quick_cnt[i]);
                        } else if (type == PARAM_FIELD_UINT8) {
                            // wrap around, like the select rows do
                            const int lo = f.min;
                            const int hi = f.max;
                            const int range = hi >= lo ? hi - lo + 1 : 1;
                            const int v = lo + ((int)s.quick_opt[i] - lo + d +
                                                range) % range;
                            s.quick_opt[i] = (uint8_t)v;
                        }
                        if (s.quick_opt[i] != prev_opt) {
                            s.quick_val_dir = (int8_t)d;
                            s.quick_val_ms = now_ms();
                        }
                    }
                }
            } else if (ev->key == V2_KEY_CENTER && press) {
                quick_save();
                s.quick_edit = false;
            }
            return;
        }
        if ((ev->key == V2_KEY_LEFT || ev->key == V2_KEY_RIGHT) && press) {
            const int next = quick_page_step(s.quick_page,
                                             ev->key == V2_KEY_RIGHT ? 1 : -1);
            const int hdir = ev->key == V2_KEY_RIGHT ? 1 : -1;
            if (next < 0) {
                scene_slide(SC_DEVICE, 1, hdir);
            } else {
                quick_goto(next);
                slide_begin(1, hdir);
            }
            return;
        }
        if (ev->key == V2_KEY_UP || ev->key == V2_KEY_DOWN) {
            if ((press || repeat) && s.quick_rows > 0) {
                const int prev = s.quick_sel;
                const int d = (ev->key == V2_KEY_DOWN) ? 1 : -1;
                const int n = s.quick_rows;
                s.quick_sel = (int8_t)((s.quick_sel + d + n) % n);
                if (s.quick_sel != prev) {
                    s.quick_sel_from = (int8_t)prev;
                    s.quick_sel_ms = now_ms();
                    s.quick_row_dir = (int8_t)d;
                }
            }
        } else if (ev->key == V2_KEY_CENTER && press) {
            // refresh counts/values, then act on the selected row
            quick_find_params();
            if (s.quick_sel < 0 || s.quick_sel >= (int8_t)s.quick_rows) {
                return;
            }
            const uint8_t kind = s.quick_row_kind[s.quick_sel];
            const int i = s.quick_row_slot[s.quick_sel];
            if (quick_kind_command(kind)) {
                quick_run_command(s.quick_sel);
                return;
            }
            if (kind == QK_BVER) {
                return;   // Version is information only
            }
            crsf_param_field_t f;
            const bool have = s.quick_id[i] >= 0 &&
                              crsf_params_get_field_snapshot(
                                  MODULE_ID, (uint8_t)s.quick_id[i], &f);
            if (!have) {
                return;
            }
            const uint8_t type = field_type(&f);
            if (type == PARAM_FIELD_SELECT && s.quick_cnt[i] > 0) {
                s.quick_opt[i] = (uint8_t)((uint32_t)f.value % s.quick_cnt[i]);
                s.quick_edit = true;
            } else if (type == PARAM_FIELD_UINT8) {
                s.quick_opt[i] = (uint8_t)f.value;
                s.quick_edit = true;
            }
        }
        return;
    }

    if (s.scene == SC_STREDIT) {
        if (ev->key == V2_KEY_LEFT || ev->key == V2_KEY_RIGHT) {
            if (longp && ev->key == V2_KEY_LEFT) {
                s.scene = SC_MENU;
                return;
            }
            if (press || repeat) {
                if (ev->key == V2_KEY_LEFT) {
                    if (s.edit_pos > 0) {
                        s.edit_pos--;
                    }
                } else {
                    const size_t len = strlen(s.edit_str);
                    if (s.edit_pos < len && s.edit_pos < s.edit_max) {
                        s.edit_pos++;
                    }
                }
            }
        } else if (ev->key == V2_KEY_UP || ev->key == V2_KEY_DOWN) {
            if (press || repeat) {
                string_char_step(ev->key == V2_KEY_DOWN ? 1 : -1);
            }
        } else if (ev->key == V2_KEY_CENTER) {
            if (longp) {
                s.scene = SC_MENU;
            } else if (press) {
                save_string();
            }
        }
        return;
    }

    if (s.scene == SC_BINDING) {
        const bool uid_ok = module_uid_supported();
        const int sel = uid_ok ? s.bind_sel : 1;
        if (ev->key == V2_KEY_UP && press) {
            scene_slide(SC_DEVICE, 0, -1);
            return;
        }
        if (ev->key == V2_KEY_LEFT && longp) {
            scene_slide(SC_DEVICE, 1, -1);
            return;
        }
        if ((ev->key == V2_KEY_LEFT || ev->key == V2_KEY_RIGHT) && (press || repeat)) {
            if (uid_ok) {
                const bool fwd = ev->key == V2_KEY_RIGHT;
                const uint8_t next =
                    (uint8_t)((s.bind_sel + (fwd ? 1 : -1) + 2) % 2);
                if (next != s.bind_sel) {
                    s.sel_from = (int8_t)s.bind_sel;
                    s.sel_anim_ms = now_ms();
                }
                s.bind_sel = next;
            }
        } else if (ev->key == V2_KEY_CENTER && press) {
            if (sel == 0) {
                s.phrase_len = 0;
                memset(s.phrase, 0, sizeof(s.phrase));
                s.key_sel = 10;
                scene_slide(SC_KEYPAD, 0, 1);
            } else {
                binding_bind();
            }
        }
        return;
    }

    if (s.scene == SC_KEYPAD) {
        if (ev->key == V2_KEY_LEFT && longp) {
            scene_slide(SC_BINDING, 1, -1);
            return;
        }
        if (ev->key == V2_KEY_UP || ev->key == V2_KEY_DOWN ||
            ev->key == V2_KEY_LEFT || ev->key == V2_KEY_RIGHT) {
            if (press || repeat) {
                const int row = s.key_sel / 3;
                const int col = s.key_sel % 3;
                int r = row;
                int c = col;
                if (ev->key == V2_KEY_UP) {
                    r = (row + 3) % 4;
                } else if (ev->key == V2_KEY_DOWN) {
                    r = (row + 1) % 4;
                } else if (ev->key == V2_KEY_LEFT) {
                    c = (col + 2) % 3;
                } else {
                    c = (col + 1) % 3;
                }
                s.key_sel = (uint8_t)(r * 3 + c);
            }
        } else if (ev->key == V2_KEY_CENTER && press) {
            keypad_press();
        }
        return;
    }

    if (s.scene == SC_BIND) {
        if (press && (ev->key == V2_KEY_LEFT || ev->key == V2_KEY_CENTER)) {
            go_home();
        }
        return;
    }

    if (s.scene == SC_WIFI || s.scene == SC_BLE) {
        // locked while the mode runs; only CENTER (stop) does anything
        if (ev->key == V2_KEY_CENTER && press) {
            stop_mode();
        }
        return;
    }

    if (s.scene == SC_PROFILE) {
        if (ev->key == V2_KEY_LEFT || ev->key == V2_KEY_RIGHT) {
            if (press || repeat) {
                const int d = (ev->key == V2_KEY_RIGHT) ? 1 : -1;
                const uint8_t prev = s.profile_sel;
                s.profile_sel = (uint8_t)((s.profile_sel + d + PROFILE_SLOTS) %
                                          PROFILE_SLOTS);
                if (s.profile_sel != prev) {
                    s.profile_sel_dir = (int8_t)d;
                    s.profile_sel_ms = now_ms();
                }
            }
        } else if (ev->key == V2_KEY_CENTER && press) {
            s.profile_slot = s.profile_sel;
            s.profile_btn = 0;
            s.profile_btn_ms = 0;
            profiles_refresh_meta();
            scene_slide(SC_PROFILE_SLOT, 1, 1);
        } else if (ev->key == V2_KEY_DOWN) {
            if (press) {
                scene_slide(SC_DEVICE, 0, 1);
            }
        }
        return;
    }

    if (s.scene == SC_PROFILE_SLOT) {
        const bool valid = s_prof_valid[s.profile_slot] != 0;
        if (ev->key == V2_KEY_UP || ev->key == V2_KEY_DOWN) {
            if (valid && press) {
                s.profile_btn_from = s.profile_btn;
                s.profile_btn ^= 1;
                s.profile_btn_ms = now_ms();
            }
        } else if (ev->key == V2_KEY_LEFT && (press || longp)) {
            scene_slide(SC_PROFILE, 1, -1);
        } else if (ev->key == V2_KEY_CENTER && press) {
            s.profile_confirm = (valid && s.profile_btn == 1) ? 1 : 0;
            scene_slide(SC_PROFILE_CONFIRM, 1, 1);
        }
        return;
    }

    if (s.scene == SC_PROFILE_CONFIRM) {
        if (s_apply_active) {
            return;
        }
        if (ev->key == V2_KEY_CENTER && press) {
            if (s.profile_confirm == 0) {
                if (profile_do_save()) {
                    scene_slide(SC_PROFILE_SLOT, 1, -1);
                }
            } else {
                if (!profile_read_slot(s.profile_slot, &s_apply_blob)) {
                    toast("SLOT EMPTY");
                    scene_slide(SC_PROFILE_SLOT, 1, -1);
                } else if (!crsf_params_is_loaded(MODULE_ID)) {
                    toast("LOADING PARAMS");
                } else {
                    profile_start_apply();
                }
            }
        } else if (ev->key == V2_KEY_LEFT && press) {
            scene_slide(SC_PROFILE_SLOT, 1, -1);
        }
        return;
    }

    if (s.scene == SC_VALUE) {
        if (ev->key == V2_KEY_LEFT || ev->key == V2_KEY_RIGHT) {
            if (longp && ev->key == V2_KEY_LEFT) {
                s.scene = SC_MENU;
                return;
            }
            if (press || repeat) {
                adjust_edit(ev->key == V2_KEY_RIGHT ? 1 : -1);
            }
        } else if (ev->key == V2_KEY_CENTER) {
            if (longp) {
                s.scene = SC_MENU;
            } else if (press) {
                save_edit();
            }
        }
        return;
    }

    if (s.scene == SC_MENU) {
        if (ev->key == V2_KEY_UP || ev->key == V2_KEY_DOWN) {
            if (press || repeat) {
                menu_move(ev->key == V2_KEY_DOWN ? 1 : -1);
            }
        } else if (ev->key == V2_KEY_CENTER) {
            if (longp) {
                go_home();
            } else if (press) {
                menu_enter();
            }
        } else if (ev->key == V2_KEY_LEFT && press) {
            menu_go_up();
        }
        return;
    }

    if (s.monitor) {
        if (s.scene == SC_MON_STATS && ev->key == V2_KEY_CENTER && press) {
            listen_baud_cycle();
            return;
        }
        if (ev->key == V2_KEY_UP || ev->key == V2_KEY_DOWN) {
            if (press || repeat) {
                monitor_page_step(ev->key == V2_KEY_DOWN ? 1 : -1);
            }
        } else if (ev->key == V2_KEY_LEFT && press) {
            go_home();
        }
        return;
    }

    if (ev->key == V2_KEY_LEFT || ev->key == V2_KEY_RIGHT) {
        if (press) {
            const int page = quick_page_step(-1, ev->key == V2_KEY_RIGHT ? 1 : -1);
            if (page >= 0) {
                quick_goto(page);
                slide_begin(1, ev->key == V2_KEY_RIGHT ? 1 : -1);
            }
        }
    } else if (ev->key == V2_KEY_CENTER && press) {
        if (!s.status.connected) {
            toast("NO MODULE");
            return;
        }
        s.model_sel = (uint8_t)(crsf_driver_get_model_id() % 64);
        s.model_row = 0;
        s.model_row_ms = 0;
        s.model_edit = false;
        model_find_match();
        scene_ripple(SC_MODEL, 1);
    } else if (ev->key == V2_KEY_DOWN && press) {
        if (!s.status.connected) {
            toast("NO MODULE");
            return;
        }
        s.bind_sel = 1;   // BIND is preselected on entry
        s.uid_req_ms = 0;
        s.sel_from = 1;
        s.sel_anim_ms = 0;
        scene_slide(SC_BINDING, 0, 1);
    } else if (ev->key == V2_KEY_UP && press) {
        profiles_refresh_meta();
        s.profile_sel = 0;
        scene_slide(SC_PROFILE, 0, -1);
    }
}

// ---------------------------------------------------------------- polling

static void poll_mode(uint32_t now)
{
    static bool sample = false;
    static uint8_t stable = 0;

    const bool raw = gpio_get_level(V2_MODE_GPIO) == V2_MODE_BYPASS_LEVEL;
    if (raw != sample) {
        sample = raw;
        stable = 1;
    } else if (stable < 3) {
        stable++;
    }
    if (stable < 3 || raw == s.monitor) {
        return;
    }

    s.monitor = raw;
    if (raw) {
        crsf_driver_set_listen_only(true);
        halfduplex_uart_set_baudrate(s.listen_baud);
    } else {
        halfduplex_uart_set_baudrate(crsf_driver_get_current_baudrate());
        crsf_driver_set_listen_only(false);
        s.load_requested = false;
        s.params_loaded = false;
    }
    s.hist_head = 0;
    s.hist_count = 0;
    s.wf_head = 0;
    memset(s.wf, 0, sizeof(s.wf));
    s.scene = raw ? SC_MON_HOME : SC_DEVICE;
    s.scene_ms = now;
    ESP_LOGI(TAG, "mode: %s", raw ? "SILENT MONITOR" : "MASTER");
}

static void poll_crsf(uint32_t now)
{
    crsf_driver_get_status_snapshot(&s.status);
    crsf_driver_get_link_stats_snapshot(&s.link);
    crsf_driver_get_monitor_snapshot(&s.mon);

    // The OTA idle window starts when the module goes away, not when the
    // last key was pressed long before that.
    if (s.prev_connected && !s.status.connected) {
        s.last_input_ms = now;
    }
    s.prev_connected = s.status.connected;

    if ((int32_t)(now - s.last_fps_ms) >= 1000) {
        const uint32_t d = now - s.last_fps_ms;
        s.radio_fps = (uint32_t)((s.mon.radio_frames - s.prev_radio_frames) * 1000ULL / d);
        s.module_fps = (uint32_t)((s.mon.module_frames - s.prev_module_frames) * 1000ULL / d);
        s.prev_radio_frames = s.mon.radio_frames;
        s.prev_module_frames = s.mon.module_frames;
        s.last_fps_ms = now;
    }

    if ((int32_t)(now - s.last_hist_ms) >= V2_UI_HISTORY_MS) {
        s.last_hist_ms = now;
        if (link_fresh()) {
            hist_push((uint8_t)s.link.uplink_lq, s.link.uplink_rssi1,
                      s.link.uplink_rssi2);
        } else {
            hist_push(0, 0, 0);
        }
        if (s.mon.channels_valid) {
            wf_push(s.mon.channels);
        }
    }

    crsf_event_t evt;
    QueueHandle_t q = crsf_driver_get_event_queue();
    while (q && xQueueReceive(q, &evt, 0) == pdTRUE) {
        if (evt.type == CRSF_EVT_DISCONNECTED) {
            s.params_loaded = false;
            s.load_requested = false;
            s.rebuild_pending = false;
            s.refresh_quiet = false;
            s.menu_n = 0;
            s.menu_sel = 0;
            s.menu_top = 0;
            s.menu_dir = 0;
            s.menu_stack_n = 0;
        } else if (evt.type == CRSF_EVT_PARAMS_LOADED) {
            s.rebuild_pending = true;
        }
    }

    crsf_driver_get_elrs_status_snapshot(&s.elrs);
    s.rx_connected = s.elrs.valid &&
                     (TickType_t)(xTaskGetTickCount() - s.elrs.last_tick) <
                         pdMS_TO_TICKS(3000) &&
                     s.elrs.connected;

    if ((int32_t)(now - s.rf_refresh_ms) >= 1000) {
        s.rf_refresh_ms = now;
        refresh_rf_info();
    }

    if (!s.monitor && s.status.connected && s.scene == SC_DEVICE &&
        time_due(now, s.next_rx_req_ms)) {
        s.next_rx_req_ms = now + V2_RX_STATUS_INTERVAL_MS;
        crsf_driver_request_elrs_status();
    }

    if (!s.monitor && s.scene == SC_BINDING && module_uid_supported() &&
        time_due(now, s.uid_req_ms)) {
        s.uid_req_ms = now + 1000;
        crsf_driver_request_uid();
    }

    if (s.monitor) {
        return;
    }

    profile_apply_step(now);

    if (s.rebuild_pending) {
        s.rebuild_pending = false;
        s.params_loaded = true;
        s.load_requested = false;
        s.params_rev = crsf_params_get_revision();
#if V2_UI_DUMP_PARAMS
        dump_param_tree();
#endif
        const int keep = s.menu_sel;
        rebuild_menu();
        if (s.menu_n > 0) {
            s.menu_sel = keep < s.menu_n ? keep : s.menu_n - 1;
        }
        refresh_rf_info();
        if (!s.quick_edit) {
            quick_find_params();
        }
        if (!s.model_edit) {
            model_find_match();
        }
        if (!s.refresh_quiet) {
            toast("PARAMS READY");
        }
        s.refresh_quiet = false;
    }

    if (s.reload_scheduled && time_due(now, s.reload_due_ms)) {
        s.reload_scheduled = false;
        if (!s.monitor && !s.load_requested) {
            s.params_loaded = false;
            s.load_requested = true;
            crsf_driver_trigger_param_load();
        }
    }

    if (s.params_loaded &&
        (s.scene == SC_MENU || s.scene == SC_QUICK || s.scene == SC_MODEL)) {
        const uint32_t rev = crsf_params_get_revision();
        if (rev != s.params_rev) {
            s.params_rev = rev;
            if (s.scene == SC_MENU) {
                const int keep = s.menu_sel;
                rebuild_menu();
                if (s.menu_n > 0) {
                    s.menu_sel = keep < s.menu_n ? keep : s.menu_n - 1;
                }
            } else if (s.scene == SC_QUICK && !s.quick_edit) {
                quick_find_params();
            } else if (s.scene == SC_MODEL && !s.model_edit) {
                model_find_match();
            }
        }
    }

    // a settings page can turn out empty once the parameter list is known
    // (e.g. no VTX folder); fall back to the first core page
    if (s.scene == SC_QUICK && !s.quick_edit && s.quick_rows == 0) {
        quick_goto(quick_fallback_page());
    }

    // WiFi / BLE modes own the screen while running: lock to their status
    // page, ignoring navigation, until the module reports idle again.
    {
        const bool loaded = crsf_params_is_loaded(MODULE_ID);
        const int16_t wifi_id = mode_cmd_id(true);
        const int16_t ble_id = mode_cmd_id(false);
        const bool wifi_run = mode_cmd_running(wifi_id);
        const bool ble_run = mode_cmd_running(ble_id);
        if (s.scene == SC_WIFI || s.scene == SC_BLE) {
            const bool is_wifi = s.scene == SC_WIFI;
            const int16_t id = is_wifi ? wifi_id : ble_id;
            const bool running = is_wifi ? wifi_run : ble_run;
            if (running) {
                s.lock_armed = true;
                s.lock_cmd_id = (int8_t)id;
            } else if (loaded && s.lock_armed &&
                       time_due(now, s.lock_grace_until)) {
                // module is back in setup mode: unlock and return to the
                // WiFi settings page
                s.lock_armed = false;
                quick_goto(4);
                slide_begin(1, -1);
            }
        } else if (wifi_run) {
            enter_mode_page(true, (uint8_t)wifi_id);
        } else if (ble_run) {
            enter_mode_page(false, (uint8_t)ble_id);
        }
    }

    if (s.status.connected && s.status.device_info_ready && !s.load_requested &&
        !crsf_params_is_loaded(MODULE_ID)) {
        crsf_driver_trigger_param_load();
        s.load_requested = true;
        toast("LOADING PARAMS");
    }
}

/*
 * One iteration of the UI loop, exposed so the simulator can drive the real
 * firmware with a virtual clock instead of a FreeRTOS scheduler.
 *
 * Re-entrancy is safe and load-bearing: the loop's whole state lives in the
 * file-scope `s`, and the only thing that must not repeat is the one-time boot
 * setup below. The host aborts a step by throwing from vTaskDelay, then calls
 * this again to resume; without the `booted` guard the scene would snap back to
 * the splash screen on every step. On the device xTaskCreate() calls it once.
 */
void v2_ui_task(void *arg)
{
    static bool booted;
    uint32_t now = now_ms();
    if (!booted) {
        booted = true;
        s.scene = SC_SPLASH;
        s.splash_until = now + V2_UI_SPLASH_MS;
        s.last_draw_ms = now;
        s.last_poll_ms = now;
        s.last_hist_ms = now;
        s.last_fps_ms = now;
        s.last_input_ms = now;
    }

    while (1) {
        now = now_ms();
        poll_mode(now);

        v2_key_event_t ev;
        while (v2_key_poll(&ev)) {
            handle_key(&ev);
        }

        if (s.scene == SC_SPLASH && time_due(now, s.splash_until)) {
            go_home();
        }
        if (s.scene == SC_BIND && (int32_t)(now - s.scene_ms) >= 15000) {
            go_home();
        }

        if ((int32_t)(now - s.last_poll_ms) >= 100) {
            s.last_poll_ms = now;
            poll_crsf(now);
        }

        // Helper OTA hotspot: open after a minute with no module and no key
        // input. A module connection closes it, unless an upload is running;
        // an upload locks the page until it completes and the device reboots.
        if (s.scene != SC_OTA_WIFI && ota_wifi_running()) {
            ota_wifi_stop();
        }
        if (s.scene == SC_OTA_WIFI) {
            if (ota_wifi_take_failed()) {
                toast("UPDATE FAILED");
            }
            if (ota_wifi_done()) {
                if (s.ota_restart_ms == 0) {
                    s.ota_restart_ms = now + V2_OTA_RESTART_MS;
                }
                if (time_due(now, s.ota_restart_ms)) {
                    esp_restart();
                }
            } else if (s.status.connected && !ota_wifi_busy()) {
                ota_scene_leave();
                toast("MODULE CONNECTED");
            }
        } else if (!s.monitor && !s.status.connected && !s.slide_active &&
                   s.scene != SC_SPLASH &&
                   (uint32_t)(now - s.last_input_ms) >= V2_OTA_IDLE_MS) {
            ota_scene_enter(now);
        }

        const bool val_anim =
            (s.scene == SC_QUICK && s.quick_val_ms != 0 &&
             (int32_t)(now - s.quick_val_ms) < V2_UI_VAL_MS) ||
            (s.scene == SC_MODEL && s.model_val_ms != 0 &&
             (int32_t)(now - s.model_val_ms) < V2_UI_VAL_MS);
        const bool row_anim =
            (s.scene == SC_QUICK && s.quick_sel_ms != 0 &&
             (int32_t)(now - s.quick_sel_ms) < V2_UI_VAL_MS &&
             s.quick_sel_from != s.quick_sel) ||
            (s.scene == SC_MODEL && s.model_row_ms != 0 &&
             (int32_t)(now - s.model_row_ms) < V2_UI_VAL_MS &&
             s.model_row_from != (int8_t)s.model_row);
        const bool prof_anim =
            (s.scene == SC_PROFILE && s.profile_sel_ms != 0 &&
             (int32_t)(now - s.profile_sel_ms) < V2_UI_VAL_MS) ||
            (s.scene == SC_PROFILE_SLOT && s.profile_btn_ms != 0 &&
             (int32_t)(now - s.profile_btn_ms) < PROFILE_BTN_ANIM_MS);
        // editing a value animates the hatch stripes, and the device page
        // sweeps the antenna arcs: keep redrawing at the loop's full rate
        // and push only the animated band afterwards
        const bool hatch_edit = (s.scene == SC_QUICK && s.quick_edit) ||
                                (s.scene == SC_MODEL && s.model_edit);
        // while a toast is up the pages take the full-draw path, so the
        // bottom bar (painted last there) always stays on top
        const bool toast_up =
            s.toast[0] != '\0' && !time_due(now, s.toast_until);
        const bool hatch_flow = hatch_edit && s.hatch_w > 0 && !toast_up &&
                                !s.slide_active && !val_anim && !row_anim;
        // The antenna arc sweep is part of the classic device page. The ELRS
        // layout has no icon there, so running the sweep would paint one on top
        // of its Antenna row.
        const bool ant_flow =
            s.scene == SC_DEVICE && s.status.connected && !s.slide_active &&
            v2_theme_ui_style() != V2_THEME_UI_ELRS;
        // the gamepad stick dot glides between random targets
        const bool pad_flow =
            s.scene == SC_BLE && !s.slide_active && !toast_up &&
            s.pad_dur != 0 && (uint32_t)(now - s.pad_t0) < s.pad_dur;
        // page transitions and the flows run at the fastest gate; the
        // one-shot row / value animations keep their 12 ms pacing
        const bool ota_busy = s.scene == SC_OTA_WIFI && ota_wifi_busy();
        // A live animation forces full draws (draw_scene + a ~13 ms SPI
        // flush), so it must not inherit the 5 ms flow gate: that would
        // saturate the UI task. Fall back to the normal 33 ms frame.
        const uint32_t frame_ms =
            (val_anim || row_anim || prof_anim)
                ? V2_UI_ANIM_FRAME_MS
                : ((s.slide_active || hatch_flow || ant_flow || pad_flow)
                       ? (s_bg_animating ? V2_UI_FRAME_MS : V2_UI_FLOW_FRAME_MS)
                       : (ota_busy ? V2_OTA_PROGRESS_MS : V2_UI_FRAME_MS));
        // a flow-only frame skips draw_scene, so re-sync the whole panel
        // every V2_UI_FLOW_SYNC_MS to pick up anything else that changed
        const bool flow_sync =
            (int32_t)(now - s.last_full_ms) >= V2_UI_FLOW_SYNC_MS;
        if ((int32_t)(now - s.last_draw_ms) >= (int32_t)frame_ms) {
            s.last_draw_ms = now;
            // A live background animation must keep advancing, so a scene with
            // one always takes the full draw_scene() path below.
            if (hatch_flow && s.hatch_flush_on && !flow_sync &&
                s.scene != SC_SPLASH && !s_bg_animating) {
                // flow-only frame: repaint the hatch rect and flush just that
                // band (a full-frame flush would take ~13 ms over SPI)
                quick_draw_hatch(s.hatch_x, s.hatch_y, s.hatch_w, 7,
                                 (int)(now / V2_UI_HATCH_STEP_MS));
                v2_display_flush_strip(s.hatch_x, s.hatch_y, s.hatch_w, 7, 0);
            } else if (ant_flow && s.ant_flush_on && !flow_sync &&
                       s.scene != SC_SPLASH && !s_bg_animating) {
                // arc sweep frame: repaint the icon rect and push its four
                // 8-row strips
                draw_antenna_icon(ANT_ICON_X, ANT_ICON_Y, s.rf_ant,
                                  (int)((now / V2_UI_ANT_STEP_MS) % 3));
                for (int ay = ANT_ICON_Y; ay < ANT_ICON_Y + ICON_H; ay += 8) {
                    v2_display_flush_strip(ANT_ICON_X, ay, ICON_W, 8, 0);
                }
            } else if (pad_flow && s.pad_flush_on && !flow_sync &&
                       s.scene != SC_SPLASH && !s_bg_animating) {
                // stick glide frame: the icon is large, so push it on every
                // V2_UI_PAD_FLOW_MS tick; the LIVE hatch follows its phase
                if ((uint32_t)(now - s.pad_last_ms) >= V2_UI_PAD_FLOW_MS) {
                    s.pad_last_ms = now;
                    draw_gamepad_icon(now);
                    for (int ay = GAME_ICON_Y;
                         ay < GAME_ICON_Y + GAME_ICON_BS; ay += 8) {
                        v2_display_flush_strip(GAME_ICON_X, ay, GAME_ICON_BS, 8,
                                               0);
                    }
                }
                const int phase = (int)(now / V2_UI_HATCH_STEP_MS);
                if (phase != s.live_phase) {
                    live_hatch(phase);
                    live_hatch_flush();
                    s.live_phase = phase;
                }
            } else {
                draw_scene();
                if (s.scene != SC_SPLASH) {
                    if (s.slide_active) {
                        // reveal the new page as a band; the rest of the panel
                        // still shows the previous page (no second framebuffer).
                        // Use a fresh tick: the key that started this transition
                        // was handled after `now` was sampled, so subtracting
                        // slide_start_ms from it underflows and ends the
                        // transition on its first frame.
                        const uint32_t draw_now = now_ms();
                        const uint32_t el = draw_now - s.slide_start_ms;
                        if ((int32_t)(el - V2_UI_SLIDE_MS) >= 0) {
                            s.slide_active = false;
                            v2_display_flush();
                        } else {
                            int stage = (int)((el * V2_UI_DISSOLVE_STEPS) /
                                              V2_UI_SLIDE_MS);
                            if (stage >= V2_UI_DISSOLVE_STEPS) {
                                stage = V2_UI_DISSOLVE_STEPS - 1;
                            }
                            if (stage > s.slide_reveal) {
                                const int prev = s.slide_reveal;
                                for (int ty = 0; ty < DISS_ROWS; ty++) {
                                    int tx = 0;
                                    while (tx < DISS_COLS) {
                                        uint8_t mask = 0;
                                        const int act = diss_tile_action(
                                            tx, ty, prev, stage, &mask);
                                        if (act == 0) {
                                            tx++;
                                            continue;
                                        }
                                        int run = 1;
                                        while (tx + run < DISS_COLS) {
                                            uint8_t m2 = 0;
                                            if (diss_tile_action(tx + run, ty, prev,
                                                                 stage, &m2) != act ||
                                                m2 != mask) {
                                                break;
                                            }
                                            run++;
                                        }
                                        const int x = tx * DISS_TILE;
                                        const int y = ty * DISS_TILE;
                                        int w = run * DISS_TILE;
                                        if (x + w > LCD_H_RES) {
                                            w = LCD_H_RES - x;
                                        }
                                        const int h = (y + DISS_TILE <= LCD_V_RES)
                                                          ? DISS_TILE
                                                          : LCD_V_RES - y;
                                        v2_display_flush_strip(
                                            x, y, w, h, act == 2 ? mask : 0);
                                        tx += run;
                                    }
                                }
                                s.slide_reveal = stage;
                            }
                        }
                    } else {
                        v2_display_flush();
                    }
                }
                s.hatch_flush_on = hatch_flow;
                s.ant_flush_on = ant_flow;
                s.pad_flush_on = pad_flow;
                s.last_full_ms = now;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(V2_UI_TICK_MS));
    }
}

/**
 * The scene the UI is showing right now, as the scene_t ordinal. Exposed for the
 * simulator so its page list can follow the screen after a key press instead of
 * guessing where navigation landed.
 */
uint8_t v2_ui_current_scene(void)
{
    return (uint8_t)s.scene;
}

/*
 * Which quick page is showing (0 = RF Link, 1 = RF Power, 2 = RF Mode, ...).
 * The carousel position is a separate thing: the theme's page order maps a
 * position to a page id. A host that reads this gets the id directly, so it
 * does not have to reconstruct the carousel arithmetic - which got the wrap
 * wrong (LEFT from the device page jumps to the last page, not to none).
 */
uint8_t v2_ui_current_quick_page(void)
{
    return s.quick_page;
}

/* Which row the quick page has selected. Exposed so the simulator's tests can
 * verify that holding a key auto-repeats and releasing stops it, instead of
 * inferring both from pixels. */
int8_t v2_ui_current_quick_row(void)
{
    return s.quick_sel;
}

/* Whether a page transition is still on screen. The ELRS pages animate all
 * the time now, so "the last two frames are identical" no longer tells a
 * finished dissolve from a running one; a test needs the firmware's own flag. */
uint8_t v2_ui_slide_active(void)
{
    return s.slide_active ? 1 : 0;
}

void v2_ui_refresh_dashboard(void)
{
    if (!crsf_params_is_loaded(MODULE_ID)) {
        return;
    }
    dashboard_scan();
    /* Same guards as the firmware's parameter-loaded path: refreshing while an
     * edit is active would throw away the pending value. */
    if (!s.quick_edit) {
        quick_find_params();
    }
    if (!s.model_edit) {
        model_find_match();
    }
    refresh_rf_info();
    s.params_loaded = true;
    s.params_rev = crsf_params_get_revision();
}

void v2_ui_start(void)
{
    gpio_config_t mode_cfg = {
        .pin_bit_mask = 1ULL << V2_MODE_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&mode_cfg));

    memset(&s, 0, sizeof(s));
    s.id_rate = s.id_power = s.id_tlm = s.id_temp = s.id_dynamic = -1;
    s.id_model_match = -1;
    s.lock_cmd_id = -1;
    profiles_refresh_meta();
    s.listen_baud = V2_LISTEN_BAUDRATE;
    s.monitor = gpio_get_level(V2_MODE_GPIO) == V2_MODE_BYPASS_LEVEL;
    ESP_LOGI(TAG, "mode gpio IO%d level=%d -> %s", V2_MODE_GPIO,
             gpio_get_level(V2_MODE_GPIO), s.monitor ? "SILENT MONITOR" : "MASTER");

    if (s.monitor) {
        crsf_driver_set_listen_only(true);
        halfduplex_uart_set_baudrate(s.listen_baud);
    }

    if (v2_display_init() != ESP_OK) {
        ESP_LOGW(TAG, "display init failed; UI will run without a panel");
    }

    ESP_LOGI(TAG, "boot mode: %s", s.monitor ? "SILENT MONITOR" : "MASTER");
    xTaskCreate(v2_ui_task, "v2_ui", 8192, NULL, 2, NULL);
}
