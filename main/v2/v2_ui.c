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
#include "v2_bridge.h"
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
    SC_DEVICE = 0,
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
    SC_MODE_CONFIRM,
    SC_TLM_LINK,
    SC_TLM_BAT,
    SC_TLM_CH,
    SC_TLM_GPS,
    SC_TLM_ATT,
    SC_TLM_MON,
    SC_ABOUT,
} scene_t;

#define MONITOR_TLM_PAGE_COUNT 6

typedef enum {
    MODE_CONFIRM_ENTER_SETUP = 0,
    MODE_CONFIRM_EXIT_SETUP,
    MODE_CONFIRM_OTA,
    MODE_CONFIRM_PAIR,   /* BLE pairing code prompt */
    MODE_CONFIRM_CLEAR,  /* BLE clear-authorisations prompt */
} mode_confirm_kind_t;

/* The theme scene table has room for every scene id the firmware can show. */
_Static_assert(SC_ABOUT + 1 <= V2_THEME_SCENE_COUNT,
               "theme scene table must cover the scene_t enum");

typedef struct {
    bool monitor;
    mode_confirm_kind_t mode_confirm_kind;
    scene_t mode_confirm_back; // scene restored when the dialog is cancelled
    uint8_t mode_confirm_sel;  // 0 = CONFIRM, 1 = EXIT
    uint8_t mode_confirm_from; // previous preselection, animates the ring
    uint32_t mode_confirm_ms;
    bool ble_prompt_active;    // BLE modal prompt owns SC_MODE_CONFIRM
    scene_t ble_prompt_back;   // scene restored when the prompt closes
    uint32_t ble_prompt_session;
    uint32_t ble_prompt_code;
    uint8_t ble_prompt_count;
    uint32_t ble_prompt_opened_ms;
    scene_t scene;
    scene_t about_back;        // monitor page restored when About closes
    uint32_t scene_ms;
    uint32_t last_draw_ms;
    uint32_t last_poll_ms;
    uint32_t last_hist_ms;
    uint32_t last_fps_ms;
    uint32_t last_input_ms;    // last key event timestamp
    bool ota_hold_active;      // monitor home: DOWN hold in progress
    uint32_t ota_hold_ms;      // timestamp when DOWN was pressed
    int8_t hnav_dir;           // pending LEFT/RIGHT short-press on carousels
    bool prev_connected;       // module link edge detection
    scene_t ota_return_scene;  // page restored when the hotspot closes
    uint32_t ota_restart_ms;   // 0 = none; deadline to reboot after OTA
    bool ch_numeric;           // CHANNELS page: false = bars, true = values

    crsf_status_t status;
    crsf_link_stats_t link;
    crsf_monitor_t mon;
    crsf_telemetry_t tlm;
    uint32_t prev_radio_frames;
    uint32_t prev_module_frames;
    uint32_t radio_fps;
    uint32_t module_fps;

    uint8_t hist_lq[V2_UI_HISTORY_LEN];
    uint16_t hist_head;
    uint16_t hist_count;

    bool params_loaded;
    bool load_requested;
    bool rebuild_pending;
    bool reload_scheduled;
    bool refresh_quiet;
    uint32_t reload_due_ms;
    uint32_t params_rev;
    uint32_t params_load_seq;    // incremented on every CRSF_EVT_PARAMS_LOADED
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
    bool up_hold_used;         // SETTINGS home: UP long press opened the tree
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

    bool particle_active;      // confirm-page particle transition in progress
    bool particle_assemble;    // false: old page scatters, true: new page gathers
    uint32_t particle_start_ms;
    uint32_t particle_seed;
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

/* -1 none, 0 "BLE CONFIG OFF", 1 "BLE CONFIG ON"; written by the BLE task. */
static volatile int8_t s_ble_notify_pending = -1;

/* BLE task <-> UI task prompt handoff. The UI task polls the request/dismiss
 * counters in poll_crsf(); decisions go back through the result box. */
static portMUX_TYPE s_ble_prompt_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_bp_req_id;
static uint8_t s_bp_req_kind;
static uint32_t s_bp_req_session;
static uint32_t s_bp_req_code;
static uint8_t s_bp_req_count;
static uint32_t s_bp_dismiss_id;
static uint32_t s_bp_dismiss_session;
static uint32_t s_bp_result_session;
static uint8_t s_bp_result_decision;
static bool s_bp_result_pending;
/* UI-task owned copies of the last consumed counters. */
static uint32_t s_bp_seen_req;
static uint32_t s_bp_seen_dismiss;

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
static void draw_scene(void);
static bool tlm_fresh(bool valid, TickType_t tick);
static const char *crsf_power_text(uint8_t power);

// ---------------------------------------------------------------- helpers

static uint32_t now_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

/*
 * Motion profile from the theme (v3 payload). Every animation duration runs
 * through motion_dur(), and every progress curve through motion_curve():
 * speed is a percentage (100 = original timing) and curve 0 keeps each
 * animation's own easing while 1..4 apply one global shape to them all.
 */
static uint32_t motion_dur(uint32_t ms)
{
    const uint32_t speed = v2_theme_anim_speed();
    if (ms == 0 || speed == 0 || speed == V2_THEME_ANIM_SPEED_DEFAULT) {
        return ms;
    }
    const uint32_t d = (ms * 100u + speed / 2u) / speed;
    return d == 0 ? 1 : d;
}

static int motion_curve(int p)
{
    if (p <= 0) {
        return 0;
    }
    if (p >= 256) {
        return 256;
    }
    switch (v2_theme_anim_curve()) {
    case V2_THEME_ANIM_CURVE_LINEAR:
        return p;
    case V2_THEME_ANIM_CURVE_IN:
        return (p * p) >> 8;
    case V2_THEME_ANIM_CURVE_OUT: {
        const int q = 256 - p;
        return 256 - ((q * q) >> 8);
    }
    case V2_THEME_ANIM_CURVE_IN_OUT:
        if (p < 128) {
            return (p * p) >> 7;
        } else {
            const int q = 256 - p;
            return 256 - ((q * q) >> 7);
        }
    default:
        return p;   /* STANDARD: keep the animation's own easing */
    }
}

static int motion_ease(uint32_t el, uint32_t dur)
{
    if (dur == 0 || el >= dur) {
        return 256;
    }
    return motion_curve((int)((el * 256u) / dur));
}

/* Eased dissolve stage 0..steps-1. STANDARD keeps the original linear math. */
static int motion_stage(uint32_t el, uint32_t dur, int steps)
{
    if (steps <= 0 || dur == 0) {
        return 0;
    }
    if (el >= dur) {
        return steps - 1;
    }
    int stage;
    if (v2_theme_anim_curve() == V2_THEME_ANIM_CURVE_STANDARD) {
        stage = (int)((el * (uint32_t)steps) / dur);
    } else {
        stage = (motion_ease(el, dur) * steps) >> 8;
    }
    if (stage >= steps) {
        stage = steps - 1;
    }
    return stage;
}

/* Remaining slide offset (span px down to 0) for row/chip transitions. */
static int motion_slide_left(int span, uint32_t el, uint32_t dur)
{
    if (dur == 0 || el >= dur) {
        return 0;
    }
    if (v2_theme_anim_curve() == V2_THEME_ANIM_CURVE_STANDARD) {
        return span - (int)(((uint32_t)span * el) / dur);
    }
    return (int)(((uint32_t)span * (256u - (uint32_t)motion_ease(el, dur))) >> 8);
}

static int motion_hatch_phase(uint32_t now)
{
    return (int)(now / motion_dur(V2_UI_HATCH_STEP_MS));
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

// Pages can ripple out from a caller-chosen point - the model page from the
// centre of the device page's white model box, the profile slot page from
// the slot card it was opened from - instead of peeling in from an edge.
// The per-tile stage is fixed, so it is baked once when the transition
// starts; a sqrtf per tile per frame would be far too slow on the C3. The
// radius is measured so the rings fill the panel from any centre.
#define RIPPLE_CX 195
#define RIPPLE_CY 67

// Ripple stages and particle tile palette indices share one 4x4 tile grid
// and are never live at the same time, so a single buffer serves both
// transitions. Tile colours go through a small palette so the particle
// capture costs no extra RAM on this tight build.
#define PART_PAL_MAX 16
static union {
    uint8_t rip_stage[DISS_ROWS][DISS_COLS];
    uint8_t part_idx[DISS_ROWS][DISS_COLS];
} s_effect;
static v2_color_t s_part_pal[PART_PAL_MAX];
static uint8_t s_part_npal;

static void ripple_table_build(int cx0, int cy0)
{
    int maxd2 = 0;
    for (int ty = 0; ty < DISS_ROWS; ty++) {
        for (int tx = 0; tx < DISS_COLS; tx++) {
            const int dx = tx * DISS_TILE + DISS_TILE / 2 - cx0;
            const int dy = ty * DISS_TILE + DISS_TILE / 2 - cy0;
            const int d2 = dx * dx + dy * dy;
            if (d2 > maxd2) {
                maxd2 = d2;
            }
        }
    }
    const int maxd = (int)(sqrtf((float)maxd2) + 0.5f);
    const int span = maxd > 0 ? maxd : 1;
    for (int ty = 0; ty < DISS_ROWS; ty++) {
        for (int tx = 0; tx < DISS_COLS; tx++) {
            const int dx = tx * DISS_TILE + DISS_TILE / 2 - cx0;
            const int dy = ty * DISS_TILE + DISS_TILE / 2 - cy0;
            const int dist = (int)(sqrtf((float)(dx * dx + dy * dy)) + 0.5f);
            int stage = dist * V2_UI_DISSOLVE_STEPS / span;
            if (stage >= V2_UI_DISSOLVE_STEPS) {
                stage = V2_UI_DISSOLVE_STEPS - 1;
            }
            s_effect.rip_stage[ty][tx] = (uint8_t)stage;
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
        int stage = s_effect.rip_stage[ty][tx];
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

// Radial reveal around an arbitrary point; the frontier keeps the usual
// orange peel on the way in and out.
static void scene_ripple_at(scene_t target, int dir, int cx, int cy)
{
    scene_slide(target, 0, dir);
    s.slide_ripple = true;
    ripple_table_build(cx, cy);
}

// The model settings page ripples in from the centre of the device page's
// white model box and contracts back into it on the way out.
static void scene_ripple(scene_t target, int dir)
{
    scene_ripple_at(target, dir, RIPPLE_CX, RIPPLE_CY);
}

// ---------------------------------------------------------------- particles
// Full-screen particle transition for the confirmation page. The outgoing
// page in the framebuffer is reduced to one colour per 4x4 tile; each lit
// tile becomes a particle that flies outwards and fades. The incoming page
// is then drawn and captured the same way, and its particles fly in from
// scattered positions, growing and brightening back into tiles.
#define PART_CELL DISS_TILE
#define PART_DELAY_MAX 31
#define PART_T_SPAN 287u   // 256 progress + PART_DELAY_MAX stagger

static uint32_t part_hash(int idx)
{
    uint32_t h = s.particle_seed ^ ((uint32_t)idx * 0x9E3779B1u);
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    return h;
}

static uint8_t part_pal_index(v2_color_t c)
{
    if (c == V2_BG) {
        return 0;
    }
    for (uint8_t k = 1; k < s_part_npal; k++) {
        if (s_part_pal[k] == c) {
            return k;
        }
    }
    if (s_part_npal < PART_PAL_MAX) {
        s_part_pal[s_part_npal] = c;
        return s_part_npal++;
    }
    // pages use well under 16 colours; fall back to the nearest match
    const int cr = (c >> 11) & 0x1F;
    const int cg = (c >> 5) & 0x3F;
    const int cb = c & 0x1F;
    int best = 1;
    int best_d = 0x7fffffff;
    for (int k = 1; k < PART_PAL_MAX; k++) {
        const v2_color_t p = s_part_pal[k];
        const int dr = cr - ((p >> 11) & 0x1F);
        const int dg = cg - ((p >> 5) & 0x3F);
        const int db = cb - (p & 0x1F);
        const int d = dr * dr + dg * dg + db * db;
        if (d < best_d) {
            best_d = d;
            best = k;
        }
    }
    return (uint8_t)best;
}

static void particle_capture(void)
{
    s_part_npal = 1;
    s_part_pal[0] = V2_BG;
    for (int ty = 0; ty < DISS_ROWS; ty++) {
        const int y = ty * PART_CELL;
        const int h = (y + PART_CELL <= LCD_V_RES) ? PART_CELL
                                                   : LCD_V_RES - y;
        for (int tx = 0; tx < DISS_COLS; tx++) {
            s_effect.part_idx[ty][tx] = part_pal_index(
                v2_display_block_fg(tx * PART_CELL, y, PART_CELL, h, V2_BG));
        }
    }
}

static void particle_transition_start(void)
{
    s.particle_active = true;
    s.particle_assemble = false;
    s.particle_start_ms = now_ms();
    s.particle_seed = now_ms() * 2654435761u + 0x5A17C3u;
    s.slide_active = false;
    s.hatch_flush_on = false;
    s.ant_flush_on = false;
    s.pad_flush_on = false;
}

static v2_color_t part_dim(v2_color_t c, int f)
{
    if (f >= 256) {
        return c;
    }
    if (f <= 0) {
        return V2_BG;
    }
    uint32_t r = (uint32_t)((c >> 11) & 0x1F);
    uint32_t g = (uint32_t)((c >> 5) & 0x3F);
    uint32_t b = (uint32_t)(c & 0x1F);
    r = (r * (uint32_t)f) >> 8;
    g = (g * (uint32_t)f) >> 8;
    b = (b * (uint32_t)f) >> 8;
    return (v2_color_t)((r << 11) | (g << 5) | b);
}

// t is the Q8 progress (0..PART_T_SPAN) common to all particles; each
// particle starts after its own small delay so the cloud is staggered.
static void particle_render(bool assemble, int t)
{
    v2_display_clear(V2_BG);
    for (int ty = 0; ty < DISS_ROWS; ty++) {
        const int y0 = ty * PART_CELL;
        for (int tx = 0; tx < DISS_COLS; tx++) {
            const uint8_t pi = s_effect.part_idx[ty][tx];
            if (pi == 0) {
                continue;
            }
            const v2_color_t color = s_part_pal[pi];
            const uint32_t h = part_hash(ty * DISS_COLS + tx);
            const int delay = (int)(h & PART_DELAY_MAX);
            // scattered position anywhere on the panel (dissolve endpoint
            // for the outgoing page, reassembly origin for the incoming one)
            const int sx = (int)(((h >> 5) & 0xFFu) * LCD_H_RES) >> 8;
            const int sy = (int)(((h >> 13) & 0xFFu) * LCD_V_RES) >> 8;
            int p = t - delay;
            if (p < 0) {
                p = 0;
            } else if (p > 256) {
                p = 256;
            }
            p = motion_curve(p);
            const int ease = (p * (512 - p)) >> 8;   // 0..256, ease-out
            const int x0 = tx * PART_CELL;
            int x;
            int y;
            if (assemble) {
                // scattered dot -> tile
                x = sx + (((x0 - sx) * ease) >> 8);
                y = sy + (((y0 - sy) * ease) >> 8);
            } else {
                // tile -> scattered dust
                x = x0 + (((sx - x0) * ease) >> 8);
                y = y0 + (((sy - y0) * ease) >> 8);
            }
            const int q = (p * p) >> 8;
            const int fade = assemble ? 96 + ((q * 160) >> 8) : 256 - q;
            const int sz = assemble ? 1 + ((p * 3) >> 8)
                                    : 4 - ((p * 3) >> 8);
            x += (PART_CELL - sz) >> 1;
            y += (PART_CELL - sz) >> 1;
            if (x >= LCD_H_RES || y >= LCD_V_RES ||
                x + sz <= 0 || y + sz <= 0) {
                continue;
            }
            const v2_color_t c = part_dim(color, fade);
            if (c != V2_BG) {
                v2_display_fill(x, y, sz, sz, c);
            }
        }
    }
}

// Advance the particle transition; returns false once the crisp target
// page has been drawn and normal rendering can resume.
static bool particle_frame(uint32_t now)
{
    const uint32_t el = now - s.particle_start_ms;
    const uint32_t dissolve_ms = motion_dur(V2_UI_PARTICLE_DISSOLVE_MS);
    const uint32_t assemble_ms = motion_dur(V2_UI_PARTICLE_ASSEMBLE_MS);
    if (!s.particle_assemble) {
        if ((int32_t)(el - dissolve_ms) >= 0) {
            // outgoing page is gone: render the incoming page, capture its
            // tiles and start the reassembly pass on the same frame
            s.particle_assemble = true;
            s.particle_start_ms = now;
            s.particle_seed = now * 2654435761u + 0x5A17C3u;
            draw_scene();
            particle_capture();
            particle_render(true, 0);
            v2_display_flush();
            s.last_full_ms = now;
            return true;
        }
        const int t = (int)((el * PART_T_SPAN) / dissolve_ms);
        particle_render(false, t);
        v2_display_flush();
        s.last_full_ms = now;
        return true;
    }
    if ((int32_t)(el - assemble_ms) >= 0) {
        s.particle_active = false;
        draw_scene();
        v2_display_flush();
        s.last_full_ms = now;
        return false;
    }
    const int t = (int)((el * PART_T_SPAN) / assemble_ms);
    particle_render(true, t);
    v2_display_flush();
    s.last_full_ms = now;
    return true;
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

// ---------------------------------------------------------------- history

static void hist_push(uint8_t lq)
{
    s.hist_lq[s.hist_head] = lq;
    s.hist_head = (uint16_t)((s.hist_head + 1) % V2_UI_HISTORY_LEN);
    if (s.hist_count < V2_UI_HISTORY_LEN) {
        s.hist_count++;
    }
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
    if (f->type == PARAM_FIELD_OUT_OF_RANGE) {
        // 0x7F is stored as-is by crsf_param_type_from_raw(); keep it so the
        // menu can skip it instead of masking it to an unknown type 63.
        return (uint8_t)PARAM_FIELD_OUT_OF_RANGE;
    }
    return (uint8_t)(f->type & CRSF_PARAM_FIELD_TYPE_MASK);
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
    size_t copy = strlen(name);
    if (copy >= sizeof(s.menu_names[0])) {
        copy = sizeof(s.menu_names[0]) - 1;
    }
    memcpy(s.menu_names[s.menu_n], name, copy);
    s.menu_names[s.menu_n][copy] = '\0';
    s.menu_n++;
}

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
    if (!values || !buf || idx < 0 || n == 0) {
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

    // Compact the ELRS 4.x switch-mode choices so the value editor keeps the
    // common scale 4: "16ch Rate/2" -> "16ch 1/2", "12ch Mixed" -> "12ch M".
    if (strcmp(buf, "16ch Rate/2") == 0) {
        snprintf(buf, n, "16ch 1/2");
    } else if (strcmp(buf, "12ch Mixed") == 0) {
        snprintf(buf, n, "12ch M");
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

static void copy_bounded_text(char *out, size_t n, const char *src)
{
    if (!out || n == 0) {
        return;
    }
    size_t len = 0;
    while (len + 1 < n && src && src[len]) {
        len++;
    }
    if (len > 0) {
        memcpy(out, src, len);
    }
    out[len] = '\0';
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
        copy_bounded_text(out, n, f->string_value);
        break;
    case PARAM_FIELD_INFO:
        copy_bounded_text(out, n, f->info_value);
        break;
    default:
        snprintf(out, n, "?");
        break;
    }
}

// ---------------------------------------------------------------- primitives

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
    period = motion_dur(period);
    const uint32_t half = period / 2;
    if (half == 0) {
        return 0;
    }
    uint32_t ph = now % period;
    if (ph >= half) {
        ph = period - ph;
    }
    if (v2_theme_anim_curve() == V2_THEME_ANIM_CURVE_STANDARD) {
        return (int)((ph * (uint32_t)span) / half);
    }
    const int p = (int)((ph * 256u) / half);
    return (motion_curve(p) * span) >> 8;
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
 * Release the heap-backed background frame. The OTA hotspot runs while BLE is
 * stopped and needs every free byte for WiFi, lwIP, HTTP and DNS; the OTA page
 * itself is drawn edge to edge without a scene background. paint_background()
 * allocates and decodes the frame again on demand once another scene needs it.
 */
static void release_background_buffer(void)
{
    if (s_bg_indices != NULL) {
        heap_caps_free(s_bg_indices);
        s_bg_indices = NULL;
    }
    s_bg_entry = -1;
    s_bg_frame = -1;
    s_bg_active = false;
    s_bg_animating = false;
}

void v2_ui_release_background(void)
{
    release_background_buffer();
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

    // The OTA page never paints a scene background and must not re-allocate the
    // 32.4 KB frame while the hotspot owns that heap.
    if (s.scene == SC_OTA_WIFI) {
        release_background_buffer();
        return;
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

// ELRS 3.5 and 4.x expose the firmware version as an INFO field whose
// dynamic name carries the regulatory domain, e.g. "3.5.0 EU868".
static int16_t find_elrs_version_info_id(void)
{
    const uint8_t count = crsf_params_get_count(MODULE_ID);
    for (uint8_t id = 1; id <= count && id < CRSF_PARAM_MAX; id++) {
        crsf_param_field_t f;
        if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
            continue;
        }
        if (f.hidden || field_type(&f) != PARAM_FIELD_INFO) {
            continue;
        }
        if (f.name[0] >= '0' && f.name[0] <= '9' && strchr(f.name, '.')) {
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
            bool dual = false;
            bool is_24g = false;
            if (rid >= 0 && crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)rid, &f)) {
                // ELRS 3.5 LR1121 lists both bands in one Packet Rate field:
                // "250 Low Band" ... "500 2.4G" ... "X100 Full".
                dual = name_contains(f.values, "LOW BAND") &&
                       name_contains(f.values, "2.4G");
                is_24g = name_contains(f.values, "F1000") ||
                         name_contains(f.values, "500Hz") ||
                         name_contains(f.values, "D500") ||
                         name_contains(f.values, "333");
            }
            if (dual) {
                strcpy(s.rf_band, "D.B.");
            } else if (is_24g) {
                strcpy(s.rf_band, "2.4G");
            } else {
                bool is_868 = name_contains(s.status.device_name, "868");
                if (!is_868) {
                    // ELRS 3.5 has no "RF Band" field; the regulatory domain
                    // is appended to the version INFO field name.
                    const int16_t vid = find_elrs_version_info_id();
                    crsf_param_field_t vf;
                    if (vid >= 0 &&
                        crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)vid, &vf)) {
                        is_868 = name_contains(vf.name, "868");
                    }
                }
                strcpy(s.rf_band, is_868 ? "868M" : "915M");
            }
        }
    }
#endif

#if V2_ANT_MODE_OVERRIDE
    if (V2_ANT_MODE_OVERRIDE >= 1 && V2_ANT_MODE_OVERRIDE <= 3) {
        s.rf_ant = (uint8_t)(V2_ANT_MODE_OVERRIDE - 1);
    }
#else
    // Dual-antenna modules: Gemini/GemX keep their white/orange pair,
    // Ant 1 / Ant 2 / Switch use the true-diversity mirror.
    if (crsf_params_is_loaded(MODULE_ID)) {
        const int16_t aid = find_param_by_name("ANTENNA MODE");
        if (aid >= 0) {
            crsf_param_field_t f;
            // Gemini and GemX share the white/orange twin icon; Ant 1 / Ant 2
            // / Switch are single-TX with true-diversity telemetry RX.
            if (crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)aid, &f) &&
                name_contains(f.values, "GEMINI")) {
                s.rf_ant = 2;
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
    // Artwork is shifted right inside the 32-px canvas: the mirrored left
    // arcs of the diversity icons need x >= 0 or the left antenna is clipped.
    memset(g, 0, ICON_H * ICON_W);
    for (int x = 14; x < 22; x++) {
        icon_set(g, x, 28, 1);
        icon_set(g, x, 29, 1);
    }
    for (int y = 16; y < 29; y++) {
        icon_set(g, 17, y, 1);
        icon_set(g, 18, y, 1);
    }
    icon_ball(g, 18, 14, 1);
    icon_arcs(g, 18, 14, 20, 80, 1, hi);
}

static void icon_build(uint8_t g[ICON_H][ICON_W], uint8_t mode, int hi)
{
    icon_single(g, hi);
    if (mode == 0) {
        return;
    }

    // true diversity: pixel mirror about x = 15.5, minus the two bridge pixels
    uint8_t m[ICON_H][ICON_W];
    memcpy(m, g, sizeof(m));
    for (int y = 0; y < ICON_H; y++) {
        for (int x = 0; x < ICON_W; x++) {
            if (m[y][x]) {
                icon_set(g, 31 - x, y, m[y][x]);
            }
        }
    }
    icon_set(g, 15, 14, 0);
    icon_set(g, 16, 14, 0);

    if (mode != 2) {
        return;
    }

    // Gemini: right antenna rod + ball in orange
    for (int y = 16; y <= 27; y++) {
        icon_set(g, 17, y, 2);
        icon_set(g, 18, y, 2);
    }
    for (int y = 11; y <= 17; y++) {
        for (int x = 15; x <= 21; x++) {
            if ((x - 18) * (x - 18) + (y - 14) * (y - 14) <= 4 && g[y][x] != 0) {
                g[y][x] = 2;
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

/* One-word ELRS link state shared by the monitor pages. */
static const char *elrs_monitor_state(bool *active)
{
    const bool fresh = s.elrs.valid &&
        (TickType_t)(xTaskGetTickCount() - s.elrs.last_tick) <
            pdMS_TO_TICKS(3000);
    if (!fresh) {
        *active = false;
        return "UNCONNECTED";
    }
    if (s.elrs.armed) {
        *active = true;
        return "ARMED";
    }
    if (s.elrs.model_mismatch) {
        *active = true;
        return "MISMATCH";
    }
    if (s.elrs.connected) {
        *active = true;
        return "CONNECTED";
    }
    *active = false;
    return "UNCONNECTED";
}

static const char *elrs_monitor_state_short(bool *active)
{
    const char *st = elrs_monitor_state(active);
    if (strcmp(st, "ARMED") == 0) {
        return "ARMED";
    }
    if (strcmp(st, "MISMATCH") == 0) {
        return "MISM";
    }
    if (strcmp(st, "CONNECTED") == 0) {
        return "LINK";
    }
    return "OFF";
}

/*
 * Forwarding-mode home page in the ELRS idiom: the bridge's live numbers as
 * rows (RSSI, LQ, TX power, battery) with the model id and link state in the
 * tile strip.
 */
static void draw_monitor_device_elrs(void)
{
    clear_page();
    const bool ok = s.status.connected;
    const bool live = ok && link_fresh();
    const char *name = (ok && s.status.device_name[0]) ? s.status.device_name
                                                       : "NO MODULE";
    char head[24];
    snprintf(head, sizeof(head), "%.10s", name);
    const bool tbs =
        crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS;
    elrs_header(head, !ok ? "NO LINK" : (tbs ? "TBS" : s.rf_band), ok);

    char value[24];
    const unsigned rssi = (unsigned)(s.link.active_antenna == 0
                                         ? s.link.uplink_rssi1
                                         : s.link.uplink_rssi2);
    if (live && rssi > 0) {
        snprintf(value, sizeof(value), "-%u", rssi);
    } else {
        strcpy(value, "---");
    }
    elrs_row(ELRS_ROW_Y(0), "RSSI", value, false, false, 0);
    elrs_rule(ELRS_ROW_Y(0) + ELRS_ROW_H - 1);

    if (live) {
        snprintf(value, sizeof(value), "%u", (unsigned)s.link.uplink_lq);
    } else {
        strcpy(value, "---");
    }
    elrs_row(ELRS_ROW_Y(1), "LQ", value, false, false, 0);
    elrs_rule(ELRS_ROW_Y(1) + ELRS_ROW_H - 1);

    if (live && s.link.tx_power <= 8) {
        snprintf(value, sizeof(value), "%s", crsf_power_text(s.link.tx_power));
    } else {
        strcpy(value, "--");
    }
    elrs_row(ELRS_ROW_Y(2), "Power", value, false, false, 0);
    elrs_rule(ELRS_ROW_Y(2) + ELRS_ROW_H - 1);

    const bool batt_ok = ok &&
                         tlm_fresh(s.tlm.battery.valid, s.tlm.battery.last_tick);
    if (batt_ok) {
        const int16_t dv = s.tlm.battery.voltage_dv;
        const int av = dv < 0 ? -(int)dv : (int)dv;
        snprintf(value, sizeof(value), "%s%d.%dV", dv < 0 ? "-" : "", av / 10,
                 av % 10);
    } else {
        strcpy(value, "--");
    }
    elrs_row(ELRS_ROW_Y(3), "Battery", value, false, false, 0);

    char model[8];
    if (ok) {
        snprintf(model, sizeof(model), "%02u",
                 (unsigned)(crsf_driver_get_model_id() % 64));
    } else {
        strcpy(model, "--");
    }
    bool active = false;
    const char *state = elrs_monitor_state_short(&active);
    if (tbs) {
        state = "TBS";
        active = ok;
    }
    elrs_tiles("MODEL", model, state);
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
    if (s.monitor) {
        draw_monitor_device_elrs();
        return;
    }
    clear_page();
    const bool ok = s.status.connected;
    /* Name-matched rows come from the parameter cache. After a disconnect the
     * firmware resets that cache but the ids stay set, and param_get() still
     * returns a zeroed slot, which printed "0" instead of "--". */
    const bool have_params = ok && crsf_params_is_loaded(MODULE_ID);

    char right[24];
    if (!ok) {
        strcpy(right, "NO LINK");
    } else if (crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS) {
        strcpy(right, "TBS");
    } else {
        snprintf(right, sizeof(right), "%s", s.rf_band);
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
    if (have_params && s.id_rate >= 0 &&
        crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)s.id_rate, &f))
        param_value_text(&f, rate, sizeof(rate));
    if (have_params && s.id_power >= 0 &&
        crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)s.id_power, &f))
        param_value_text(&f, power, sizeof(power));
    if (have_params && s.id_tlm >= 0 &&
        crsf_params_get_field_snapshot(MODULE_ID, (uint8_t)s.id_tlm, &f))
        param_value_text(&f, tlm, sizeof(tlm));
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
    const uint32_t val_dur = motion_dur(V2_UI_VAL_MS);
    const int row_el = (int)(now_ms() - s.quick_sel_ms);
    if (s.quick_sel_ms != 0 && row_el >= 0 && row_el < (int32_t)val_dur &&
        s.quick_sel_from != s.quick_sel) {
        const int span = 40;
        rdy = s.quick_row_dir * motion_slide_left(span, (uint32_t)row_el, val_dur);
    }
    int vdx = 0;
    const int val_el = (int)(now_ms() - s.quick_val_ms);
    if (s.quick_val_ms != 0 && val_el >= 0 && val_el < (int32_t)val_dur) {
        const int span = 26;
        vdx = s.quick_val_dir * motion_slide_left(span, (uint32_t)val_el, val_dur);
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

static const char *crsf_power_text(uint8_t power)
{
    // CRSF link-stats Uplink TX Power index (ELRS powerToCrsfPower()).
    switch (power) {
    case 0: return "0mW";
    case 1: return "10mW";
    case 2: return "25mW";
    case 3: return "100mW";
    case 4: return "500mW";
    case 5: return "1000mW";
    case 6: return "2000mW";
    case 7: return "250mW";
    case 8: return "50mW";
    default: return "--";
    }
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
                                                               : (module_ok ? "MODULE"
                                                                            : "NO MODULE");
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
    if (s.monitor) {
        // Forwarding mode: live link feedback instead of the unloaded
        // RF band / antenna-mode parameters. RSSI follows the antenna the
        // module currently reports as active (0 = ant 1, otherwise ant 2).
        const bool live = module_ok && link_fresh();
        const unsigned rssi = (unsigned)(s.link.active_antenna == 0
                                             ? s.link.uplink_rssi1
                                             : s.link.uplink_rssi2);
        const bool rssi_ok = live && rssi > 0;
        v2_display_text(6, label_y, "RSSI", 1, V2_G3);
        v2_display_text(86, label_y, "LQ", 1, V2_G3);
        char val[8];
        if (rssi_ok) {
            snprintf(val, sizeof(val), "-%u", rssi);
        } else {
            strcpy(val, "---");
        }
        v2_display_text(6, label_y + 13, val, 3, rssi_ok ? V2_WHITE : V2_G3);
        if (live) {
            snprintf(val, sizeof(val), "%u", (unsigned)s.link.uplink_lq);
        } else {
            strcpy(val, "---");
        }
        v2_display_text(86, label_y + 13, val, 3, live ? V2_WHITE : V2_G3);
    } else {
        v2_display_text(6, label_y, "RF", 1, V2_G3);
        v2_display_text(6, label_y + 13, s.rf_band, 3, V2_WHITE);   // centred on the icon
        v2_display_text(100, label_y, "ANT", 1, V2_G3);
        if (module_ok) {
            draw_antenna_icon(ANT_ICON_X, ANT_ICON_Y, s.rf_ant,
                              (int)((now_ms() / motion_dur(V2_UI_ANT_STEP_MS)) % 3));
        } else {
            v2_display_fill(100, 86, 32, 2, V2_WHITE);   // "--" placeholder
        }
    }

    char buf[24];
    if (s.monitor) {
        // Forwarding mode: TX power and battery voltage under the two link
        // columns (x=6 under RSSI, x=86 under LQ).
        const bool live = module_ok && link_fresh();
        const int ty = 102;
        const int vy = 112;
        v2_display_text(6, ty, "POWER", 1, V2_G3);
        v2_display_text(86, ty, "BAT", 1, V2_G3);

        const bool pwr_ok = live && s.link.tx_power <= 8;
        const char *pwr = live ? crsf_power_text(s.link.tx_power) : "--";
        v2_display_text(6, vy, pwr, 2, pwr_ok ? V2_WHITE : V2_G3);

        const bool batt_ok = module_ok &&
                             tlm_fresh(s.tlm.battery.valid,
                                       s.tlm.battery.last_tick);
        if (batt_ok) {
            const int16_t dv = s.tlm.battery.voltage_dv;
            const int av = dv < 0 ? -(int)dv : (int)dv;
            snprintf(buf, sizeof(buf), "%s%d.%d", dv < 0 ? "-" : "",
                     av / 10, av % 10);
        } else {
            strcpy(buf, "--");
        }
        v2_display_text(86, vy, buf, 2, batt_ok ? V2_WHITE : V2_G3);
    } else {
        snprintf(buf, sizeof(buf), "FW %u.%u.%u", s.status.fw_major, s.status.fw_minor,
                 s.status.fw_revision);
        v2_display_text(6, 108, buf, 1, V2_G3);
        format_baud(buf, sizeof(buf), crsf_driver_get_current_baudrate());
        char baud_line[32];
        snprintf(baud_line, sizeof(baud_line), "BAUD %s", buf);
        v2_display_text(6, 120, baud_line, 1, V2_G3);
    }

    // white model box runs the full screen height
    v2_display_fill(150, 0, 90, LCD_V_RES, V2_WHITE);
    if (module_ok) {
        snprintf(buf, sizeof(buf), "%02u", (unsigned)(crsf_driver_get_model_id() % 64));
    } else {
        strcpy(buf, "--");
    }
    // MODEL label and number use the same format/layout as settings mode.
    // Label 2x (58x14, y=12..25) and number 6x (66x42, y=38..79) are uniform
    // font scales; equal 12 px gaps sit above and below the number
    // (status/PRESS block starts at y=92).
    box_text(150, 90, 12, "MODEL", 2, V2_BG);
    const int ms = 6;
    box_text(150, 90, 38, buf, ms, module_ok ? V2_ORANGE : V2_G3);
    if (s.monitor) {
        // Forwarding mode: current ELRS state only, uppercase, with the normal
        // 2x font (10x14 glyphs). The first line starts at y=92 so the model
        // number keeps equal 12 px gaps above and below. Long state names wrap
        // after a hyphen so they fit the 90 px box without a narrow font.
        const bool elrs_fresh =
            s.elrs.valid &&
            (TickType_t)(xTaskGetTickCount() - s.elrs.last_tick) <
                pdMS_TO_TICKS(3000);
        const char *line1;
        const char *line2 = NULL;
        bool state_on;
        if (!elrs_fresh) {
            line1 = "UNCON-";
            line2 = "NECTED";
            state_on = false;
        } else if (s.elrs.armed) {
            line1 = "ARMED";
            state_on = true;
        } else if (s.elrs.model_mismatch) {
            line1 = "MIS-";
            line2 = "MATCH";
            state_on = true;
        } else if (s.elrs.connected) {
            line1 = "CON-";
            line2 = "NECTED";
            state_on = true;
        } else {
            line1 = "UNCON-";
            line2 = "NECTED";
            state_on = false;
        }
        const v2_color_t state_color = state_on ? V2_ORANGE : V2_G3;
        const int w1 = v2_display_text_width(line1, 2);
        v2_display_text(150 + (90 - w1) / 2, 92, line1, 2, state_color);
        if (line2 != NULL) {
            const int w2 = v2_display_text_width(line2, 2);
            v2_display_text(150 + (90 - w2) / 2, 110, line2, 2, state_color);
        }
    } else {
        // Settings mode: model number is selectable. PRESS block starts at
        // y=92 to match the 12 px gap below the model number.
        box_text(150, 90, 92, "PRESS", 1, V2_BG);
        box_text(150, 90, 104, "TO", 1, V2_BG);
        box_text(150, 90, 116, "SELECT", 1, V2_BG);
    }
}

// ---------------------------------------------------------------- telemetry pages

static bool tlm_fresh(bool valid, TickType_t tick)
{
    return valid &&
           (TickType_t)(xTaskGetTickCount() - tick) < pdMS_TO_TICKS(V2_UI_STALE_MS);
}

static bool elrs_status_fresh(void)
{
    return s.elrs.valid &&
           (TickType_t)(xTaskGetTickCount() - s.elrs.last_tick) <
               pdMS_TO_TICKS(3000);
}

static void tlm_header(const char *title, int idx)
{
    v2_display_fill(5, 6, 7, 7, V2_ORANGE);
    v2_display_text(16, 2, title, 2, V2_WHITE);
    char pos[16];
    snprintf(pos, sizeof(pos), "%d/%d", idx + 1, MONITOR_TLM_PAGE_COUNT);
    v2_display_text_right(236, 2, pos, 2, V2_G3);
    v2_display_hline(0, HDR_H - 1, LCD_H_RES, V2_G1);
}

static void tlm_card(int x, int y, int w, int h)
{
    v2_display_fill(x, y, w, h, V2_PANEL);
    v2_display_rect(x, y, w, h, V2_G1);
}

static void draw_segbar(int x, int y, int w, int h, int pct, int segs,
                        v2_color_t color)
{
    if (segs <= 0) {
        return;
    }
    const int gap = w >= 200 ? 3 : 2;
    const int sw = (w - gap * (segs - 1)) / segs;
    if (sw <= 0) {
        return;
    }
    if (pct < 0) {
        pct = 0;
    }
    if (pct > 100) {
        pct = 100;
    }
    for (int i = 0; i < segs; i++) {
        const int sx = x + i * (sw + gap);
        v2_display_fill(sx, y, sw, h, V2_G1);
        const int lo = i * 100 / segs;
        const int hi = (i + 1) * 100 / segs;
        if (pct >= hi) {
            v2_display_fill(sx, y, sw, h, color);
        } else if (pct > lo) {
            const int fw = sw * (pct - lo) / (hi - lo);
            if (fw > 0) {
                v2_display_fill(sx, y, fw, h, color);
            }
        }
    }
}

static void fmt_age_ticks(TickType_t tick, char *out, size_t len)
{
    if (tick == 0) {
        snprintf(out, len, "--");
        return;
    }
    const uint32_t age_ms =
        (uint32_t)(xTaskGetTickCount() - tick) * portTICK_PERIOD_MS;
    if (age_ms < 1000) {
        snprintf(out, len, "%lums", (unsigned long)age_ms);
    } else if (age_ms < 10000) {
        snprintf(out, len, "%lu.%lus", (unsigned long)(age_ms / 1000),
                 (unsigned long)((age_ms % 1000) / 100));
    } else {
        snprintf(out, len, "%lus", (unsigned long)(age_ms / 1000));
    }
}

static void fmt_signed_deci(int16_t v, const char *unit, char *out, size_t len)
{
    const int av = v < 0 ? -(int)v : (int)v;
    snprintf(out, len, "%s%d.%d%s", v < 0 ? "-" : "", av / 10, av % 10, unit);
}

static void fmt_angle_deg(int16_t rad_x10000, char *out, size_t len)
{
    const int64_t num = (int64_t)rad_x10000 * 57296;
    int64_t t = num >= 0 ? (num + 500000) / 1000000
                         : (num - 500000) / 1000000;
    const bool neg = t < 0;
    if (neg) {
        t = -t;
    }
    snprintf(out, len, "%s%u.%u", neg ? "-" : "", (unsigned)(t / 10),
             (unsigned)(t % 10));
}

static void fmt_coord(int32_t v, char *out, size_t len)
{
    int64_t a = v < 0 ? -(int64_t)v : (int64_t)v;
    a = (a + 50) / 100;   // 1e-7 deg -> rounded 1e-5 deg
    const bool neg = v < 0 && a != 0;
    snprintf(out, len, "%s%lu.%05lu", neg ? "-" : "",
             (unsigned long)(a / 100000), (unsigned long)(a % 100000));
}

static void fmt_rssi(uint8_t v, bool fresh, char *out, size_t len)
{
    if (fresh && v > 0) {
        snprintf(out, len, "-%u", (unsigned)v);
    } else {
        strcpy(out, "---");
    }
}

/* ---- telemetry pages in the ELRS idiom ---------------------------------- */

static void draw_tlm_link_elrs(void)
{
    clear_page();
    const bool fresh = link_fresh();
    elrs_header("Link stats", "1/6", fresh);

    /* uplink / downlink LQ as two accent-framed hero numbers */
    char num[16];
    for (int i = 0; i < 2; i++) {
        const int x = 4 + i * 118;
        const int w = 112;
        const int lq = fresh ? (i == 0 ? (int)s.link.uplink_lq
                                       : (int)s.link.downlink_lq)
                             : -1;
        v2_display_fill(x, 22, w, 44, V2_BG);
        v2_display_rect(x, 22, w, 44, lq >= 0 ? V2_ORANGE : V2_G1);
        v2_display_text(x + 5, 25, i == 0 ? "UPLINK" : "DOWNLINK", 1, V2_G3);
        if (lq >= 0) {
            snprintf(num, sizeof(num), "%d", lq);
        } else {
            strcpy(num, "---");
        }
        v2_display_text(x + 5, 35, num, 4, lq >= 0 ? V2_ORANGE : V2_G3);
        v2_display_text_right(x + w - 6, 44, "LQ", 1, V2_G3);
        draw_segbar(x + 5, 59, w - 10, 4, lq, 10, V2_ORANGE);
    }

    char a1[8], a2[8], dr[8], usn[8], dsn[8];
    fmt_rssi(s.link.uplink_rssi1, fresh, a1, sizeof(a1));
    fmt_rssi(s.link.uplink_rssi2, fresh, a2, sizeof(a2));
    fmt_rssi(s.link.downlink_rssi, fresh, dr, sizeof(dr));
    if (fresh) {
        snprintf(usn, sizeof(usn), "%+d", (int)s.link.uplink_snr);
        snprintf(dsn, sizeof(dsn), "%+d", (int)s.link.downlink_snr);
    } else {
        strcpy(usn, "---");
        strcpy(dsn, "---");
    }
    char pair[32];
    snprintf(pair, sizeof(pair), "%s / %s", a1, a2);
    elrs_row(72, "A1/A2", pair, false, false, 0);
    elrs_rule(72 + ELRS_ROW_H - 1);
    snprintf(pair, sizeof(pair), "%s %s/%s", dr, usn, dsn);
    elrs_row(87, "RSSI", pair, false, false, 0);
    elrs_rule(87 + ELRS_ROW_H - 1);
    if (fresh) {
        snprintf(pair, sizeof(pair), "%u / %s", (unsigned)s.link.rf_mode,
                 crsf_power_text(s.link.tx_power));
    } else {
        strcpy(pair, "---");
    }
    elrs_row(102, "Mode", pair, false, false, 0);
    elrs_hint("LR PAGE", "UP ABOUT");
    draw_toast();
}

static void draw_tlm_battery_elrs(void)
{
    clear_page();
    const crsf_battery_t *b = &s.tlm.battery;
    const bool fresh = tlm_fresh(b->valid, b->last_tick);
    elrs_header("Battery", "2/6", fresh);
    char val[32];

    if (fresh) {
        fmt_signed_deci(b->voltage_dv, "V", val, sizeof(val));
    } else {
        strcpy(val, "---");
    }
    elrs_row(ELRS_ROW_Y(0), "Voltage", val, false, false, 0);
    elrs_rule(ELRS_ROW_Y(0) + ELRS_ROW_H - 1);

    if (fresh && b->remaining_pct <= 100) {
        snprintf(val, sizeof(val), "%u%%", (unsigned)b->remaining_pct);
    } else {
        strcpy(val, "--");
    }
    elrs_row(ELRS_ROW_Y(1), "Remain", val, false, false, 0);
    elrs_rule(ELRS_ROW_Y(1) + ELRS_ROW_H - 1);

    const crsf_cells_t *c = &s.tlm.cells;
    const bool cfresh = tlm_fresh(c->valid, c->last_tick) && c->cell_count > 0;
    if (cfresh) {
        snprintf(val, sizeof(val), "%uS", (unsigned)c->cell_count);
    } else {
        strcpy(val, "---");
    }
    elrs_row(ELRS_ROW_Y(2), "Cells", val, false, false, 0);
    elrs_rule(ELRS_ROW_Y(2) + ELRS_ROW_H - 1);

    if (fresh) {
        fmt_signed_deci(b->current_da, "A", val, sizeof(val));
    } else {
        strcpy(val, "---");
    }
    elrs_row(ELRS_ROW_Y(3), "Current", val, false, false, 0);
    elrs_rule(ELRS_ROW_Y(3) + ELRS_ROW_H - 1);

    if (fresh) {
        snprintf(val, sizeof(val), "%lu mAh", (unsigned long)b->capacity_mah);
    } else {
        strcpy(val, "---");
    }
    elrs_row(ELRS_ROW_Y(4), "Used", val, false, false, 0);

    const int pct = (fresh && b->remaining_pct <= 100)
                        ? (int)b->remaining_pct
                        : -1;
    draw_segbar(6, 102, 228, 6, pct, 10,
                (pct >= 0 && pct <= 20) ? V2_RED : V2_ORANGE);
    elrs_hint("LR PAGE", "UP ABOUT");
    draw_toast();
}

static void draw_tlm_channels_elrs(void)
{
    clear_page();
    const bool fresh =
        s.mon.channels_valid && tlm_fresh(true, s.mon.channels_tick);
    elrs_header("Channels", "3/6", fresh);

    if (s.ch_numeric) {
        char buf[8];
        for (int idx = 0; idx < CRSF_CHANNELS_COUNT; idx++) {
            const int col = idx % 4;
            const int row = idx / 4;
            const int x = 6 + col * 58;
            const int y = 24 + row * 22;
            snprintf(buf, sizeof(buf), "CH%d", idx + 1);
            v2_display_text(x, y + 4, buf, 1, V2_G3);
            if (fresh) {
                snprintf(buf, sizeof(buf), "%u", (unsigned)s.mon.channels[idx]);
            } else {
                strcpy(buf, "---");
            }
            v2_display_text_right(x + 50, y, buf, 2,
                                  fresh ? V2_ORANGE : V2_G3);
        }
        elrs_hint("LR PAGE", "OK BARS");
        draw_toast();
        return;
    }

    /* 16 vertical bars: 16 * 12 + 15 * 2 = 222 px, centred (x = 9..230). */
    const int top = 24;
    const int h = 84;
    const int w = 12;
    const int gap = 2;
    const int x0 = 9;
    for (int i = 0; i < CRSF_CHANNELS_COUNT; i++) {
        const int x = x0 + i * (w + gap);
        v2_display_fill(x, top, w, h, V2_G1);
        if (fresh) {
            int v = (int)s.mon.channels[i];
            if (v < 172) {
                v = 172;
            }
            if (v > 1811) {
                v = 1811;
            }
            const int pct = (v - 172) * 100 / (1811 - 172);
            const int fh = (pct * h + 50) / 100;
            if (fh > 0) {
                v2_display_fill(x, top + h - fh, w, fh, V2_ORANGE);
            }
        }
        char num[4];
        snprintf(num, sizeof(num), "%d", i + 1);
        const int nw = v2_display_text_width_stretch(num, 1);
        v2_display_text_stretch(x + (w - nw) / 2, 111, num, 1, 1, V2_G3);
    }
    elrs_hint("LR PAGE", "OK VALUES");
    draw_toast();
}

static void draw_tlm_gps_elrs(void)
{
    clear_page();
    const crsf_gps_t *g = &s.tlm.gps;
    const bool fresh = tlm_fresh(g->valid, g->last_tick);
    elrs_header("GPS", "4/6", fresh);
    char buf[32];

    if (fresh) {
        fmt_coord(g->latitude, buf, sizeof(buf));
    } else {
        strcpy(buf, "---");
    }
    elrs_row(ELRS_ROW_Y(0), "Latitude", buf, false, false, 0);
    elrs_rule(ELRS_ROW_Y(0) + ELRS_ROW_H - 1);
    if (fresh) {
        fmt_coord(g->longitude, buf, sizeof(buf));
    } else {
        strcpy(buf, "---");
    }
    elrs_row(ELRS_ROW_Y(1), "Longitude", buf, false, false, 0);
    elrs_rule(ELRS_ROW_Y(1) + ELRS_ROW_H - 1);

    const int cols[4] = { 6, 62, 122, 180 };
    static const char *const labs[4] = { "SAT", "ALT", "SPD", "HDG" };
    for (int i = 0; i < 4; i++) {
        v2_display_text(cols[i], 56, labs[i], 1, V2_G3);
    }
    if (fresh) {
        snprintf(buf, sizeof(buf), "%u", (unsigned)g->satellites);
        v2_display_text(cols[0], 66, buf, 2, V2_ORANGE);
        snprintf(buf, sizeof(buf), "%dm", (int)g->altitude - 1000);
        v2_display_text_clip(cols[1], 66, cols[2] - 2, buf, 2, V2_ORANGE);
        snprintf(buf, sizeof(buf), "%u.%u", (unsigned)(g->groundspeed / 10),
                 (unsigned)(g->groundspeed % 10));
        v2_display_text_clip(cols[2], 66, cols[3] - 2, buf, 2, V2_ORANGE);
        unsigned hdg = ((unsigned)g->heading + 50) / 100;
        if (hdg >= 360) {
            hdg %= 360;
        }
        snprintf(buf, sizeof(buf), "%03u", hdg);
        v2_display_text(cols[3], 66, buf, 2, V2_ORANGE);
    } else {
        for (int i = 0; i < 4; i++) {
            v2_display_text(cols[i], 66, "---", 2, V2_G3);
        }
    }

    elrs_rule(90);
    const crsf_gps_time_t *t = &s.tlm.gps_time;
    if (tlm_fresh(t->valid, t->last_tick)) {
        char date[16], time[16];
        snprintf(date, sizeof(date), "%04d-%02u-%02u", (int)t->year,
                 (unsigned)t->month, (unsigned)t->day);
        snprintf(time, sizeof(time), "%02u:%02u:%02u", (unsigned)t->hour,
                 (unsigned)t->minute, (unsigned)t->second);
        v2_display_text(6, 98, date, 2, V2_G3);
        v2_display_text_right(234, 98, time, 2, V2_ORANGE);
    } else {
        v2_display_text_center(98, "NO GPS TIME", 1, V2_G3);
    }
    elrs_hint("LR PAGE", "UP ABOUT");
    draw_toast();
}

static void draw_tlm_attitude_elrs(void)
{
    clear_page();
    const crsf_attitude_t *a = &s.tlm.attitude;
    const bool afresh = tlm_fresh(a->valid, a->last_tick);
    elrs_header("Attitude", "5/6", afresh);
    char buf[16];
    const char *labels[3] = { "Pitch", "Roll", "Yaw" };
    const int16_t vals[3] = { a->pitch, a->roll, a->yaw };
    for (int i = 0; i < 3; i++) {
        const int y = 24 + i * 22;
        v2_display_text(6, y + 4, labels[i], 1, V2_WHITE);
        if (afresh) {
            fmt_angle_deg(vals[i], buf, sizeof(buf));
        } else {
            strcpy(buf, "---");
        }
        v2_display_text_right(234, y, buf, 2, afresh ? V2_ORANGE : V2_G3);
        if (i < 2) {
            elrs_rule(y + 18);
        }
    }

    const crsf_flight_mode_t *m = &s.tlm.flight_mode;
    const bool mfresh = tlm_fresh(m->valid, m->last_tick);
    char mode[20];
    bool has_mode = false;
    if (mfresh) {
        strncpy(mode, m->mode, sizeof(mode) - 1);
        mode[sizeof(mode) - 1] = '\0';
        size_t ml = strlen(mode);
        while (ml > 0 && (mode[ml - 1] == ' ' || mode[ml - 1] == '\r' ||
                          mode[ml - 1] == '\n')) {
            mode[--ml] = '\0';
        }
        has_mode = ml > 0;
    }
    const int by = 92;
    v2_display_fill(6, by, LCD_H_RES - 12, 26, V2_BG);
    v2_display_rect(6, by, LCD_H_RES - 12, 26, mfresh ? V2_ORANGE : V2_G1);
    v2_display_text(10, by + 3, "FLIGHT MODE", 1, V2_G3);
    v2_display_text_clip(10, by + 12, LCD_H_RES - 8, has_mode ? mode : "---", 2,
                         has_mode ? V2_ORANGE : V2_G3);
    elrs_hint("LR PAGE", "UP ABOUT");
    draw_toast();
}

static void draw_tlm_monitor_elrs(void)
{
    clear_page();
    const bool module_ok = s.status.connected;
    const bool efresh = elrs_status_fresh();
    elrs_header("Monitor", "6/6", module_ok);
    char pair[48];

    if (module_ok && s.status.device_info_ready) {
        snprintf(pair, sizeof(pair), "ONLINE %u.%u.%u",
                 (unsigned)s.status.fw_major, (unsigned)s.status.fw_minor,
                 (unsigned)s.status.fw_revision);
    } else {
        strcpy(pair, module_ok ? "ONLINE" : "OFFLINE");
    }
    elrs_row(ELRS_ROW_Y(0), "Device", pair, false, false, 0);
    elrs_rule(ELRS_ROW_Y(0) + ELRS_ROW_H - 1);

    bool active = false;
    const char *st = elrs_monitor_state(&active);
    elrs_row(ELRS_ROW_Y(1), "RX link", st, false, false, 0);
    elrs_rule(ELRS_ROW_Y(1) + ELRS_ROW_H - 1);

    char mid[8];
    if (module_ok) {
        snprintf(mid, sizeof(mid), "%02u",
                 (unsigned)(crsf_driver_get_model_id() % 64));
    } else {
        strcpy(mid, "--");
    }
    if (efresh) {
        snprintf(pair, sizeof(pair), "%s %u/%u", mid,
                 (unsigned)s.elrs.pkts_good, (unsigned)s.elrs.pkts_bad);
    } else {
        snprintf(pair, sizeof(pair), "%s ---", mid);
    }
    elrs_row(ELRS_ROW_Y(2), "Model", pair, false, false, 0);
    elrs_rule(ELRS_ROW_Y(2) + ELRS_ROW_H - 1);

    snprintf(pair, sizeof(pair), "%lu %lu/s",
             (unsigned long)s.mon.radio_frames, (unsigned long)s.radio_fps);
    elrs_row(ELRS_ROW_Y(3), "Radio", pair, false, false, 0);
    elrs_rule(ELRS_ROW_Y(3) + ELRS_ROW_H - 1);

    snprintf(pair, sizeof(pair), "%lu %lu/s",
             (unsigned long)s.mon.module_frames, (unsigned long)s.module_fps);
    elrs_row(ELRS_ROW_Y(4), "Module", pair, false, false, 0);
    elrs_rule(ELRS_ROW_Y(4) + ELRS_ROW_H - 1);

    char ar[12], am[12], last[28];
    fmt_age_ticks(s.mon.last_radio_tick, ar, sizeof(ar));
    fmt_age_ticks(s.mon.last_module_tick, am, sizeof(am));
    snprintf(last, sizeof(last), "R %s M %s", ar, am);
    elrs_row(ELRS_ROW_Y(5), "Last", last, false, false, 0);

    char crc[24];
    snprintf(crc, sizeof(crc), "CRC %lu  OTH %lu",
             (unsigned long)s.mon.crc_errors,
             (unsigned long)s.mon.other_frames);
    elrs_hint(crc, "LR PAGE");
    draw_toast();
}

static void draw_tlm_link(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_tlm_link_elrs();
        return;
    }
    clear_page();
    tlm_header("LINK STATS", 0);

    const bool fresh = link_fresh();
    const int lq[2] = {
        fresh ? (int)s.link.uplink_lq : -1,
        fresh ? (int)s.link.downlink_lq : -1,
    };
    char num[16];
    for (int i = 0; i < 2; i++) {
        const int x = 6 + i * 117;
        tlm_card(x, 21, 111, 58);
        v2_display_text(x + 6, 23, i == 0 ? "UPLINK" : "DOWNLINK", 2, V2_G3);
        if (lq[i] >= 0) {
            snprintf(num, sizeof(num), "%d", lq[i]);
        } else {
            strcpy(num, "---");
        }
        v2_display_text(x + 6, 38, num, 4, lq[i] >= 0 ? V2_WHITE : V2_G3);
        v2_display_text_right(x + 105, 46, "LQ", 2, V2_G3);
        draw_segbar(x + 6, 69, 99, 6, lq[i], 10, V2_ORANGE);
    }

    char a1[8], a2[8], dr[8], usn[8], dsn[8];
    fmt_rssi(s.link.uplink_rssi1, fresh, a1, sizeof(a1));
    fmt_rssi(s.link.uplink_rssi2, fresh, a2, sizeof(a2));
    fmt_rssi(s.link.downlink_rssi, fresh, dr, sizeof(dr));
    if (fresh) {
        snprintf(usn, sizeof(usn), "%+d", (int)s.link.uplink_snr);
        snprintf(dsn, sizeof(dsn), "%+d", (int)s.link.downlink_snr);
    } else {
        strcpy(usn, "---");
        strcpy(dsn, "---");
    }

    const int act = fresh ? (int)s.link.active_antenna : -1;
    v2_display_text(6, 81, "A1", 2, act == 0 ? V2_ORANGE : V2_G3);
    v2_display_text_right(114, 81, a1, 2,
                          fresh && s.link.uplink_rssi1 > 0 ? V2_WHITE : V2_G3);
    v2_display_text(124, 81, "A2", 2, act > 0 ? V2_ORANGE : V2_G3);
    v2_display_text_right(234, 81, a2, 2,
                          fresh && s.link.uplink_rssi2 > 0 ? V2_WHITE : V2_G3);

    v2_display_text(6, 99, "RSSI", 2, V2_G3);
    v2_display_text_right(114, 99, dr, 2,
                          fresh && s.link.downlink_rssi > 0 ? V2_WHITE : V2_G3);
    v2_display_text(124, 99, "SNR", 2, V2_G3);
    if (fresh) {
        const int ws = v2_display_text_width("/", 2);
        int wu = v2_display_text_width(usn, 2);
        int wd = v2_display_text_width(dsn, 2);
        int total = wu + 2 + ws + 2 + wd;
        if (total > 70) {
            // Fallback without '+' signs so two-digit SNRs still fit.
            snprintf(usn, sizeof(usn), "%d", (int)s.link.uplink_snr);
            snprintf(dsn, sizeof(dsn), "%d", (int)s.link.downlink_snr);
            wu = v2_display_text_width(usn, 2);
            wd = v2_display_text_width(dsn, 2);
            total = wu + 2 + ws + 2 + wd;
        }
        int x = 234 - total;
        if (x < 164) {
            x = 164;
        }
        v2_display_text(x, 99, usn, 2, V2_WHITE);
        x += wu + 2;
        v2_display_text(x, 99, "/", 2, V2_G3);
        x += ws + 2;
        v2_display_text(x, 99, dsn, 2, V2_WHITE);
    } else {
        v2_display_text_right(234, 99, "---", 2, V2_G3);
    }

    v2_display_text(6, 117, "MODE", 2, V2_G3);
    if (fresh) {
        snprintf(num, sizeof(num), "%u", (unsigned)s.link.rf_mode);
    } else {
        strcpy(num, "---");
    }
    v2_display_text_right(114, 117, num, 2, fresh ? V2_WHITE : V2_G3);
    v2_display_text(124, 117, "PWR", 2, V2_G3);
    v2_display_text_right(234, 117,
                          fresh ? crsf_power_text(s.link.tx_power) : "---", 2,
                          fresh ? V2_WHITE : V2_G3);
    draw_toast();
}

static void draw_tlm_battery(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_tlm_battery_elrs();
        return;
    }
    clear_page();
    tlm_header("BATTERY", 1);

    const crsf_battery_t *b = &s.tlm.battery;
    const bool fresh = tlm_fresh(b->valid, b->last_tick);
    char buf[32];

    v2_display_text(6, 26, "VOLTAGE", 2, V2_G3);
    v2_display_text_right(234, 26, "REMAIN", 2, V2_G3);

    if (fresh) {
        fmt_signed_deci(b->voltage_dv, "", buf, sizeof(buf));
    } else {
        strcpy(buf, "---");
    }
    v2_display_text(6, 46, buf, 4, fresh ? V2_WHITE : V2_G3);
    if (fresh) {
        const int vw = v2_display_text_width(buf, 4);
        v2_display_text(6 + vw + 4, 60, "V", 2, V2_G3);
    }

    int pct = -1;
    if (fresh && b->remaining_pct <= 100) {
        pct = b->remaining_pct;
        snprintf(buf, sizeof(buf), "%d%%", pct);
        v2_display_text_right(234, 46, buf, 4, V2_WHITE);
    } else {
        // 0xFF is commonly sent for "no remaining estimate".
        v2_display_text_right(234, 46, "--", 4, V2_G3);
    }
    draw_segbar(6, 80, 228, 8, pct, 10,
                pct >= 0 && pct <= 20 ? V2_RED : V2_ORANGE);

    // Bottom row: CELLS (cell count only), CURRENT and USED side by side.
    v2_display_text(6, 94, "CELLS", 2, V2_G3);
    v2_display_text(76, 94, "CURRENT", 2, V2_G3);
    v2_display_text(170, 94, "USED", 2, V2_G3);

    const crsf_cells_t *c = &s.tlm.cells;
    const bool cfresh = tlm_fresh(c->valid, c->last_tick) && c->cell_count > 0;
    if (cfresh) {
        snprintf(buf, sizeof(buf), "%uS", (unsigned)c->cell_count);
    } else {
        strcpy(buf, "---");
    }
    const int cw = v2_display_text_width(buf, 2);
    v2_display_text(35 - cw / 2, 114, buf, 2, cfresh ? V2_WHITE : V2_G3);

    if (fresh) {
        fmt_signed_deci(b->current_da, "", buf, sizeof(buf));
    } else {
        strcpy(buf, "---");
    }
    const int vw = v2_display_text_width(buf, 2);
    const int uw = fresh ? v2_display_text_width("A", 2) : 0;
    const int ugap = fresh ? 3 : 0;
    const int ctot = vw + ugap + uw;
    const int cx = 76 + (82 - ctot) / 2;
    v2_display_text(cx, 114, buf, 2, fresh ? V2_WHITE : V2_G3);
    if (fresh) {
        v2_display_text(cx + vw + ugap, 114, "A", 2, V2_G3);
    }

    if (fresh) {
        snprintf(buf, sizeof(buf), "%lu", (unsigned long)b->capacity_mah);
    } else {
        strcpy(buf, "---");
    }
    if (fresh) {
        const int mw = v2_display_text_width(buf, 2);
        const int mu = v2_display_text_width("mAh", 2);
        const int x = 234 - (mw + 3 + mu);
        v2_display_text(x, 114, buf, 2, V2_WHITE);
        v2_display_text(x + mw + 3, 114, "mAh", 2, V2_G3);
    } else {
        const int mw = v2_display_text_width("---", 2);
        v2_display_text(170 + (46 - mw) / 2, 114, "---", 2, V2_G3);
    }
    draw_toast();
}

static void draw_tlm_channels_bars(bool fresh)
{
    // 16 vertical bars: 16 * 12 + 15 * 2 = 222 px, centred (x = 9..230).
    const int top = 26;
    const int h = 90;   // bars span y = 26..115
    const int w = 12;
    const int gap = 2;
    const int x0 = 9;
    for (int i = 0; i < CRSF_CHANNELS_COUNT; i++) {
        const int x = x0 + i * (w + gap);
        v2_display_fill(x, top, w, h, V2_G1);
        if (fresh) {
            int v = (int)s.mon.channels[i];
            if (v < 172) {
                v = 172;
            }
            if (v > 1811) {
                v = 1811;
            }
            const int pct = (v - 172) * 100 / (1811 - 172);
            const int fh = (pct * h + 50) / 100;
            if (fh > 0) {
                v2_display_fill(x, top + h - fh, w, fh, V2_ORANGE);
            }
        }
        // Channel numbers share one baseline row under the bars; the native
        // 5x7 one-pixel-wide font (11 px for two digits) fits the 14 px pitch.
        char num[4];
        snprintf(num, sizeof(num), "%d", i + 1);
        const int nw = v2_display_text_width_stretch(num, 1);
        const int nx = x + (w - nw) / 2;
        v2_display_text_stretch(nx, 122, num, 1, 1, V2_G3);
    }
}

static void draw_tlm_channels_values(bool fresh)
{
    char buf[8];
    for (int idx = 0; idx < CRSF_CHANNELS_COUNT; idx++) {
        const int col = idx % 4;
        const int row = idx / 4;
        const int x = 6 + col * 58;
        const int y = 25 + row * 27;
        snprintf(buf, sizeof(buf), "CH%d", idx + 1);
        v2_display_text(x, y, buf, 1, V2_G3);
        if (fresh) {
            snprintf(buf, sizeof(buf), "%u", (unsigned)s.mon.channels[idx]);
        } else {
            strcpy(buf, "---");
        }
        v2_display_text(x, y + 10, buf, 2, fresh ? V2_WHITE : V2_G3);
    }
}

static void draw_tlm_channels(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_tlm_channels_elrs();
        return;
    }
    clear_page();
    tlm_header("CHANNELS", 2);

    const bool fresh =
        s.mon.channels_valid && tlm_fresh(true, s.mon.channels_tick);
    if (s.ch_numeric) {
        draw_tlm_channels_values(fresh);
    } else {
        draw_tlm_channels_bars(fresh);
    }
    draw_toast();
}

static void draw_tlm_gps(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_tlm_gps_elrs();
        return;
    }
    clear_page();
    tlm_header("GPS", 3);

    const crsf_gps_t *g = &s.tlm.gps;
    const bool fresh = tlm_fresh(g->valid, g->last_tick);
    char buf[32];

    v2_display_text(6, 26, "LAT", 2, V2_G3);
    v2_display_text(6, 49, "LON", 2, V2_G3);
    if (fresh) {
        fmt_coord(g->latitude, buf, sizeof(buf));
    } else {
        strcpy(buf, "---");
    }
    v2_display_text_right(234, 22, buf, 3, fresh ? V2_WHITE : V2_G3);
    if (fresh) {
        fmt_coord(g->longitude, buf, sizeof(buf));
    } else {
        strcpy(buf, "---");
    }
    v2_display_text_right(234, 45, buf, 3, fresh ? V2_WHITE : V2_G3);
    v2_display_hline(6, 68, 228, V2_G1);

    const int cols[4] = {6, 56, 130, 192};
    v2_display_text(cols[0], 74, "SAT", 2, V2_G3);
    v2_display_text(cols[1], 74, "ALT", 2, V2_G3);
    v2_display_text(cols[2], 74, "SPD", 2, V2_G3);
    v2_display_text(cols[3], 74, "HDG", 2, V2_G3);
    if (fresh) {
        snprintf(buf, sizeof(buf), "%u", (unsigned)g->satellites);
        v2_display_text(cols[0], 91, buf, 2, V2_WHITE);
        snprintf(buf, sizeof(buf), "%dm", (int)g->altitude - 1000);
        v2_display_text(cols[1], 91, buf, 2, V2_WHITE);
        snprintf(buf, sizeof(buf), "%u.%u",
                 (unsigned)(g->groundspeed / 10),
                 (unsigned)(g->groundspeed % 10));
        v2_display_text(cols[2], 91, buf, 2, V2_WHITE);
        unsigned hdg = ((unsigned)g->heading + 50) / 100;
        if (hdg >= 360) {
            hdg %= 360;
        }
        snprintf(buf, sizeof(buf), "%03u", hdg);
        v2_display_text(cols[3], 91, buf, 2, V2_WHITE);
    } else {
        for (int i = 0; i < 4; i++) {
            v2_display_text(cols[i], 91, "---", 2, V2_G3);
        }
    }

    const crsf_gps_time_t *t = &s.tlm.gps_time;
    const bool tfresh = tlm_fresh(t->valid, t->last_tick);
    if (tfresh) {
        char date[16], time[16];
        snprintf(date, sizeof(date), "%04d-%02u-%02u", (int)t->year,
                 (unsigned)t->month, (unsigned)t->day);
        snprintf(time, sizeof(time), "%02u:%02u:%02u", (unsigned)t->hour,
                 (unsigned)t->minute, (unsigned)t->second);
        v2_display_text(6, 117, date, 2, V2_G3);
        v2_display_text_right(234, 117, time, 2, V2_WHITE);
    } else {
        v2_display_text_center(117, "---", 2, V2_G3);
    }
    draw_toast();
}

static void draw_tlm_attitude(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_tlm_attitude_elrs();
        return;
    }
    clear_page();
    tlm_header("ATTITUDE", 4);

    const crsf_attitude_t *a = &s.tlm.attitude;
    const bool afresh = tlm_fresh(a->valid, a->last_tick);
    char buf[16];
    const char *labels[3] = {"PITCH", "ROLL", "YAW"};
    const int16_t vals[3] = {a->pitch, a->roll, a->yaw};
    for (int i = 0; i < 3; i++) {
        const int y = 22 + i * 23;
        v2_display_text(6, y + 4, labels[i], 2, V2_G3);
        if (afresh) {
            fmt_angle_deg(vals[i], buf, sizeof(buf));
        } else {
            strcpy(buf, "---");
        }
        v2_display_text_right(234, y, buf, 3, afresh ? V2_WHITE : V2_G3);
    }
    v2_display_hline(6, 91, 228, V2_G1);

    v2_display_text(6, 95, "FLIGHT MODE", 2, V2_G3);
    const crsf_flight_mode_t *m = &s.tlm.flight_mode;
    const bool mfresh = tlm_fresh(m->valid, m->last_tick);
    char mode[20];
    bool has_mode = false;
    if (mfresh) {
        strncpy(mode, m->mode, sizeof(mode) - 1);
        mode[sizeof(mode) - 1] = '\0';
        size_t ml = strlen(mode);
        while (ml > 0 && (mode[ml - 1] == ' ' || mode[ml - 1] == '\r' ||
                          mode[ml - 1] == '\n')) {
            mode[--ml] = '\0';
        }
        has_mode = ml > 0;
    }
    const char *shown = has_mode ? mode : "---";
    v2_display_text_clip(6, 110, 234, shown, 3, has_mode ? V2_WHITE : V2_G3);
    draw_toast();
}

static void draw_tlm_monitor(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_tlm_monitor_elrs();
        return;
    }
    clear_page();
    tlm_header("MONITOR", 5);

    const bool module_ok = s.status.connected;
    v2_display_text(6, 21, "MODULE", 2, V2_G3);
    const bool fw_ok = module_ok && s.status.device_info_ready;
    if (fw_ok) {
        char ver[16];
        snprintf(ver, sizeof(ver), "%u.%u.%u", (unsigned)s.status.fw_major,
                 (unsigned)s.status.fw_minor, (unsigned)s.status.fw_revision);
        const int vw = v2_display_text_width(ver, 2);
        v2_display_text_right(234, 21, ver, 2, V2_WHITE);
        v2_display_text_right(234 - vw - 8, 21, "ONLINE", 2, V2_ORANGE);
    } else {
        v2_display_text_right(234, 21, module_ok ? "ONLINE" : "OFFLINE", 2,
                              module_ok ? V2_ORANGE : V2_G3);
    }

    v2_display_text(6, 37, "RX LINK", 2, V2_G3);
    const bool efresh = elrs_status_fresh();
    const char *state = "UNCONNECTED";
    bool active = false;
    if (efresh) {
        if (s.elrs.armed) {
            state = "ARMED";
            active = true;
        } else if (s.elrs.model_mismatch) {
            state = "MISMATCH";
            active = true;
        } else if (s.elrs.connected) {
            state = "CONNECTED";
            active = true;
        }
    }
    v2_display_text_right(234, 37, state, 2, active ? V2_ORANGE : V2_G3);

    v2_display_text(6, 53, "MODEL", 2, V2_G3);
    char mid[8];
    if (module_ok) {
        snprintf(mid, sizeof(mid), "%02u",
                 (unsigned)(crsf_driver_get_model_id() % 64));
    } else {
        strcpy(mid, "--");
    }
    v2_display_text(6 + v2_display_text_width("MODEL", 2) + 8, 53, mid, 2,
                    module_ok ? V2_ORANGE : V2_G3);

    char pgood[8], pbad[8];
    if (efresh) {
        snprintf(pgood, sizeof(pgood), "%u", (unsigned)s.elrs.pkts_good);
        snprintf(pbad, sizeof(pbad), "%u", (unsigned)s.elrs.pkts_bad);
        const int wg = v2_display_text_width(pgood, 2);
        const int ws = v2_display_text_width("/", 2);
        const int wb = v2_display_text_width(pbad, 2);
        const int pvx = 234 - (wg + 2 + ws + 2 + wb);
        v2_display_text_right(pvx - 6, 53, "PKT", 2, V2_G3);
        v2_display_text(pvx, 53, pgood, 2, V2_WHITE);
        int x = pvx + wg + 2;
        v2_display_text(x, 53, "/", 2, V2_G3);
        x += ws + 2;
        v2_display_text(x, 53, pbad, 2, s.elrs.pkts_bad ? V2_RED : V2_G3);
    } else {
        const int pvx = 234 - v2_display_text_width("---", 2);
        v2_display_text_right(pvx - 6, 53, "PKT", 2, V2_G3);
        v2_display_text(pvx, 53, "---", 2, V2_G3);
    }

    v2_display_hline(6, 69, 228, V2_G1);

    char buf[48];
    snprintf(buf, sizeof(buf), "%lu %lu/s",
             (unsigned long)s.mon.radio_frames, (unsigned long)s.radio_fps);
    v2_display_text(6, 71, "RADIO", 2, V2_G3);
    v2_display_text_right(234, 71, buf, 2, V2_WHITE);
    snprintf(buf, sizeof(buf), "%lu %lu/s",
             (unsigned long)s.mon.module_frames,
             (unsigned long)s.module_fps);
    v2_display_text(6, 87, "MODULE", 2, V2_G3);
    v2_display_text_right(234, 87, buf, 2, V2_WHITE);

    snprintf(buf, sizeof(buf), "%lu", (unsigned long)s.mon.crc_errors);
    v2_display_text(6, 103, "CRC", 2, V2_G3);
    v2_display_text(6 + v2_display_text_width("CRC", 2) + 8, 103, buf, 2,
                    s.mon.crc_errors ? V2_RED : V2_WHITE);
    char oth[16];
    snprintf(oth, sizeof(oth), "%lu", (unsigned long)s.mon.other_frames);
    v2_display_text_right(234, 103, oth, 2, V2_WHITE);
    v2_display_text_right(234 - v2_display_text_width(oth, 2) - 8, 103, "OTH",
                          2, V2_G3);

    char ar[12], am[12];
    fmt_age_ticks(s.mon.last_radio_tick, ar, sizeof(ar));
    fmt_age_ticks(s.mon.last_module_tick, am, sizeof(am));
    snprintf(buf, sizeof(buf), "R %s M %s", ar, am);
    v2_display_text(6, 119, "LAST", 2, V2_G3);
    v2_display_text_right(234, 119, buf, 2, V2_G3);
    draw_toast();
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
    QK_LINK,    // Link Mode: Normal / MAVLink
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
    if (def->type == PARAM_FIELD_INFO) {
        return find_param_by_name_type_exact(def->name, def->type);
    }
    int16_t id = find_param_by_name_type(def->name, def->type);
    if (id < 0 && def->kind == QK_VTXB) {
        // ELRS 3.5 calls the VTX band row "Band" instead of "Band/Enable".
        // Match it exactly so the RF "Band" field can never be picked.
        id = find_param_by_name_type_exact("BAND", def->type);
    }
    return id;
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
            // ELRS 3.5 LR1121 labels spell the band out after the rate
            // ("250 Low Band", "500 2.4G", "333 Full 2.4G"); shorten those
            // to keep the row as compact as the 4.x labels.
            char *lb = strstr(opt, " Low Band");
            if (lb) {
                strcpy(lb, " LB");
            }
            char *g24 = strstr(opt, " 2.4G");
            if (g24) {
                strcpy(g24, " 2G");
            }
            char *full = strstr(opt, " Full");
            if (full) {
                // "500Hz Full" -> "500HzF": no space, so the compact unit
                // below still leaves the value at the common font scale.
                // Keep a trailing band marker: "200 Full Low Band" -> "200F LB".
                full[0] = 'F';
                if (full[5] != '\0') {
                    memmove(full + 1, full + 5, strlen(full + 5) + 1);
                } else {
                    full[1] = '\0';
                }
            }
            // "500Hz" -> "500~": '~' is the one-cell "Hz" ligature, so the
            // rate row keeps the same value font scale as the other rows.
            char *hz = strstr(opt, "Hz");
            if (hz) {
                hz[0] = '~';
                memmove(hz + 1, hz + 2, strlen(hz + 2) + 1);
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
            snprintf(out, n, "%s",
                     (strstr(opt, "Disabled") || name_equals_ci(opt, "Off"))
                         ? "OFF"
                         : opt);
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

// PACKET RATE's unit is pixel art rather than a font glyph: H in 3-px
// strokes (rows 0-8), one blank row, then a Z whose staircase diagonal
// actually reads as a Z (rows 10-20). 15 x 21 px, one character cell.
static void quick_draw_rate_unit(int x, int y, v2_color_t c)
{
    v2_display_fill(x, y, 3, 9, c);           // H left stem
    v2_display_fill(x + 12, y, 3, 9, c);      // H right stem
    v2_display_fill(x, y + 3, 15, 3, c);      // H crossbar
    v2_display_fill(x, y + 10, 15, 3, c);     // Z top bar
    static const uint8_t zx[5] = {12, 9, 6, 3, 0};
    for (int i = 0; i < 5; i++) {             // Z diagonal, 2-px thick
        v2_display_fill(x + zx[i], y + 13 + i, 3, 2, c);
    }
    v2_display_fill(x, y + 18, 15, 3, c);     // Z bottom bar
}

// Value text carrying the '~' rate unit: the unit is drawn by hand, the
// rest goes through the font. The unit still counts as one character cell,
// so the width/layout code above needs no special case.
static void quick_draw_value(int x, int y, int max_x, const char *val, int scale,
                             v2_color_t c)
{
    const char *u = strchr(val, '~');
    if (!u || scale != 3) {
        v2_display_text_clip(x, y, max_x, val, scale, c);
        return;
    }
    char head[24];
    size_t n = (size_t)(u - val);
    if (n >= sizeof(head)) {
        n = sizeof(head) - 1;
    }
    memcpy(head, val, n);
    head[n] = 0;
    v2_display_text_clip(x, y, max_x, head, scale, c);
    // text width drops the trailing spacing of the last glyph; add it back
    // so the unit keeps a normal inter-character gap on its left side.
    const int ux = x + v2_display_text_width(head, scale) + scale;
    quick_draw_rate_unit(ux, y, c);
    v2_display_text_clip(ux + 6 * scale, y, max_x, u + 1, scale, c);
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
    const uint32_t val_dur = motion_dur(V2_UI_VAL_MS);
    const int row_el = (int)(now_ms() - s.quick_sel_ms);
    if (s.quick_sel_ms != 0 && row_el >= 0 && row_el < (int32_t)val_dur &&
        s.quick_sel_from != s.quick_sel) {
        const int span = 40;
        rdy = s.quick_row_dir * motion_slide_left(span, (uint32_t)row_el, val_dur);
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
    const int phase = s.quick_edit ? motion_hatch_phase(now_ms()) : 0;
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
    if (s.quick_val_ms != 0 && val_el >= 0 && val_el < (int32_t)val_dur) {
        const int span = 26;
        vdx = s.quick_val_dir * motion_slide_left(span, (uint32_t)val_el, val_dur);
    }
    const bool inverted = s.quick_edit || quick_row_running(sel);
    quick_fill_round(vx - 5 + vdx, vy - 5 + rdy, vw + 10, vh, 5, V2_ORANGE);
    if (!inverted) {
        quick_fill_round(vx - 3 + vdx, vy - 3 + rdy, vw + 6, vh - 4, 4, V2_BG);
    }
    quick_draw_value(vx + vdx, vy + rdy, 238, val, vscale,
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
    const uint32_t row_dur = motion_dur(V2_UI_VAL_MS);
    const int row_el = (int)(now_ms() - s.model_row_ms);
    if (s.model_row_ms != 0 && row_el >= 0 && row_el < (int32_t)row_dur &&
        s.model_row_from != (int8_t)s.model_row) {
        const int span = 40;
        const int d = (s.model_row > s.model_row_from) ? 1 : -1;
        rdy = d * motion_slide_left(span, (uint32_t)row_el, row_dur);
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
    const int phase = s.model_edit ? motion_hatch_phase(now_ms()) : 0;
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
            bool sent_vtx = true;
            if (send >= 0) {
                uint8_t go = 4;   // lcsConfirmed
                sent_vtx = crsf_driver_write_param(MODULE_ID, (uint8_t)send, &go, 1);
            }
            toast(sent_vtx ? "SENT" : "TX QUEUE FULL");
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
        const uint32_t sel_dur = motion_dur(V2_UI_SEL_MS);
        if (s.sel_anim_ms != 0 && (int32_t)(el - sel_dur) < 0) {
            const int ring_from = (s.sel_from == 0) ? 124 : 6;
            ring_x = ring_from + (ring_to - ring_from) *
                                     motion_ease(el, sel_dur) / 256;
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
            frac = (int)(((int64_t)s.edit_raw - (int64_t)s.edit_field.min) * 100 /
                         ((int64_t)s.edit_field.max - (int64_t)s.edit_field.min));
        }
    } else if (type != PARAM_FIELD_STRING && type != PARAM_FIELD_COMMAND) {
        snprintf(left, sizeof(left), "%ld", (long)s.edit_field.min);
        snprintf(right, sizeof(right), "%ld", (long)s.edit_field.max);
        if (s.edit_field.max > s.edit_field.min) {
            frac = (int)(((int64_t)s.edit_raw - (int64_t)s.edit_field.min) * 100 /
                         ((int64_t)s.edit_field.max - (int64_t)s.edit_field.min));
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

#define QR_CACHE_SLOTS 2
static uint8_t s_qr_temp[QR_CACHE_SLOTS][qrcodegen_BUFFER_LEN_FOR_VERSION(6)];
static uint8_t s_qr_code[QR_CACHE_SLOTS][qrcodegen_BUFFER_LEN_FOR_VERSION(6)];
static const char *s_qr_src[QR_CACHE_SLOTS];
static int s_qr_minver[QR_CACHE_SLOTS];
static bool s_qr_ok[QR_CACHE_SLOTS];

// Encode once per payload, cache slot and minimum version; the About page
// draws two different QR codes on the same frame and forces both to the same
// version so their module grids match.
static bool qr_prepare(const char *text, int slot, int min_version)
{
    if (s_qr_src[slot] != text || s_qr_minver[slot] != min_version) {
        s_qr_ok[slot] = qrcodegen_encodeText(text, s_qr_temp[slot],
                                             s_qr_code[slot],
                                             qrcodegen_Ecc_LOW, min_version, 6,
                                             qrcodegen_Mask_AUTO, true);
        s_qr_src[slot] = text;
        s_qr_minver[slot] = min_version;
    }
    return s_qr_ok[slot];
}

// Draw the QR block in the left column and return its width, so the text
// column can be placed after it.
static int draw_qr_block(const char *text)
{
    const int qx = 6;
    const int qy = 16;
    int qw = 74;   // fallback layout width if QR generation fails
    if (qr_prepare(text, 0, 1)) {
        const int size = qrcodegen_getSize(s_qr_code[0]);
        const int total = size + 4;   // 2-module quiet zone instead of 4
        int scale = 116 / total;      // as large as the left column allows
        if (scale < 2) {
            scale = 2;
        }
        qw = total * scale;
        v2_display_fill(qx, qy, qw, qw, V2_WHITE);
        for (int y = 0; y < size; y++) {
            for (int x = 0; x < size; x++) {
                if (qrcodegen_getModule(s_qr_code[0], x, y)) {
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
    if (qr_prepare(text, 0, 1)) {
        const int size = qrcodegen_getSize(s_qr_code[0]);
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
                if (qrcodegen_getModule(s_qr_code[0], x, y)) {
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
    v2_display_text_right(234, 127, "OTA", 1, V2_ORANGE);
    draw_toast();
}

// ---- About page (forwarding mode, UP) ----
// Two 99x99 QR cards side by side: GitHub repository and QQ group. Both are
// forced to version 3 (29x29 modules) so they render at the same 3 px module
// size and identical 99x99 footprint.
#define ABOUT_QR_BLOCK   99
#define ABOUT_QR_Y       23
#define ABOUT_LABEL_Y    125
#define ABOUT_LEFT_X     15
#define ABOUT_RIGHT_X    126
#define ABOUT_QR_VERSION 3

static void draw_qr_text_block(const char *text, int x, int y, int block,
                               int slot, int min_version)
{
    if (!qr_prepare(text, slot, min_version)) {
        v2_display_fill(x, y, block, block, V2_WHITE);
        const int w = v2_display_text_width("ERROR", 2);
        v2_display_text(x + (block - w) / 2, y + block / 2 - 7, "ERROR", 2,
                        V2_RED);
        return;
    }
    const int size = qrcodegen_getSize(s_qr_code[slot]);
    const int total = size + 4;   // 2-module quiet zone instead of 4
    int scale = block / total;
    if (scale < 1) {
        scale = 1;
    }
    const int qw = total * scale;
    const int ox = x + (block - qw) / 2;
    const int oy = y + (block - qw) / 2;
    v2_display_fill(ox, oy, qw, qw, V2_WHITE);
    for (int my = 0; my < size; my++) {
        for (int mx = 0; mx < size; mx++) {
            if (qrcodegen_getModule(s_qr_code[slot], mx, my)) {
                v2_display_fill(ox + (mx + 2) * scale, oy + (my + 2) * scale,
                                scale, scale, V2_BG);
            }
        }
    }
}

/* One QR card in the ELRS palette: light paper, dark modules, so a phone
 * camera always sees contrast in both the dark classic and the light ELRS
 * themes. */
static void elrs_qr_card(const char *text, int slot, int x, int y, int block,
                         int minver)
{
    if (!qr_prepare(text, slot, minver)) {
        v2_display_fill(x, y, block, block, V2_BG);
        v2_display_rect(x, y, block, block, V2_RED);
        const int w = v2_display_text_width("QR ERR", 1);
        v2_display_text(x + (block - w) / 2, y + block / 2 - 4, "QR ERR", 1,
                        V2_RED);
        return;
    }
    const int size = qrcodegen_getSize(s_qr_code[slot]);
    const int total = size + 4;
    int scale = block / total;
    if (scale < 1) {
        scale = 1;
    }
    const int qw = total * scale;
    const int ox = x + (block - qw) / 2;
    const int oy = y + (block - qw) / 2;
    const bool light_bg = elrs_luma(V2_BG) >= elrs_luma(V2_WHITE);
    const v2_color_t paper = light_bg ? V2_BG : V2_WHITE;
    const v2_color_t ink = light_bg ? V2_WHITE : V2_BG;
    v2_display_fill(ox, oy, qw, qw, paper);
    for (int my = 0; my < size; my++) {
        for (int mx = 0; mx < size; mx++) {
            if (qrcodegen_getModule(s_qr_code[slot], mx, my)) {
                v2_display_fill(ox + (mx + 2) * scale, oy + (my + 2) * scale,
                                scale, scale, ink);
            }
        }
    }
}

/* About page in the ELRS idiom: the two project QR codes on light cards with
 * the back hint in the header. */
static void draw_about_elrs(void)
{
    clear_page();
    elrs_header("About", "DOWN BACK", false);
    const int block = 90;
    const int y = 22;
    const int lx = 20;
    const int rx = 130;
    elrs_qr_card(V2_ABOUT_GITHUB_URL, 0, lx, y, block, ABOUT_QR_VERSION);
    elrs_qr_card(V2_ABOUT_QQ_URL, 1, rx, y, block, ABOUT_QR_VERSION);
    const char *left = "GITHUB";
    const char *right = "QQ";
    v2_display_text(lx + (block - v2_display_text_width(left, 1)) / 2,
                    y + block + 3, left, 1, V2_G3);
    v2_display_text(rx + (block - v2_display_text_width(right, 1)) / 2,
                    y + block + 3, right, 1, V2_G3);
    draw_toast();
}

static void draw_about(void)
{
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_about_elrs();
        return;
    }
    clear_page();
    v2_display_fill(5, 6, 7, 7, V2_ORANGE);
    v2_display_text(16, 2, "ABOUT", 2, V2_WHITE);
    v2_display_text_right(234, 5, "DOWN BACK", 1, V2_G3);
    v2_display_hline(0, HDR_H - 1, LCD_H_RES, V2_G1);

    draw_qr_text_block(V2_ABOUT_GITHUB_URL, ABOUT_LEFT_X, ABOUT_QR_Y,
                       ABOUT_QR_BLOCK, 0, ABOUT_QR_VERSION);
    draw_qr_text_block(V2_ABOUT_QQ_URL, ABOUT_RIGHT_X, ABOUT_QR_Y,
                       ABOUT_QR_BLOCK, 1, ABOUT_QR_VERSION);

    const char *left = "GITHUB";
    const char *right = "QQ";
    v2_display_text(ABOUT_LEFT_X +
                        (ABOUT_QR_BLOCK - v2_display_text_width(left, 1)) / 2,
                    ABOUT_LABEL_Y, left, 1, V2_G3);
    v2_display_text(ABOUT_RIGHT_X +
                        (ABOUT_QR_BLOCK - v2_display_text_width(right, 1)) / 2,
                    ABOUT_LABEL_Y, right, 1, V2_G3);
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
    int f = (int)((int64_t)num * 1024 / den);   // 0..1024
    if (v2_theme_anim_curve() != V2_THEME_ANIM_CURVE_STANDARD) {
        f = motion_curve(f >> 2) << 2;
    }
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
    s.pad_dur = (uint16_t)motion_dur(220 + pad_rand() % 260);   // 220..479 ms
    s.pad_next_ms = now + s.pad_dur + pad_rand() % motion_dur(120);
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

    const int live_phase = motion_hatch_phase(now);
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
    const int live_phase = motion_hatch_phase(now_ms());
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
#define MODE_CONFIRM_ANIM_MS 60  // CONFIRM/EXIT preselection slide

// Slots store parameter values by NAME (and, for selects, by option label)
// instead of by field id: CRSF ids are assigned per firmware build and shift
// whenever features are compiled in or out, so ids are not portable.
typedef struct __attribute__((packed)) {
    uint8_t version;
    uint8_t count;
    uint8_t model;      // model id at save time (informational only)
    uint8_t band;       // 1 = 2.4 GHz, 2 = 900 MHz, 3 = X-Band, 0 = unknown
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
    if (!out || slot >= PROFILE_SLOTS) {
        return false;
    }
    nvs_handle_t h;
    if (nvs_open("profiles", NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    char key[4];
    profile_nvs_key(slot, key);
    memset(out, 0, sizeof(*out));
    size_t len = sizeof(*out);
    const esp_err_t err = nvs_get_blob(h, key, out, &len);
    nvs_close(h);
    // Only full-size blobs with the current schema are accepted; a shorter
    // blob would leave the tail of the structure unset.
    if (err != ESP_OK || len != sizeof(*out)) {
        return false;
    }
    return out->version == PROFILE_VERSION &&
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
    case PARAM_FIELD_FLOAT:
        // FLOAT is a big-endian int32 fixed-point value on the wire, the same
        // representation kept in field->value, so it can be stored verbatim.
        return 4;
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

enum {
    PROFILE_BAND_UNKNOWN = 0,
    PROFILE_BAND_24G = 1,
    PROFILE_BAND_SUB = 2,
    PROFILE_BAND_X = 3,
};

// Map an RF Band / device label to a band class. Sub-GHz matches any
// regulatory frequency ("915MHz", "868MHz", "433MHz", ...), never a
// specific frequency literal.
static uint8_t profile_band_class(const char *s)
{
    if (!s) {
        return PROFILE_BAND_UNKNOWN;
    }
    char n[48];
    profile_norm(n, sizeof(n), s);
    if (!n[0]) {
        return PROFILE_BAND_UNKNOWN;
    }
    if (strstr(n, "xband")) {
        return PROFILE_BAND_X;
    }
    if (strstr(n, "24ghz") || strstr(n, "24g")) {
        return PROFILE_BAND_24G;
    }
    if (strstr(n, "subg") || strstr(n, "subghz")) {
        return PROFILE_BAND_SUB;
    }
    if (strstr(n, "mhz")) {
        for (const char *p = n; *p; p++) {
            if (*p >= '0' && *p <= '9') {
                return PROFILE_BAND_SUB;
            }
        }
    }
    if (strstr(n, "900") || strstr(n, "915") || strstr(n, "868") ||
        strstr(n, "866") || strstr(n, "433")) {
        return PROFILE_BAND_SUB;
    }
    return PROFILE_BAND_UNKNOWN;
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

// ---- packet-rate / band / mode helpers
//
// ExpressLRS filters Packet Rate options by RF Band and handset baud rate
// while keeping the ';' separators of filtered slots. The CRSF value is a
// slot index into that list (empty slots included), never a compressed
// visible-option ordinal. All resolvers below therefore walk slots with
// profile_select_label() and return the real slot index.

typedef struct {
    uint16_t hz;
    uint8_t full;     // "Full" (10-bit / OTA8) rate
    uint8_t dvda;     // D / DK prefix (repeated sends)
    uint8_t family;   // 0 = LoRa, 1 = high-speed (FLRC/GFSK)
    uint8_t mode;     // 0 LoRa, 1 LoRa-DVDA, 2 FLRC, 3 FLRC-DVDA, 4 GFSK, 5 GFSK-DVDA
} profile_rate_info_t;

// Copy an option label, trim whitespace and drop a trailing "(...)" note such
// as "(-112dBm)".
static void profile_strip_note(const char *src, char *out, size_t cap)
{
    if (!out || cap == 0) {
        return;
    }
    out[0] = 0;
    if (!src) {
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(out, src, n);
    out[n] = 0;
    char *p = out;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (p != out) {
        memmove(out, p, strlen(p) + 1);
    }
    size_t len = strlen(out);
    while (len > 0 && (out[len - 1] == ' ' || out[len - 1] == '\t')) {
        out[--len] = 0;
    }
    if (len > 0 && out[len - 1] == ')') {
        char *open = strrchr(out, '(');
        if (open) {
            *open = 0;
            len = (size_t)(open - out);
            while (len > 0 && (out[len - 1] == ' ' || out[len - 1] == '\t')) {
                out[--len] = 0;
            }
        }
    }
}

static bool profile_parse_rate_label(const char *src, profile_rate_info_t *out)
{
    if (!src || !out) {
        return false;
    }
    char buf[PROFILE_LABEL_LEN + 8];
    profile_strip_note(src, buf, sizeof(buf));
    char *p = buf;
    uint8_t prefix = 0;   // 0 none, 1 D, 2 DK, 3 F, 4 K, 5 X (dual-band)
    if ((p[0] == 'D' || p[0] == 'd') && (p[1] == 'K' || p[1] == 'k')) {
        prefix = 2;
        p += 2;
    } else if (p[0] == 'D' || p[0] == 'd') {
        prefix = 1;
        p++;
    } else if (p[0] == 'F' || p[0] == 'f') {
        prefix = 3;
        p++;
    } else if (p[0] == 'K' || p[0] == 'k') {
        prefix = 4;
        p++;
    } else if (p[0] == 'X' || p[0] == 'x') {
        prefix = 5;
        p++;
    }
    if (!(p[0] >= '0' && p[0] <= '9')) {
        return false;
    }
    uint32_t hz = 0;
    while (*p >= '0' && *p <= '9') {
        hz = hz * 10U + (uint32_t)(*p - '0');
        if (hz > 100000U) {
            return false;
        }
        p++;
    }
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if ((p[0] == 'H' || p[0] == 'h') && (p[1] == 'z' || p[1] == 'Z')) {
        p += 2;
    }
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    bool full = false;
    if (strncasecmp(p, "Full", 4) == 0 &&
        (p[4] == '\0' || p[4] == ' ' || p[4] == '\t')) {
        full = true;
        p += 4;
    }
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (*p) {
        // ELRS 3.5 LR1121 appends the band after the rate ("Low Band",
        // "2.4G"/"2.4GHz"). It does not change the numeric rate identity.
        if (strcasecmp(p, "Low Band") != 0 &&
            strcasecmp(p, "LowBand") != 0 &&
            strncasecmp(p, "2.4", 3) != 0) {
            return false;
        }
    }
    if (hz == 0) {
        return false;
    }
    out->hz = (uint16_t)hz;
    out->full = full ? 1 : 0;
    switch (prefix) {
    case 1:   // D50Hz = LoRa DVDA; D250/D500 = FLRC DVDA
        out->dvda = 1;
        if (hz == 50) {
            out->family = 0;
            out->mode = 1;
        } else {
            out->family = 1;
            out->mode = 3;
        }
        break;
    case 2:
        out->dvda = 1;
        out->family = 1;
        out->mode = 5;
        break;
    case 3:
        out->dvda = 0;
        out->family = 1;
        out->mode = 2;
        break;
    case 4:
        out->dvda = 0;
        out->family = 1;
        out->mode = 4;
        break;
    case 5:   // ELRS 3.5 X100/X150 dual-band mode
        out->dvda = 0;
        out->family = 0;
        out->mode = 6;
        break;
    default:
        out->dvda = 0;
        out->family = 0;
        out->mode = 0;
        break;
    }
    return true;
}

// Band implied by an exclusive rate label; 0 for shared labels (50Hz,
// 100Hz Full, 250Hz) whose band comes from the RF Band field.
static uint8_t profile_rate_label_band(const char *label)
{
    profile_rate_info_t r;
    if (!profile_parse_rate_label(label, &r)) {
        return PROFILE_BAND_UNKNOWN;
    }
    if (r.mode == 6) {
        return PROFILE_BAND_X;         // X100 / X150 dual-band mode
    }
    // ELRS 3.5 LR1121 labels carry an explicit band suffix.
    char norm[PROFILE_LABEL_LEN + 8];
    profile_norm(norm, sizeof(norm), label);
    if (strstr(norm, "lowband")) {
        return PROFILE_BAND_SUB;
    }
    if (strstr(norm, "24g")) {
        return PROFILE_BAND_24G;
    }
    if (r.mode == 1) {
        return PROFILE_BAND_SUB;       // D50Hz
    }
    if (r.mode == 0) {
        if (r.hz == 25 || r.hz == 200) {
            return PROFILE_BAND_SUB;
        }
        if (r.hz == 100 && !r.full) {
            return PROFILE_BAND_SUB;
        }
        if (r.hz == 150 || r.hz == 500 || (r.hz == 333 && r.full)) {
            return PROFILE_BAND_24G;
        }
        return PROFILE_BAND_UNKNOWN;
    }
    if (r.mode == 4) {                 // K1000 Full is 900M; K1000 is 2.4G
        if (r.hz == 1000 && r.full) {
            return PROFILE_BAND_SUB;
        }
        return r.hz == 1000 ? PROFILE_BAND_24G : PROFILE_BAND_UNKNOWN;
    }
    return PROFILE_BAND_24G;           // FLRC / FLRC-DVDA / GFSK-DVDA
}

static bool profile_rate_at(const crsf_param_field_t *f, int slot,
                            profile_rate_info_t *out)
{
    char raw[PROFILE_LABEL_LEN + 1];
    if (!profile_select_label(f, (uint8_t)slot, raw, sizeof(raw)) || !raw[0]) {
        return false;   // empty slot
    }
    return profile_parse_rate_label(raw, out);
}

static int profile_rate_score(const profile_rate_info_t *src,
                              const profile_rate_info_t *cand)
{
    int score = 0;
    if (cand->full == src->full) {
        score += 4;
    }
    if (cand->family == src->family) {
        score += 2;
    }
    if (cand->dvda == src->dvda) {
        score += 1;
    }
    return score;
}

// Prefer a slot whose label names the band we are targeting (ELRS 3.5 lists
// Low Band and 2.4G rates with the same Hz in one field).
static int profile_rate_band_score(const crsf_param_field_t *f, int slot,
                                   uint8_t prefer_band)
{
    if (prefer_band == PROFILE_BAND_UNKNOWN) {
        return 0;
    }
    char raw[PROFILE_LABEL_LEN + 1];
    if (!profile_select_label(f, (uint8_t)slot, raw, sizeof(raw))) {
        return 0;
    }
    return profile_rate_label_band(raw) == prefer_band ? 4 : 0;
}

// Resolve a Packet Rate option on the target module:
//   T1 exact canonical label (Hz + Full + mode)
//   T2 same Hz, best Full/family/DVDA match, then lowest slot index
//   T3 numeric fallback: clamp to max/min Hz, otherwise nearest Hz; ties
//      prefer the lower Hz; then the same attribute ranking
// Returns the CRSF slot index (empty slots included) or -1.
static int profile_rate_index(const crsf_param_field_t *f, const char *label,
                              uint8_t prefer_band)
{
    if (!f || !label) {
        return -1;
    }
    profile_rate_info_t src;
    if (!profile_parse_rate_label(label, &src)) {
        return -1;
    }
    const int count = select_count(f->values);
    if (count <= 0) {
        return -1;
    }
    profile_rate_info_t r;

    int exact = -1;
    int exact_score = -1;
    for (int i = 0; i < count; i++) {
        if (!profile_rate_at(f, i, &r)) {
            continue;
        }
        if (r.hz == src.hz && r.full == src.full && r.mode == src.mode) {
            const int score = profile_rate_band_score(f, i, prefer_band);
            if (score > exact_score) {
                exact_score = score;
                exact = i;
            }
        }
    }
    if (exact >= 0) {
        return exact;
    }

    int best = -1;
    int best_score = -1;
    for (int i = 0; i < count; i++) {
        if (!profile_rate_at(f, i, &r) || r.hz != src.hz) {
            continue;
        }
        const int score = profile_rate_score(&src, &r) +
                          profile_rate_band_score(f, i, prefer_band);
        if (score > best_score) {
            best_score = score;
            best = i;
        }
    }
    if (best >= 0) {
        return best;
    }

    bool found = false;
    uint16_t min_hz = 0;
    uint16_t max_hz = 0;
    for (int i = 0; i < count; i++) {
        if (!profile_rate_at(f, i, &r)) {
            continue;
        }
        if (!found || r.hz < min_hz) {
            min_hz = r.hz;
        }
        if (!found || r.hz > max_hz) {
            max_hz = r.hz;
        }
        found = true;
    }
    if (!found) {
        return -1;
    }

    uint16_t want_hz;
    if (src.hz > max_hz) {
        want_hz = max_hz;
    } else if (src.hz < min_hz) {
        want_hz = min_hz;
    } else {
        uint32_t best_diff = UINT32_MAX;
        want_hz = min_hz;
        for (int i = 0; i < count; i++) {
            if (!profile_rate_at(f, i, &r)) {
                continue;
            }
            const uint32_t diff = r.hz > src.hz
                                      ? (uint32_t)(r.hz - src.hz)
                                      : (uint32_t)(src.hz - r.hz);
            if (diff < best_diff || (diff == best_diff && r.hz < want_hz)) {
                best_diff = diff;
                want_hz = r.hz;
            }
        }
    }

    best = -1;
    best_score = -1;
    for (int i = 0; i < count; i++) {
        if (!profile_rate_at(f, i, &r) || r.hz != want_hz) {
            continue;
        }
        const int score = profile_rate_score(&src, &r) +
                          profile_rate_band_score(f, i, prefer_band);
        if (score > best_score) {
            best_score = score;
            best = i;
        }
    }
    return best;
}

static bool profile_is_rf_band_name(const char *name)
{
    char norm[24];
    profile_norm(norm, sizeof(norm), name);
    return strcmp(norm, "band") == 0 || strcmp(norm, "rfband") == 0 ||
           strcmp(norm, "radioband") == 0;
}

static bool profile_is_rate_field_name(const char *name)
{
    char norm[24];
    profile_norm(norm, sizeof(norm), name);
    return strcmp(norm, "packetrate") == 0 || strcmp(norm, "airrate") == 0;
}

static bool profile_is_linkmode_field_name(const char *name)
{
    char norm[24];
    profile_norm(norm, sizeof(norm), name);
    return strcmp(norm, "linkmode") == 0;
}

static bool profile_is_switch_field_name(const char *name)
{
    char norm[24];
    profile_norm(norm, sizeof(norm), name);
    return strcmp(norm, "switchmode") == 0;
}

static bool profile_is_antenna_field_name(const char *name)
{
    char norm[24];
    profile_norm(norm, sizeof(norm), name);
    return strcmp(norm, "antennamode") == 0 || strcmp(norm, "antmode") == 0;
}

static bool profile_field_has_rf_bands(const crsf_param_field_t *f)
{
    const int count = select_count(f->values);
    char opt[PROFILE_LABEL_LEN + 1];
    for (int i = 0; i < count; i++) {
        if (!profile_select_label(f, (uint8_t)i, opt, sizeof(opt))) {
            break;
        }
        if (opt[0] && profile_band_class(opt) != PROFILE_BAND_UNKNOWN) {
            return true;
        }
    }
    return false;
}

static int profile_band_option_index(const crsf_param_field_t *f, uint8_t band)
{
    if (!f || band == PROFILE_BAND_UNKNOWN) {
        return -1;
    }
    const int count = select_count(f->values);
    char opt[PROFILE_LABEL_LEN + 1];
    for (int i = 0; i < count; i++) {
        if (!profile_select_label(f, (uint8_t)i, opt, sizeof(opt))) {
            break;
        }
        if (opt[0] && profile_band_class(opt) == band) {
            return i;
        }
    }
    return -1;
}

static int profile_exact_label_index(const crsf_param_field_t *f,
                                     const char *label)
{
    if (!f || !label) {
        return -1;
    }
    char want[PROFILE_LABEL_LEN + 4];
    profile_strip_note(label, want, sizeof(want));
    char wn[PROFILE_LABEL_LEN + 4];
    profile_norm(wn, sizeof(wn), want);
    if (!wn[0]) {
        return -1;
    }
    const int count = select_count(f->values);
    char opt[PROFILE_LABEL_LEN + 1];
    for (int i = 0; i < count; i++) {
        if (!profile_select_label(f, (uint8_t)i, opt, sizeof(opt))) {
            break;
        }
        if (!opt[0]) {
            continue;
        }
        char on[PROFILE_LABEL_LEN + 4];
        profile_norm(on, sizeof(on), opt);
        if (strcmp(on, wn) == 0) {
            return i;
        }
    }
    return -1;
}

// Power settings are hardware dependent: a profile saved on a device with a
// wider range must clamp to the target device's available min/max instead of
// being dropped. "Fan Thresh" uses the same mW scale and clamping rules.
static bool profile_is_power_field(const char *name)
{
    char norm[24];
    profile_norm(norm, sizeof(norm), name);
    return strcmp(norm, "maxpower") == 0 ||
           strcmp(norm, "fanthresh") == 0 ||
           strcmp(norm, "fanthreshold") == 0;
}

// Parse a power option label into milliwatts: "1000", "1000mW" and dual-band
// pairs such as "25/1000" (the UI shows the part after '/', so the last
// number wins). Non-numeric modes like "MatchTX" / "Never" return false.
static bool profile_power_mw(const char *label, uint32_t *out)
{
    if (!label || !out) {
        return false;
    }
    const char *p = label;
    uint32_t last = 0;
    bool found = false;
    while (*p) {
        if (*p >= '0' && *p <= '9') {
            uint32_t v = 0;
            while (*p >= '0' && *p <= '9') {
                if (v > (UINT32_MAX - 9U) / 10U) {
                    return false;
                }
                v = v * 10U + (uint32_t)(*p - '0');
                p++;
            }
            last = v;
            found = true;
        } else {
            p++;
        }
    }
    if (!found) {
        return false;
    }
    *out = last;
    return true;
}

// Resolve a stored power option on the target module: exact label first
// (MatchTX, Never, dual-band pairs), then numeric value. Values above the
// target's maximum fall back to its maximum, below its minimum to its
// minimum; an in-range value missing from a sparse list takes the nearest
// step (ties prefer the lower power).
static int profile_select_power_index(const crsf_param_field_t *f,
                                      const char *label)
{
    if (!f || !label) {
        return -1;
    }
    const int count = select_count(f->values);
    if (count <= 0) {
        return -1;
    }

    char want[PROFILE_LABEL_LEN + 1];
    profile_norm(want, sizeof(want), label);
    char opt[PROFILE_LABEL_LEN + 1];
    if (want[0]) {
        for (int i = 0; i < count; i++) {
            if (!profile_select_label(f, (uint8_t)i, opt, sizeof(opt))) {
                break;
            }
            char norm[PROFILE_LABEL_LEN + 1];
            profile_norm(norm, sizeof(norm), opt);
            if (strcmp(norm, want) == 0) {
                return i;
            }
        }
    }

    uint32_t src_mw;
    if (!profile_power_mw(label, &src_mw)) {
        return -1;
    }
    int exact = -1;
    int nearest = -1;
    int min_idx = -1;
    int max_idx = -1;
    uint32_t min_mw = 0;
    uint32_t max_mw = 0;
    uint32_t nearest_mw = 0;
    uint32_t nearest_diff = 0;
    for (int i = 0; i < count; i++) {
        if (!profile_select_label(f, (uint8_t)i, opt, sizeof(opt))) {
            break;
        }
        uint32_t mw;
        if (!profile_power_mw(opt, &mw)) {
            continue;
        }
        if (min_idx < 0 || mw < min_mw) {
            min_idx = i;
            min_mw = mw;
        }
        if (max_idx < 0 || mw > max_mw) {
            max_idx = i;
            max_mw = mw;
        }
        if (mw == src_mw && exact < 0) {
            exact = i;
        }
        const uint32_t diff = mw > src_mw ? mw - src_mw : src_mw - mw;
        if (nearest < 0 || diff < nearest_diff ||
            (diff == nearest_diff && mw < nearest_mw)) {
            nearest = i;
            nearest_diff = diff;
            nearest_mw = mw;
        }
    }
    if (exact >= 0) {
        return exact;
    }
    if (min_idx < 0) {
        return -1;   // target has no numeric power options
    }
    if (src_mw > max_mw) {
        return max_idx;
    }
    if (src_mw < min_mw) {
        return min_idx;
    }
    return nearest;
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
            const uint8_t tok = profile_band_class(opt);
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

// Band of the source packet-rate field, derived from the option-set
// fingerprint (works for LR1121 sub-GHz-only builds where a "contains 1000"
// heuristic would wrongly say 2.4 GHz).
static uint8_t profile_rate_band(const crsf_param_field_t *f)
{
    if (!f) {
        return PROFILE_BAND_UNKNOWN;
    }
    const int count = select_count(f->values);
    bool has24 = false;
    bool hasSub = false;
    char opt[PROFILE_LABEL_LEN + 1];
    for (int i = 0; i < count; i++) {
        if (!profile_select_label(f, (uint8_t)i, opt, sizeof(opt))) {
            break;
        }
        if (!opt[0]) {
            continue;
        }
        const uint8_t b = profile_rate_label_band(opt);
        if (b == PROFILE_BAND_24G) {
            has24 = true;
        } else if (b == PROFILE_BAND_SUB) {
            hasSub = true;
        }
    }
    if (has24 && !hasSub) {
        return PROFILE_BAND_24G;
    }
    if (hasSub && !has24) {
        return PROFILE_BAND_SUB;
    }
    char lbl[PROFILE_LABEL_LEN + 1];
    if (profile_select_label(f, (uint8_t)f->value, lbl, sizeof(lbl))) {
        const uint8_t b = profile_rate_label_band(lbl);
        if (b) {
            return b;
        }
    }
    return PROFILE_BAND_UNKNOWN;
}

static bool profile_collect(profile_blob_t *b)
{
    memset(b, 0, sizeof(*b));
    b->version = PROFILE_VERSION;
    b->model = (uint8_t)(crsf_driver_get_model_id() % 64);
    crsf_status_t st;
    crsf_driver_get_status_snapshot(&st);
    profile_copy_str(b->device, sizeof(b->device), st.device_name);
    b->fw_major = st.fw_major;
    b->fw_minor = st.fw_minor;
    b->fw_revision = st.fw_revision;
    b->band = profile_band_class(b->device);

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
        if (type == PARAM_FIELD_SELECT && !rate_seen &&
            profile_is_rate_field_name(f.name)) {
            rate_seen = true;
            const uint8_t rb = profile_rate_band(&f);
            if (rb && b->band != PROFILE_BAND_X) {
                b->band = rb;
            }
        }
        if (type == PARAM_FIELD_SELECT && profile_is_rf_band_name(f.name) &&
            profile_field_has_rf_bands(&f)) {
            char blabel[PROFILE_LABEL_LEN + 1];
            blabel[0] = 0;
            profile_select_label(&f, (uint8_t)f.value, blabel, sizeof(blabel));
            const uint8_t bb = profile_band_class(blabel);
            if (bb != PROFILE_BAND_UNKNOWN) {
                b->band = bb;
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
            const int idx = profile_is_power_field(name)
                                ? profile_select_power_index(&f, label)
                                : profile_label_index(&f, label, band);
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

static bool profile_decode_value(uint8_t type, const uint8_t *v, uint8_t len,
                                 int64_t *out)
{
    const uint32_t be32 = ((uint32_t)v[0] << 24) | ((uint32_t)v[1] << 16) |
                          ((uint32_t)v[2] << 8) | v[3];
    switch (type) {
    case PARAM_FIELD_UINT8:
        *out = v[0];
        return true;
    case PARAM_FIELD_INT8:
        *out = (int8_t)v[0];
        return true;
    case PARAM_FIELD_UINT16:
        if (len < 2) {
            return false;
        }
        *out = ((uint16_t)v[0] << 8) | v[1];
        return true;
    case PARAM_FIELD_INT16:
        if (len < 2) {
            return false;
        }
        *out = (int16_t)(((uint16_t)v[0] << 8) | v[1]);
        return true;
    case PARAM_FIELD_UINT32:
        if (len < 4) {
            return false;
        }
        *out = (int64_t)(uint32_t)be32;
        return true;
    case PARAM_FIELD_INT32:
    case PARAM_FIELD_FLOAT:
        if (len < 4) {
            return false;
        }
        *out = (int32_t)be32;
        return true;
    default:
        return false;
    }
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
    case PARAM_FIELD_FLOAT:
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

// ---- profile apply helpers

enum {
    PROFILE_E_BAND = 0,
    PROFILE_E_RATE,
    PROFILE_E_LINK,
    PROFILE_E_SWITCH,
    PROFILE_E_ANT,
    PROFILE_E_COUNT,
};

enum {
    PROFILE_AP_BAND = 0,
    PROFILE_AP_WAIT_RELOAD,
    PROFILE_AP_RATE,
    PROFILE_AP_LINK,
    PROFILE_AP_SWITCH,
    PROFILE_AP_ANTENNA,
    PROFILE_AP_REST,
};

#define PROFILE_RELOAD_SETTLE_MS 45
#define PROFILE_RELOAD_TIMEOUT_MS 8000

static int16_t s_apply_e[PROFILE_E_COUNT];
static uint8_t s_apply_phase;
static uint8_t s_apply_rest_idx;
static uint8_t s_apply_source_band;
static uint8_t s_apply_target_band;
static uint8_t s_apply_wait_next_phase;
static uint8_t s_apply_wait_stage;
static uint32_t s_apply_wait_seq;
static uint32_t s_apply_wait_deadline_ms;

// ---- BLE-owned profile apply -------------------------------------------------
// The BLE task never touches the UI task's apply state directly: it posts a
// request through this small lock-protected box and polls the status. The UI
// task drives the same ordered restore state machine used by the local
// Profiles pages (it runs in monitor mode while BLE owns CONFIG), so both
// entry points share slots and apply semantics.
#define PROFILE_EXT_SLOT_NONE (-1)

static portMUX_TYPE s_profile_ext_lock = portMUX_INITIALIZER_UNLOCKED;
static int8_t s_ext_apply_req = PROFILE_EXT_SLOT_NONE;
static bool s_ext_apply_cancel = false;
static uint8_t s_ext_apply_state = V2_PROFILE_APPLY_IDLE;
static uint8_t s_ext_apply_error = V2_PROFILE_ERR_NONE;
static uint8_t s_ext_apply_processed = 0;
static uint8_t s_ext_apply_total = 0;
static bool s_apply_external = false;   // owned by the UI task

static void profile_ext_status_set(uint8_t state, uint8_t error,
                                   uint8_t processed, uint8_t total)
{
    portENTER_CRITICAL(&s_profile_ext_lock);
    s_ext_apply_state = state;
    s_ext_apply_error = error;
    s_ext_apply_processed = processed;
    s_ext_apply_total = total;
    portEXIT_CRITICAL(&s_profile_ext_lock);
}

static int profile_classify_entry(const uint8_t *e)
{
    if (!e || (e[P_OFF_TYPE] & CRSF_PARAM_FIELD_TYPE_MASK) != PARAM_FIELD_SELECT) {
        return -1;
    }
    const char *name = (const char *)e;
    const char *label = (const char *)(e + PROFILE_NAME_LEN);
    if (profile_is_rf_band_name(name) &&
        profile_band_class(label) != PROFILE_BAND_UNKNOWN) {
        return PROFILE_E_BAND;
    }
    if (profile_is_rate_field_name(name)) {
        return PROFILE_E_RATE;
    }
    if (profile_is_linkmode_field_name(name)) {
        return PROFILE_E_LINK;
    }
    if (profile_is_switch_field_name(name)) {
        return PROFILE_E_SWITCH;
    }
    if (profile_is_antenna_field_name(name)) {
        return PROFILE_E_ANT;
    }
    return -1;
}

static uint8_t profile_blob_band(const profile_blob_t *b)
{
    if (!b) {
        return PROFILE_BAND_UNKNOWN;
    }
    for (uint8_t i = 0; i < b->count; i++) {
        const uint8_t *e = b->e[i];
        if ((e[P_OFF_TYPE] & CRSF_PARAM_FIELD_TYPE_MASK) != PARAM_FIELD_SELECT) {
            continue;
        }
        if (profile_is_rf_band_name((const char *)e)) {
            const uint8_t bb = profile_band_class((const char *)(e + PROFILE_NAME_LEN));
            if (bb != PROFILE_BAND_UNKNOWN) {
                return bb;
            }
        }
    }
    for (uint8_t i = 0; i < b->count; i++) {
        const uint8_t *e = b->e[i];
        if ((e[P_OFF_TYPE] & CRSF_PARAM_FIELD_TYPE_MASK) != PARAM_FIELD_SELECT) {
            continue;
        }
        if (profile_is_rate_field_name((const char *)e)) {
            const uint8_t rb =
                profile_rate_label_band((const char *)(e + PROFILE_NAME_LEN));
            if (rb) {
                return rb;
            }
        }
    }
    if (b->band == PROFILE_BAND_24G || b->band == PROFILE_BAND_SUB ||
        b->band == PROFILE_BAND_X) {
        return b->band;
    }
    return profile_band_class(b->device);
}

static int profile_find_target_field(int kind, crsf_param_field_t *out)
{
    const uint8_t n = crsf_params_get_count(MODULE_ID);
    for (uint8_t id = 1; id <= n && id < CRSF_PARAM_MAX; id++) {
        crsf_param_field_t f;
        if (!crsf_params_get_field_snapshot(MODULE_ID, id, &f)) {
            continue;
        }
        if (field_type(&f) != PARAM_FIELD_SELECT) {
            continue;
        }
        bool match = false;
        switch (kind) {
        case PROFILE_E_BAND:
            match = profile_is_rf_band_name(f.name) &&
                    profile_field_has_rf_bands(&f);
            break;
        case PROFILE_E_RATE:
            match = profile_is_rate_field_name(f.name);
            break;
        case PROFILE_E_LINK:
            match = profile_is_linkmode_field_name(f.name);
            break;
        case PROFILE_E_SWITCH:
            match = profile_is_switch_field_name(f.name);
            break;
        case PROFILE_E_ANT:
            match = profile_is_antenna_field_name(f.name);
            break;
        default:
            break;
        }
        if (!match) {
            continue;
        }
        if (out) {
            *out = f;
        }
        return id;
    }
    return -1;
}

static uint8_t profile_selected_band_class(const crsf_param_field_t *f)
{
    char opt[PROFILE_LABEL_LEN + 1];
    if (profile_select_label(f, (uint8_t)f->value, opt, sizeof(opt))) {
        return profile_band_class(opt);
    }
    return PROFILE_BAND_UNKNOWN;
}

static uint8_t profile_choose_target_band(const crsf_param_field_t *bandf,
                                          uint8_t src_band)
{
    const bool has24 = profile_band_option_index(bandf, PROFILE_BAND_24G) >= 0;
    const bool hasSub = profile_band_option_index(bandf, PROFILE_BAND_SUB) >= 0;
    const bool hasX = profile_band_option_index(bandf, PROFILE_BAND_X) >= 0;
    if (src_band == PROFILE_BAND_X) {
        if (hasX) {
            return PROFILE_BAND_X;
        }
        if (has24) {
            return PROFILE_BAND_24G;
        }
        if (hasSub) {
            return PROFILE_BAND_SUB;
        }
    } else if (src_band == PROFILE_BAND_24G) {
        if (has24) {
            return PROFILE_BAND_24G;
        }
        if (hasSub) {
            return PROFILE_BAND_SUB;
        }
        if (hasX) {
            return PROFILE_BAND_X;
        }
    } else if (src_band == PROFILE_BAND_SUB) {
        if (hasSub) {
            return PROFILE_BAND_SUB;
        }
        if (has24) {
            return PROFILE_BAND_24G;
        }
        if (hasX) {
            return PROFILE_BAND_X;
        }
    } else {
        if (has24) {
            return PROFILE_BAND_24G;
        }
        if (hasSub) {
            return PROFILE_BAND_SUB;
        }
        if (hasX) {
            return PROFILE_BAND_X;
        }
    }
    return PROFILE_BAND_UNKNOWN;
}

// Switch Mode option families depend on whether the current rate is a Full
// (OTA8) rate:
//   Full:     8ch;16ch Rate/2;12ch Mixed
//   non-Full: Wide;Hybrid
// 12ch Mixed has no non-Full mode; ExpressLRS's adjustSwitchModeForAirRate()
// resets it to smWideOr8ch (Wide), which is what we map to here.
static int profile_switch_target_index(const crsf_param_field_t *f,
                                       const char *src_label)
{
    char norm[PROFILE_LABEL_LEN + 4];
    profile_norm(norm, sizeof(norm), src_label);
    int src_kind = -1;   // 0 = 8ch/Wide, 1 = 16ch/Hybrid, 2 = 12ch Mixed
    if (strcmp(norm, "wide") == 0 || strcmp(norm, "8ch") == 0) {
        src_kind = 0;
    } else if (strcmp(norm, "hybrid") == 0 || strcmp(norm, "16chrate2") == 0 ||
               strcmp(norm, "16ch12") == 0) {
        src_kind = 1;
    } else if (strcmp(norm, "12chmixed") == 0 || strcmp(norm, "12chm") == 0) {
        src_kind = 2;
    } else {
        return -1;
    }

    const int count = select_count(f->values);
    bool has_full = false;
    bool has_4ch = false;
    char opt[PROFILE_LABEL_LEN + 1];
    for (int i = 0; i < count; i++) {
        if (!profile_select_label(f, (uint8_t)i, opt, sizeof(opt))) {
            break;
        }
        if (!opt[0]) {
            continue;
        }
        char on[PROFILE_LABEL_LEN + 4];
        profile_norm(on, sizeof(on), opt);
        if (strcmp(on, "8ch") == 0 || strcmp(on, "16chrate2") == 0 ||
            strcmp(on, "12chmixed") == 0) {
            has_full = true;
        } else if (strcmp(on, "wide") == 0 || strcmp(on, "hybrid") == 0) {
            has_4ch = true;
        }
    }
    if (!has_full && !has_4ch) {
        return -1;
    }
    const bool target_full = has_full;
    const char *want;
    if (target_full) {
        want = src_kind == 0 ? "8ch"
               : src_kind == 1 ? "16ch Rate/2"
                               : "12ch Mixed";
    } else {
        want = src_kind == 1 ? "Hybrid" : "Wide";
    }
    return profile_exact_label_index(f, want);
}

static int profile_antenna_target_index(const crsf_param_field_t *f,
                                        const char *src_label,
                                        bool force_gemini, bool has_src)
{
    if (force_gemini) {
        return profile_exact_label_index(f, "Gemini");
    }
    if (has_src && src_label && src_label[0]) {
        return profile_exact_label_index(f, src_label);
    }
    return profile_exact_label_index(f, "Switch");
}

static bool profile_write_select_index(uint8_t id, int sel)
{
    if (sel < 0 || sel > 255) {
        return false;
    }
    uint8_t v = (uint8_t)sel;
    if (!crsf_driver_write_param(MODULE_ID, id, &v, 1)) {
        return false;
    }
    crsf_params_apply_write(MODULE_ID, id, &v, 1);
    return true;
}

// Returns true when the phase should advance (write sent, or retries
// exhausted); false means the write queue was full and the phase must retry.
static bool profile_apply_select(uint8_t id, int idx, uint32_t now, bool *wrote)
{
    *wrote = false;
    if (profile_write_select_index(id, idx)) {
        s_apply_tries = 0;
        *wrote = true;
        return true;
    }
    if (++s_apply_tries > 50) {
        s_apply_tries = 0;
        return true;
    }
    s_apply_next_ms = now + 20;
    return false;
}

static void profile_apply_mark_entry(int idx)
{
    if (idx < 0) {
        return;
    }
    if (s_apply_idx < s_apply_blob.count) {
        s_apply_idx++;
    }
    if (s_apply_external) {
        portENTER_CRITICAL(&s_profile_ext_lock);
        if (s_ext_apply_state == V2_PROFILE_APPLY_RUNNING) {
            s_ext_apply_processed = s_apply_idx;
        }
        portEXIT_CRITICAL(&s_profile_ext_lock);
    }
}

static void profile_apply_set_phase(uint8_t phase, uint32_t now, uint32_t delay)
{
    s_apply_phase = phase;
    s_apply_next_ms = now + delay;
    s_apply_tries = 0;
}

static void profile_apply_wait_reload(uint8_t next_phase, uint32_t now)
{
    s_apply_wait_next_phase = next_phase;
    s_apply_wait_stage = 0;
    s_apply_phase = PROFILE_AP_WAIT_RELOAD;
    s_apply_next_ms = now + PROFILE_RELOAD_SETTLE_MS;
    s_apply_tries = 0;
}

static void profile_start_apply(bool external)
{
    s_apply_idx = 0;
    s_apply_ok = 0;
    s_apply_tries = 0;
    s_apply_rest_idx = 0;
    s_apply_wait_next_phase = 0;
    s_apply_wait_stage = 0;
    s_apply_wait_seq = s.params_load_seq;
    s_apply_wait_deadline_ms = 0;
    for (int k = 0; k < PROFILE_E_COUNT; k++) {
        s_apply_e[k] = -1;
    }
    for (uint8_t i = 0; i < s_apply_blob.count; i++) {
        const int kind = profile_classify_entry(s_apply_blob.e[i]);
        if (kind >= 0 && kind < PROFILE_E_COUNT && s_apply_e[kind] < 0) {
            s_apply_e[kind] = (int16_t)i;
        }
    }
    s_apply_source_band = profile_blob_band(&s_apply_blob);
    s_apply_target_band = PROFILE_BAND_UNKNOWN;
    s.reload_scheduled = false;   // apply owns its own reloads
    s_apply_active = true;
    s_apply_external = external;
    if (external) {
        profile_ext_status_set(V2_PROFILE_APPLY_RUNNING, V2_PROFILE_ERR_NONE,
                               0, s_apply_blob.count);
    }
    profile_apply_set_phase(PROFILE_AP_BAND, now_ms(), 0);
}

static void profile_apply_abort(const char *msg, uint8_t error)
{
    s_apply_active = false;
    s_apply_tries = 0;
    s_apply_wait_stage = 0;
    s.refresh_quiet = false;
    if (s_apply_external) {
        s_apply_external = false;
        profile_ext_status_set(V2_PROFILE_APPLY_FAILED, error,
                               s_apply_idx, s_apply_blob.count);
        return;
    }
    toast(msg);
    scene_slide(SC_PROFILE, 1, -1);
}

// Ordered restore: RF Band -> Packet Rate -> Link Mode -> Switch Mode ->
// Antenna Mode -> remaining entries. The module recomputes option lists when
// RF Band / Packet Rate / Link Mode change, so those phases reload parameters
// and wait for CRSF_EVT_PARAMS_LOADED before resolving the next dependent
// field. Profile entries that are not part of this chain keep their paced
// 35 ms restore.
static void profile_apply_step(uint32_t now)
{
    if (!s_apply_active) {
        return;
    }
    if (!time_due(now, s_apply_next_ms)) {
        return;
    }
    if (!crsf_params_is_loaded(MODULE_ID)) {
        profile_apply_abort("DISCONNECTED", V2_PROFILE_ERR_DISCONNECTED);
        return;
    }

    switch (s_apply_phase) {
    case PROFILE_AP_WAIT_RELOAD:
        if (s_apply_wait_stage == 0) {
            s.refresh_quiet = true;
            crsf_driver_trigger_param_load();
            s_apply_wait_seq = s.params_load_seq;
            s_apply_wait_deadline_ms = now + PROFILE_RELOAD_TIMEOUT_MS;
            s_apply_wait_stage = 1;
            return;
        }
        if (s.params_load_seq != s_apply_wait_seq) {
            s_apply_phase = s_apply_wait_next_phase;
            s_apply_next_ms = now + 5;
            s_apply_tries = 0;
            return;
        }
        if ((int32_t)(now - s_apply_wait_deadline_ms) >= 0) {
            profile_apply_abort("RELOAD TIMEOUT", V2_PROFILE_ERR_RELOAD_TIMEOUT);
        }
        return;

    case PROFILE_AP_BAND: {
        const int eidx = s_apply_e[PROFILE_E_BAND];
        uint8_t src_band = s_apply_source_band;
        if (eidx >= 0) {
            const char *label =
                (const char *)(s_apply_blob.e[eidx] + PROFILE_NAME_LEN);
            const uint8_t bb = profile_band_class(label);
            if (bb) {
                src_band = bb;
            }
        }
        crsf_param_field_t f;
        const int id = profile_find_target_field(PROFILE_E_BAND, &f);
        if (id >= 0) {
            const uint8_t want = profile_choose_target_band(&f, src_band);
            if (want != PROFILE_BAND_UNKNOWN) {
                const int idx = profile_band_option_index(&f, want);
                if (idx >= 0) {
                    if ((int)f.value == idx) {
                        s_apply_target_band = want;
                    } else {
                        bool wrote = false;
                        if (!profile_apply_select((uint8_t)id, idx, now, &wrote)) {
                            return;
                        }
                        if (wrote) {
                            s_apply_target_band = want;
                            s_apply_ok++;
                            profile_apply_mark_entry(eidx);
                            profile_apply_wait_reload(PROFILE_AP_RATE, now);
                            return;
                        }
                        s_apply_target_band = profile_selected_band_class(&f);
                    }
                }
            }
        }
        profile_apply_mark_entry(eidx);
        profile_apply_set_phase(PROFILE_AP_RATE, now, 0);
        return;
    }

    case PROFILE_AP_RATE: {
        const int eidx = s_apply_e[PROFILE_E_RATE];
        if (eidx >= 0) {
            const char *label =
                (const char *)(s_apply_blob.e[eidx] + PROFILE_NAME_LEN);
            crsf_param_field_t f;
            const int id = profile_find_target_field(PROFILE_E_RATE, &f);
            if (id >= 0) {
                const uint8_t prefer_band =
                    s_apply_target_band != PROFILE_BAND_UNKNOWN
                        ? s_apply_target_band
                        : s_apply_source_band;
                const int idx = profile_rate_index(&f, label, prefer_band);
                if (idx >= 0 && (int)f.value != idx) {
                    bool wrote = false;
                    if (!profile_apply_select((uint8_t)id, idx, now, &wrote)) {
                        return;
                    }
                    if (wrote) {
                        s_apply_ok++;
                        profile_apply_mark_entry(eidx);
                        profile_apply_wait_reload(PROFILE_AP_LINK, now);
                        return;
                    }
                }
            }
        }
        profile_apply_mark_entry(eidx);
        profile_apply_set_phase(PROFILE_AP_LINK, now, 0);
        return;
    }

    case PROFILE_AP_LINK: {
        const int eidx = s_apply_e[PROFILE_E_LINK];
        if (eidx >= 0) {
            const char *label =
                (const char *)(s_apply_blob.e[eidx] + PROFILE_NAME_LEN);
            crsf_param_field_t f;
            const int id = profile_find_target_field(PROFILE_E_LINK, &f);
            if (id >= 0) {
                const int idx = profile_exact_label_index(&f, label);
                if (idx >= 0 && (int)f.value != idx) {
                    bool wrote = false;
                    if (!profile_apply_select((uint8_t)id, idx, now, &wrote)) {
                        return;
                    }
                    if (wrote) {
                        s_apply_ok++;
                        profile_apply_mark_entry(eidx);
                        profile_apply_wait_reload(PROFILE_AP_SWITCH, now);
                        return;
                    }
                }
            }
        }
        profile_apply_mark_entry(eidx);
        profile_apply_set_phase(PROFILE_AP_SWITCH, now, 0);
        return;
    }

    case PROFILE_AP_SWITCH: {
        const int eidx = s_apply_e[PROFILE_E_SWITCH];
        if (eidx >= 0) {
            const char *label =
                (const char *)(s_apply_blob.e[eidx] + PROFILE_NAME_LEN);
            crsf_param_field_t f;
            const int id = profile_find_target_field(PROFILE_E_SWITCH, &f);
            if (id >= 0) {
                const int idx = profile_switch_target_index(&f, label);
                if (idx >= 0 && (int)f.value != idx) {
                    bool wrote = false;
                    if (!profile_apply_select((uint8_t)id, idx, now, &wrote)) {
                        return;
                    }
                    if (wrote) {
                        s_apply_ok++;
                        profile_apply_mark_entry(eidx);
                        profile_apply_set_phase(PROFILE_AP_ANTENNA, now, 5);
                        return;
                    }
                }
            }
        }
        profile_apply_mark_entry(eidx);
        profile_apply_set_phase(PROFILE_AP_ANTENNA, now, 5);
        return;
    }

    case PROFILE_AP_ANTENNA: {
        const int eidx = s_apply_e[PROFILE_E_ANT];
        crsf_param_field_t f;
        const int id = profile_find_target_field(PROFILE_E_ANT, &f);
        if (id >= 0) {
            const bool force_gemini = (s_apply_target_band == PROFILE_BAND_X);
            const char *src_label =
                eidx >= 0
                    ? (const char *)(s_apply_blob.e[eidx] + PROFILE_NAME_LEN)
                    : NULL;
            const int idx = profile_antenna_target_index(
                &f, src_label, force_gemini, eidx >= 0);
            if (idx >= 0 && (int)f.value != idx) {
                bool wrote = false;
                if (!profile_apply_select((uint8_t)id, idx, now, &wrote)) {
                    return;
                }
                if (wrote) {
                    if (eidx >= 0) {
                        s_apply_ok++;
                    }
                    profile_apply_mark_entry(eidx);
                    profile_apply_set_phase(PROFILE_AP_REST, now, 5);
                    return;
                }
            }
        }
        profile_apply_mark_entry(eidx);
        profile_apply_set_phase(PROFILE_AP_REST, now, 5);
        return;
    }

    case PROFILE_AP_REST: {
        while (s_apply_rest_idx < s_apply_blob.count &&
               profile_classify_entry(s_apply_blob.e[s_apply_rest_idx]) >= 0) {
            s_apply_rest_idx++;
        }
        if (s_apply_rest_idx >= s_apply_blob.count) {
            s_apply_active = false;
            s_apply_idx = s_apply_blob.count;
            if (s_apply_external) {
                s_apply_external = false;
                profile_ext_status_set(V2_PROFILE_APPLY_DONE, V2_PROFILE_ERR_NONE,
                                       s_apply_blob.count, s_apply_blob.count);
                return;
            }
            toast("APPLIED");
            schedule_param_refresh();
            scene_slide(SC_PROFILE, 1, -1);
            return;
        }

        const uint8_t i = s_apply_rest_idx;
        const uint8_t *e = s_apply_blob.e[i];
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
            } else if (len >= 1 && len <= 4) {
                if (profile_is_power_field((const char *)e) && f.max > f.min) {
                    int64_t x;
                    if (profile_decode_value(type, e + P_OFF_VALUE, len, &x)) {
                        if (x < (int64_t)f.min) {
                            x = (int64_t)f.min;
                        } else if (x > (int64_t)f.max) {
                            x = (int64_t)f.max;
                        }
                        const uint32_t u = (uint32_t)x;
                        for (uint8_t b = 0; b < len; b++) {
                            payload[b] = (uint8_t)(u >> (8U * (len - 1U - b)));
                        }
                        out_len = len;
                    }
                } else if (profile_value_in_range(type, e + P_OFF_VALUE, len, &f)) {
                    memcpy(payload, e + P_OFF_VALUE, len);
                    out_len = len;
                }
            }
        }
        if (id < 0 || out_len == 0) {
            s_apply_rest_idx++;
            profile_apply_mark_entry((int)i);
            s_apply_next_ms = now + 10;
            return;
        }
        if (!crsf_driver_write_param(MODULE_ID, (uint8_t)id, payload, out_len)) {
            // queue full: retry, but do not let one entry stall the whole apply
            if (++s_apply_tries > 50) {
                s_apply_tries = 0;
                s_apply_rest_idx++;
                profile_apply_mark_entry((int)i);
            }
            s_apply_next_ms = now + 20;
            return;
        }
        s_apply_tries = 0;
        crsf_params_apply_write(MODULE_ID, (uint8_t)id, payload, out_len);
        s_apply_ok++;
        s_apply_rest_idx++;
        profile_apply_mark_entry((int)i);
        s_apply_next_ms = now + 35;
        return;
    }

    default:
        profile_apply_abort("APPLY ERROR", V2_PROFILE_ERR_APPLY_ERROR);
        return;
    }
}

// Cancel a BLE-owned apply immediately (UI task context, e.g. before the
// local UI enters settings). A normal BLE cancel request goes through
// profile_ble_poll() on the next poll tick.
static void profile_ext_cancel_now(void)
{
    if (s_apply_active && s_apply_external) {
        s_apply_active = false;
        s_apply_external = false;
        s_apply_tries = 0;
        s_apply_wait_stage = 0;
        s.refresh_quiet = false;
    }
    portENTER_CRITICAL(&s_profile_ext_lock);
    s_ext_apply_req = PROFILE_EXT_SLOT_NONE;
    s_ext_apply_cancel = false;
    s_ext_apply_state = V2_PROFILE_APPLY_IDLE;
    s_ext_apply_error = V2_PROFILE_ERR_NONE;
    s_ext_apply_processed = 0;
    s_ext_apply_total = 0;
    portEXIT_CRITICAL(&s_profile_ext_lock);
}

static void profile_ble_poll(uint32_t now)
{
    (void)now;
    int8_t req = PROFILE_EXT_SLOT_NONE;
    bool cancel = false;
    portENTER_CRITICAL(&s_profile_ext_lock);
    if (s_ext_apply_cancel) {
        cancel = true;
        s_ext_apply_cancel = false;
        s_ext_apply_req = PROFILE_EXT_SLOT_NONE;
    } else if (s_ext_apply_req >= 0) {
        req = s_ext_apply_req;
        s_ext_apply_req = PROFILE_EXT_SLOT_NONE;
    }
    portEXIT_CRITICAL(&s_profile_ext_lock);

    if (cancel) {
        profile_ext_cancel_now();
        return;
    }
    if (req < 0) {
        return;
    }
    if (s_apply_active) {
        profile_ext_status_set(V2_PROFILE_APPLY_FAILED, V2_PROFILE_ERR_BUSY, 0, 0);
        return;
    }
    if (!profile_read_slot((uint8_t)req, &s_apply_blob)) {
        profile_ext_status_set(V2_PROFILE_APPLY_FAILED, V2_PROFILE_ERR_EMPTY, 0, 0);
        return;
    }
    if (!crsf_params_is_loaded(MODULE_ID)) {
        profile_ext_status_set(V2_PROFILE_APPLY_FAILED, V2_PROFILE_ERR_NOT_LOADED,
                               0, s_apply_blob.count);
        return;
    }
    profile_start_apply(true);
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
    const uint32_t prof_dur = motion_dur(V2_UI_VAL_MS);
    if (s.profile_sel_ms != 0 && el >= 0 && el < (int32_t)prof_dur) {
        const int span = 26;
        vdx = s.profile_sel_dir * motion_slide_left(span, (uint32_t)el, prof_dur);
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

// Centre of one of the PROFILE carousel cards: the ripple origin when its
// slot page opens or closes.
static void profile_slot_center(int slot, int *cx, int *cy)
{
    const int w = 78;   // card width in draw_profile()
    const int gap = 3;
    *cx = slot * (w + gap) + w / 2;
    *cy = 4 + (LCD_V_RES - 8) / 2;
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
    const uint32_t slot_dur = motion_dur(V2_UI_VAL_MS);
    if (s.profile_sel_ms != 0 && sel_el >= 0 && sel_el < (int32_t)slot_dur) {
        const int span = 14;
        dx = s.profile_sel_dir * motion_slide_left(span, (uint32_t)sel_el,
                                                   slot_dur);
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

// Device names can be longer than the header column: split into at most two
// scale-2 lines, preferring a space near the middle so both lines read evenly.
static void profile_wrap_name(const char *src, int max_w, char *l1, char *l2)
{
    const int len = (int)strlen(src);
    const int max_chars = max_w > 2 ? (max_w + 2) / 12 : 0;   // scale-2 advance
    int cut = len;
    if (len > max_chars && max_chars > 0) {
        cut = max_chars;
        int best = -1;
        int best_d = 0;
        for (int i = 1; i < max_chars && i < len; i++) {
            if (src[i] != ' ') {
                continue;
            }
            const int d = i > len / 2 ? i - len / 2 : len / 2 - i;
            if (best < 0 || d < best_d) {
                best = i;
                best_d = d;
            }
        }
        if (best > 0) {
            cut = best;
        }
    }
    size_t n1 = (size_t)cut;
    if (n1 >= PROFILE_DEVICE_LEN) {
        n1 = PROFILE_DEVICE_LEN - 1;
    }
    memcpy(l1, src, n1);
    l1[n1] = 0;
    const char *rest = src + cut;
    while (*rest == ' ') {
        rest++;
    }
    snprintf(l2, PROFILE_DEVICE_LEN, "%s", rest);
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
        // Device name and model number share one vertical centre line and
        // span exactly the buttons' width: the name starts at the buttons'
        // left edge, the number ends at their right edge.
        char num[8];
        snprintf(num, sizeof(num), "%u", (unsigned)s_prof_model[s.profile_slot]);
        const int num_scale = 4;
        const int num_w = v2_display_text_width(num, num_scale);
        const int num_h = 7 * num_scale;

        char l1[PROFILE_DEVICE_LEN];
        char l2[PROFILE_DEVICE_LEN];
        l1[0] = 0;
        l2[0] = 0;
        const int gap = 8;
        const int name_x = 20;       // buttons start at x = 20
        const int num_right = 220;   // ...and end at x = 220
        const int name_max_w = num_right - name_x - num_w - gap;
        if (s_prof_dev[s.profile_slot][0] && name_max_w > 20) {
            profile_wrap_name(s_prof_dev[s.profile_slot], name_max_w, l1, l2);
        }
        const int name_h = l2[0] ? 14 + 3 + 14 : 14;
        const int block_h = name_h > num_h ? name_h : num_h;
        const int cy = 48 / 2;   // header band, above the two buttons
        v2_display_text_right(num_right, cy - num_h / 2, num, num_scale,
                              V2_ORANGE);
        if (l1[0]) {
            const int name_y = cy - block_h / 2 +
                               (block_h > name_h ? (block_h - name_h) / 2 : 0);
            v2_display_text(name_x, name_y, l1, 2, V2_WHITE);
            if (l2[0]) {
                v2_display_text(name_x, name_y + 17, l2, 2, V2_WHITE);
            }
        }
        const int by0 = 48;
        const int by1 = 88;
        const int bh = 34;
        int ring_y = -1;
        const int bel = (int)(now_ms() - s.profile_btn_ms);
        const uint32_t btn_dur = motion_dur(PROFILE_BTN_ANIM_MS);
        if (s.profile_btn_ms != 0 && bel >= 0 && bel < (int32_t)btn_dur &&
            s.profile_btn_from != s.profile_btn) {
            const int y_from = s.profile_btn_from ? by1 : by0;
            const int y_to = s.profile_btn == 1 ? by1 : by0;
            ring_y = y_from + (y_to - y_from) *
                                  motion_ease((uint32_t)bel, btn_dur) / 256;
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

    v2_display_text(6, 127, "<BACK>", 1, V2_G2);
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

    v2_display_text(6, 127, "<BACK>", 1, V2_G2);
    draw_toast();
}

// ---------------------------------------------------------------- pages

#define PROMPT_RIPPLE_MS 700

static void prompt_plot(int x, int y, v2_color_t c)
{
    if (x >= 0 && x < LCD_H_RES && y >= 0 && y < LCD_V_RES) {
        v2_display_pixel(x, y, c);
    }
}

/* Midpoint circle outline, used for the centre ripple behind the code. */
static void prompt_ring(int cx, int cy, int r, v2_color_t c)
{
    if (r <= 0) {
        return;
    }
    int x = r;
    int y = 0;
    int err = 1 - r;
    while (x >= y) {
        prompt_plot(cx + x, cy + y, c);
        prompt_plot(cx + y, cy + x, c);
        prompt_plot(cx - y, cy + x, c);
        prompt_plot(cx - x, cy + y, c);
        prompt_plot(cx - x, cy - y, c);
        prompt_plot(cx - y, cy - x, c);
        prompt_plot(cx + y, cy - x, c);
        prompt_plot(cx + x, cy - y, c);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

static void draw_prompt_ripple(int cx, int cy, uint32_t now)
{
    if (!s.ble_prompt_active || s.ble_prompt_opened_ms == 0) {
        return;
    }
    const uint32_t dur = motion_dur(PROMPT_RIPPLE_MS);
    const uint32_t el = now - s.ble_prompt_opened_ms;
    if ((int32_t)el < 0 || el >= dur) {
        return;
    }
    for (int k = 0; k < 3; k++) {
        const uint32_t age =
            (el + (uint32_t)k * (dur / 3u)) % dur;
        const int r = 8 + (int)((age * 54u) / dur);
        int weight = 160 - (int)((age * 135u) / dur);
        if (weight < 25) {
            weight = 25;
        }
        prompt_ring(cx, cy, r, elrs_blend(V2_ORANGE, V2_BG, weight));
    }
}

static v2_color_t prompt_label_color(bool elrs, bool selected)
{
    if (selected) {
        return elrs ? V2_ORANGE : V2_WHITE;
    }
    return elrs ? V2_WHITE : V2_G3;
}

/* Two neutral choice boxes plus one accent preselection frame that slides
 * from the old choice to the new one. Shared by both UI styles so every theme
 * from the editor gets the same motion. */
static void draw_prompt_buttons(int bx, int bw, int by0, int by1, int bh,
                                const char *a, const char *b, bool elrs,
                                uint32_t now)
{
    const uint32_t dur = motion_dur(MODE_CONFIRM_ANIM_MS);
    const int el = (int)(now - s.mode_confirm_ms);
    int ring_y = -1;
    if (s.mode_confirm_ms != 0 && el >= 0 && (uint32_t)el < dur &&
        s.mode_confirm_from != s.mode_confirm_sel) {
        const int y_from = s.mode_confirm_from ? by1 : by0;
        const int y_to = s.mode_confirm_sel ? by1 : by0;
        ring_y = y_from + (y_to - y_from) *
                              motion_ease((uint32_t)el, dur) / 256;
    }
    if (ring_y >= 0) {
        profile_button_bg(bx, by0, bw, bh, V2_G1);
        profile_button_bg(bx, by1, bw, bh, V2_G1);
        quick_fill_round(bx, ring_y, bw, bh, 7, V2_ORANGE);
        quick_fill_round(bx + 2, ring_y + 2, bw - 4, bh - 4, 5, V2_BG);
        profile_button_label(bx, by0, bw, bh, a,
                             prompt_label_color(elrs, s.mode_confirm_sel == 0));
        profile_button_label(bx, by1, bw, bh, b,
                             prompt_label_color(elrs, s.mode_confirm_sel == 1));
    } else {
        const bool sel0 = s.mode_confirm_sel == 0;
        profile_button_bg(bx, by0, bw, bh, sel0 ? V2_ORANGE : V2_G1);
        profile_button_bg(bx, by1, bw, bh, sel0 ? V2_G1 : V2_ORANGE);
        profile_button_label(bx, by0, bw, bh, a,
                             prompt_label_color(elrs, sel0));
        profile_button_label(bx, by1, bw, bh, b,
                             prompt_label_color(elrs, !sel0));
    }
}

static void draw_ble_prompt(uint32_t now)
{
    const bool elrs = v2_theme_ui_style() == V2_THEME_UI_ELRS;
    const bool pair = s.mode_confirm_kind == MODE_CONFIRM_PAIR;
    char code[12];
    if (pair) {
        snprintf(code, sizeof(code), "%03lu %03lu",
                 (unsigned long)(s.ble_prompt_code / 1000u),
                 (unsigned long)(s.ble_prompt_code % 1000u));
    }
    clear_page();
    if (elrs) {
        // Ripple first so the header and text stay crisp over the rings.
        draw_prompt_ripple(120, 40, now);
        elrs_header(pair ? "Pairing" : "Clear auth",
                    pair ? "CODE" : "AUTH", false);
        if (pair) {
            v2_display_text_center(25, code, 4, V2_ORANGE);
            v2_display_text_center(58, "CONFIRM ON BOTH", 1, V2_G3);
        } else {
            char line[24];
            snprintf(line, sizeof(line), "AUTHORIZED: %u",
                     (unsigned)s.ble_prompt_count);
            v2_display_text_center(28, line, 2, V2_ORANGE);
            v2_display_text_center(58, "REMOVE ALL PHONES?", 1, V2_G3);
        }
        draw_prompt_buttons(20, 200, 72, 99, 24, "CONFIRM", "CANCEL", true, now);
        elrs_hint("< BACK", "UP/DN PICK");
    } else {
        draw_prompt_ripple(120, 42, now);
        if (pair) {
            v2_display_text_center(8, "PAIRING CODE", 2, V2_WHITE);
            v2_display_text_center(25, code, 4, V2_ORANGE);
            v2_display_text_center(58, "CONFIRM ON BOTH", 1, V2_G3);
        } else {
            v2_display_text_center(8, "CLEAR AUTH?", 2, V2_WHITE);
            char line[24];
            snprintf(line, sizeof(line), "AUTHORIZED: %u",
                     (unsigned)s.ble_prompt_count);
            v2_display_text_center(28, line, 2, V2_ORANGE);
            v2_display_text_center(58, "REMOVE ALL PHONES?", 1, V2_G3);
        }
        draw_prompt_buttons(20, 200, 72, 99, 24, "CONFIRM", "CANCEL", false, now);
        v2_display_text(6, 126, "< BACK", 1, V2_G2);
    }
    draw_toast();
}

/* Confirmation dialog in the ELRS idiom: the action in the header, the question
 * across the top and the two choices as accent tiles. */
static void draw_mode_confirm_elrs(void)
{
    clear_page();
    const char *title = "ENTERING SETUP";
    const char *tag = "SETUP";
    if (s.mode_confirm_kind == MODE_CONFIRM_EXIT_SETUP) {
        title = "EXITING SETUP";
    } else if (s.mode_confirm_kind == MODE_CONFIRM_OTA) {
        title = "ENTER OTA UPDATE";
        tag = "OTA";
    }
    elrs_header("Confirm", tag, false);
    v2_display_text_fit(20, 28, 200, title, 2, V2_WHITE);
    elrs_button(20, 56, 200, 30, "CONFIRM", 2, s.mode_confirm_sel == 0, false);
    elrs_button(20, 90, 200, 30, "EXIT", 2, s.mode_confirm_sel == 1, false);
    elrs_hint("< BACK", "UP/DN PICK");
    draw_toast();
}

static void draw_mode_confirm(void)
{
    if (s.mode_confirm_kind == MODE_CONFIRM_PAIR ||
        s.mode_confirm_kind == MODE_CONFIRM_CLEAR) {
        draw_ble_prompt(now_ms());
        return;
    }
    if (v2_theme_ui_style() == V2_THEME_UI_ELRS) {
        draw_mode_confirm_elrs();
        return;
    }
    clear_page();
    const int bx = 20;
    const int bw = 200;

    const char *title = "ENTERING SETUP";
    if (s.mode_confirm_kind == MODE_CONFIRM_EXIT_SETUP) {
        title = "EXITING SETUP";
    } else if (s.mode_confirm_kind == MODE_CONFIRM_OTA) {
        title = "ENTER OTA UPDATE";
    }
    v2_display_text_fit(bx, 17, bw, title, 2, V2_WHITE);
    const int bh = 34;
    const int by0 = 48;
    const int by1 = 88;

    int ring_y = -1;
    const int el = (int)(now_ms() - s.mode_confirm_ms);
    const uint32_t mode_dur = motion_dur(MODE_CONFIRM_ANIM_MS);
    if (s.mode_confirm_ms != 0 && el >= 0 && el < (int32_t)mode_dur &&
        s.mode_confirm_from != s.mode_confirm_sel) {
        const int y_from = s.mode_confirm_from ? by1 : by0;
        const int y_to = s.mode_confirm_sel ? by1 : by0;
        ring_y = y_from + (y_to - y_from) *
                              motion_ease((uint32_t)el, mode_dur) / 256;
    }
    if (ring_y >= 0) {
        // neutral buttons, then the orange preselection ring slides between
        profile_button_bg(bx, by0, bw, bh, V2_G1);
        profile_button_bg(bx, by1, bw, bh, V2_G1);
        quick_fill_round(bx, ring_y, bw, bh, 7, V2_ORANGE);
        quick_fill_round(bx + 2, ring_y + 2, bw - 4, bh - 4, 5, V2_BG);
        profile_button_label(bx, by0, bw, bh, "CONFIRM",
                             s.mode_confirm_sel == 0 ? V2_WHITE : V2_G3);
        profile_button_label(bx, by1, bw, bh, "EXIT",
                             s.mode_confirm_sel == 1 ? V2_WHITE : V2_G3);
    } else {
        profile_button(bx, by0, bw, bh, s.mode_confirm_sel == 0, "CONFIRM", 2);
        profile_button(bx, by1, bw, bh, s.mode_confirm_sel == 1, "EXIT", 2);
    }
    draw_toast();
}

static void draw_scene(void)
{
    paint_background();

    switch (s.scene) {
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
    case SC_MODE_CONFIRM: draw_mode_confirm(); break;
    case SC_TLM_LINK: draw_tlm_link(); break;
    case SC_TLM_BAT: draw_tlm_battery(); break;
    case SC_TLM_CH: draw_tlm_channels(); break;
    case SC_TLM_GPS: draw_tlm_gps(); break;
    case SC_TLM_ATT: draw_tlm_attitude(); break;
    case SC_TLM_MON: draw_tlm_monitor(); break;
    case SC_ABOUT: draw_about(); break;
    default: break;
    }
}

// ---------------------------------------------------------------- actions

static void go_home(void)
{
    s.scene = SC_DEVICE;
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
    if (field_type(&f) == PARAM_FIELD_SELECT) {
        const int count = select_count(f.values);
        if (count > 0 && s.edit_sel >= count) {
            s.edit_sel = 0;   // stale value from the module: start at option 0
        }
        s.edit_orig_sel = (int)s.edit_sel;
        if (count > 1) {
            s.edit_orig_frac = (int)((uint32_t)s.edit_sel % (uint32_t)count) * 100 /
                               (count - 1);
        }
    } else {
        s.edit_orig_sel = (int)s.edit_sel;
        if (f.max > f.min) {
            s.edit_orig_frac = (int)(((int64_t)(int32_t)f.value - (int64_t)f.min) * 100 /
                                     ((int64_t)f.max - (int64_t)f.min));
        }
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
    s.edit_max = f.string_max_len ? f.string_max_len : 32;
    if (s.edit_max > sizeof(s.edit_str) - 1) {
        s.edit_max = sizeof(s.edit_str) - 1;
    }
    if (s.edit_max > 56) {   // 0x2D frame limit: 6 + len <= 64
        s.edit_max = 56;
    }
    size_t len = strlen(f.string_value);
    if (len > s.edit_max) {
        len = s.edit_max;   // do not show more text than can be saved back
    }
    memcpy(s.edit_str, f.string_value, len);
    s.edit_str[len] = '\0';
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
    if (len > 56 || len + 1 > sizeof(payload)) {
        toast("STRING TOO LONG");
        return;
    }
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
        // SC_BIND / SC_WIFI are ELRS command flows; on a TBS module the
        // command still runs but the menu stays put.
        const bool elrs =
            crsf_driver_get_module_family() != CRSF_MODULE_FAMILY_TBS;
        const bool is_bind = elrs && name_contains(f.name, "BIND");
        const bool is_wifi = elrs && name_contains(f.name, "WIFI");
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

static void open_param_tree(void)
{
    if (!s.status.connected) {
        toast("NO MODULE");
        return;
    }
    s.menu_dir = 0;
    s.menu_stack_n = 0;
    rebuild_menu();
    scene_slide(SC_MENU, 0, -1);
}

// Enter OTA mode from its confirmation page: start the hotspot, then run
// the same particle dissolve/reassemble transition to the QR page.
static void ota_scene_enter_from_confirm(void)
{
    /* Claim OTA atomically against BLE config before touching the radio. */
    if (!v2_bridge_ota_enter()) {
        toast("BLE CONFIG MODE");
        return;
    }
    if (!ota_wifi_start()) {
        v2_bridge_ota_exit();
        toast("WIFI FAILED");
        return;
    }
    particle_capture();
    s.ota_return_scene = s.mode_confirm_back;
    if (s.ota_return_scene == SC_OTA_WIFI ||
        s.ota_return_scene == SC_MODE_CONFIRM) {
        s.ota_return_scene = SC_DEVICE;
    }
    s.ota_restart_ms = 0;
    s.hnav_dir = 0;
    s.scene = SC_OTA_WIFI;
    s.scene_ms = now_ms();
    s.last_input_ms = now_ms();
    particle_transition_start();
}

static void ota_scene_leave(void)
{
    // Release the bridge claim before the hotspot shuts down: ota_wifi_stop()
    // restarts BLE, and BLE config entry must be accepted as soon as it
    // advertises again.
    v2_bridge_ota_exit();
    ota_wifi_stop();
    s.ota_restart_ms = 0;
    particle_capture();
    scene_t back = s.ota_return_scene;
    if (back == SC_OTA_WIFI || back == SC_MODE_CONFIRM) {
        back = SC_DEVICE;
    }
    s.scene = back;
    s.scene_ms = now_ms();
    s.last_input_ms = now_ms();
    particle_transition_start();
}

static bool enter_settings_mode(void)
{
    if (!v2_bridge_set_settings_mode(true)) {
        return false;
    }
    profile_ext_cancel_now();
    s.monitor = false;
    s.slide_active = false;
    s.params_loaded = false;
    s.load_requested = false;
    s.rebuild_pending = false;
    s.reload_scheduled = false;
    s.refresh_quiet = false;
    s.hnav_dir = 0;
    s.menu_n = 0;
    s.menu_sel = 0;
    s.menu_top = 0;
    s.menu_dir = 0;
    s.menu_stack_n = 0;
    s.quick_edit = false;
    s.quick_sel = 0;
    s.quick_rows = 0;
    for (int i = 0; i < 8; i++) {
        s.quick_id[i] = -1;
        s.quick_opt[i] = 0;
        s.quick_cnt[i] = 0;
    }
    s.model_edit = false;
    s.id_model_match = -1;
    // The bridge keeps forwarding and the driver keeps its link/device-info
    // state; request an immediate status refresh for the setup pages.
    s.next_rx_req_ms = 0;
    s.rf_refresh_ms = 0;
    s.scene = SC_DEVICE;
    s.scene_ms = now_ms();
    s.last_poll_ms = now_ms() - 100;
    s.last_input_ms = now_ms();
    s.toast[0] = '\0';
    ESP_LOGI(TAG, "settings mode ON (RC forwarding continues)");
    return true;
}

static void leave_settings_mode(void)
{
    v2_bridge_set_settings_mode(false);
    s.monitor = true;
    s.slide_active = false;
    s.params_loaded = false;
    s.load_requested = false;
    s.rebuild_pending = false;
    s.reload_scheduled = false;
    s.hnav_dir = 0;
    s.scene = SC_DEVICE;
    s.scene_ms = now_ms();
    s.last_input_ms = now_ms();
    s.toast[0] = '\0';
    ESP_LOGI(TAG, "settings mode OFF (RC forwarding continues)");
}

static void mode_confirm_open(mode_confirm_kind_t kind)
{
    particle_capture();
    s.mode_confirm_kind = kind;
    s.mode_confirm_back = s.scene;
    s.mode_confirm_sel = 0;
    s.mode_confirm_from = 0;
    s.mode_confirm_ms = 0;
    s.ota_hold_active = false;
    s.hnav_dir = 0;
    s.scene = SC_MODE_CONFIRM;
    s.scene_ms = now_ms();
    s.last_input_ms = now_ms();
    particle_transition_start();
}

// Leave the confirm page through the same particle dissolve/reassemble
// transition; the outgoing confirm frame is already in the framebuffer.
static void mode_confirm_close_to(scene_t target)
{
    particle_capture();
    s.scene = target;
    s.scene_ms = now_ms();
    s.last_input_ms = now_ms();
    particle_transition_start();
}

static void ble_prompt_post_result(uint8_t decision)
{
    portENTER_CRITICAL(&s_ble_prompt_lock);
    s_bp_result_session = s.ble_prompt_session;
    s_bp_result_decision = decision;
    s_bp_result_pending = true;
    portEXIT_CRITICAL(&s_ble_prompt_lock);
}

static void ble_prompt_close_scene(scene_t back, uint32_t now)
{
    if (back == SC_MODE_CONFIRM || back == SC_OTA_WIFI) {
        back = SC_DEVICE;
    }
    s.last_input_ms = now;
    scene_ripple_at(back, -1, LCD_H_RES / 2, LCD_V_RES / 2);
}

static void ble_prompt_finish(uint8_t decision, uint32_t now)
{
    if (!s.ble_prompt_active) {
        return;
    }
    ble_prompt_post_result(decision);
    s.ble_prompt_active = false;
    ble_prompt_close_scene(s.ble_prompt_back, now);
}

/* Called from poll_crsf() in the UI task. Opens the modal with a centre
 * ripple and closes it with the reverse ripple; a BLE-side cancel/timeout
 * dismisses the prompt the same way without posting a decision. */
static void ble_prompt_ui_poll(uint32_t now)
{
    if (s.particle_active) {
        return;
    }
    uint32_t req_id;
    uint8_t req_kind;
    uint32_t req_session;
    uint32_t req_code;
    uint8_t req_count;
    uint32_t dismiss_id;
    uint32_t dismiss_session;
    portENTER_CRITICAL(&s_ble_prompt_lock);
    req_id = s_bp_req_id;
    req_kind = s_bp_req_kind;
    req_session = s_bp_req_session;
    req_code = s_bp_req_code;
    req_count = s_bp_req_count;
    dismiss_id = s_bp_dismiss_id;
    dismiss_session = s_bp_dismiss_session;
    portEXIT_CRITICAL(&s_ble_prompt_lock);

    if (dismiss_id != s_bp_seen_dismiss) {
        s_bp_seen_dismiss = dismiss_id;
        if (s.ble_prompt_active && dismiss_session == s.ble_prompt_session) {
            s.ble_prompt_active = false;
            ble_prompt_close_scene(s.ble_prompt_back, now);
            return;
        }
    }

    if (req_id == s_bp_seen_req || req_kind == 0) {
        return;
    }
    if (s.slide_active) {
        return;   /* retry on the next poll; do not consume the request */
    }
    s_bp_seen_req = req_id;
    const bool replacing_prompt =
        s.ble_prompt_active && s.scene == SC_MODE_CONFIRM &&
        (s.mode_confirm_kind == MODE_CONFIRM_PAIR ||
         s.mode_confirm_kind == MODE_CONFIRM_CLEAR);
    if (!replacing_prompt) {
        s.ble_prompt_back =
            (s.scene == SC_MODE_CONFIRM || s.scene == SC_OTA_WIFI)
                ? SC_DEVICE : s.scene;
    }
    s.ble_prompt_active = true;
    s.ble_prompt_session = req_session;
    s.ble_prompt_code = req_code;
    s.ble_prompt_count = req_count;
    s.ble_prompt_opened_ms = now;
    s.mode_confirm_kind = (req_kind == V2_UI_BLE_PROMPT_PAIR)
                              ? MODE_CONFIRM_PAIR : MODE_CONFIRM_CLEAR;
    s.mode_confirm_back = s.ble_prompt_back;
    s.mode_confirm_sel = 0;
    s.mode_confirm_from = 0;
    s.mode_confirm_ms = 0;
    s.ota_hold_active = false;
    s.hnav_dir = 0;
    scene_ripple_at(SC_MODE_CONFIRM, 1, LCD_H_RES / 2, LCD_V_RES / 2);
    s.last_input_ms = now;
}

// Forwarding-mode pages form one horizontal ring: the device home page
// followed by the six telemetry pages. LEFT/RIGHT step through it cyclically
// with a horizontal dissolve transition (RIGHT moves forward, LEFT backward).
#define MONITOR_PAGE_COUNT (MONITOR_TLM_PAGE_COUNT + 1)
static const scene_t k_monitor_pages[MONITOR_PAGE_COUNT] = {
    SC_DEVICE,
    SC_TLM_LINK, SC_TLM_BAT, SC_TLM_CH,
    SC_TLM_GPS, SC_TLM_ATT, SC_TLM_MON,
};

static int monitor_page_index(scene_t scene)
{
    for (int i = 0; i < MONITOR_PAGE_COUNT; i++) {
        if (k_monitor_pages[i] == scene) {
            return i;
        }
    }
    return -1;
}

static void monitor_page_step(int dir)
{
    int idx = monitor_page_index(s.scene);
    if (idx < 0) {
        idx = 0;
    }
    idx = (idx + dir + MONITOR_PAGE_COUNT) % MONITOR_PAGE_COUNT;
    scene_slide(k_monitor_pages[idx], 1, dir);
}

static void handle_key(const v2_key_event_t *ev)
{
    const bool press = ev->evt == V2_KEY_EVT_PRESS;
    const bool repeat = ev->evt == V2_KEY_EVT_REPEAT;
    const bool longp = ev->evt == V2_KEY_EVT_LONG;

    s.last_input_ms = now_ms();

    if (s.particle_active) {
        return;
    }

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

    if (s.scene == SC_MODE_CONFIRM) {
        if (s.mode_confirm_kind == MODE_CONFIRM_PAIR ||
            s.mode_confirm_kind == MODE_CONFIRM_CLEAR) {
            if (!s.ble_prompt_active) {
                return;
            }
            if ((ev->key == V2_KEY_UP || ev->key == V2_KEY_DOWN) && press) {
                const uint8_t next = (ev->key == V2_KEY_UP) ? 0 : 1;
                if (next != s.mode_confirm_sel) {
                    s.mode_confirm_from = s.mode_confirm_sel;
                    s.mode_confirm_sel = next;
                    s.mode_confirm_ms = now_ms();
                }
            } else if (ev->key == V2_KEY_CENTER && press) {
                ble_prompt_finish(s.mode_confirm_sel == 0
                                      ? V2_UI_BLE_PROMPT_CONFIRM
                                      : V2_UI_BLE_PROMPT_CANCEL,
                                  now_ms());
            } else if (ev->key == V2_KEY_LEFT && press) {
                ble_prompt_finish(V2_UI_BLE_PROMPT_CANCEL, now_ms());
            }
            return;
        }
        if ((ev->key == V2_KEY_UP || ev->key == V2_KEY_DOWN) && press) {
            const uint8_t next = (ev->key == V2_KEY_UP) ? 0 : 1;
            if (next != s.mode_confirm_sel) {
                s.mode_confirm_from = s.mode_confirm_sel;
                s.mode_confirm_sel = next;
                s.mode_confirm_ms = now_ms();
            }
            return;
        }
        if (ev->key == V2_KEY_CENTER && press) {
            if (s.mode_confirm_sel == 0) {
                if ((s.mode_confirm_kind == MODE_CONFIRM_OTA ||
                     s.mode_confirm_kind == MODE_CONFIRM_ENTER_SETUP) &&
                    v2_bridge_ble_config_active()) {
                    toast("BLE CONFIG MODE");
                    mode_confirm_close_to(s.mode_confirm_back);
                    return;
                }
                if (s.mode_confirm_kind == MODE_CONFIRM_OTA) {
                    ota_scene_enter_from_confirm();
                    return;
                }
                particle_capture();
                if (s.mode_confirm_kind == MODE_CONFIRM_EXIT_SETUP) {
                    leave_settings_mode();
                } else if (!enter_settings_mode()) {
                    toast("BLE CONFIG MODE");
                    mode_confirm_close_to(s.mode_confirm_back);
                    return;
                }
                s.scene_ms = now_ms();
                s.last_input_ms = now_ms();
                particle_transition_start();
            } else {
                mode_confirm_close_to(s.mode_confirm_back);
            }
            return;
        }
        if (ev->key == V2_KEY_LEFT && press) {
            if (s.mode_confirm_kind != MODE_CONFIRM_OTA) {
                mode_confirm_close_to(s.mode_confirm_back);
            }
            return;
        }
        return;
    }

    // Long-press CENTER toggles settings mode from anywhere outside OTA.
    if (longp && ev->key == V2_KEY_CENTER) {
        if (v2_bridge_ble_config_active()) {
            toast("BLE CONFIG MODE");
            return;
        }
        mode_confirm_open(s.monitor ? MODE_CONFIRM_ENTER_SETUP
                                    : MODE_CONFIRM_EXIT_SETUP);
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
        if (ev->key == V2_KEY_LEFT || ev->key == V2_KEY_RIGHT) {
            const int hdir = ev->key == V2_KEY_RIGHT ? 1 : -1;
            if (press) {
                s.hnav_dir = (int8_t)hdir;
            } else if (longp) {
                s.hnav_dir = 0;
                scene_slide(SC_DEVICE, 1, hdir);
            } else if (ev->evt == V2_KEY_EVT_RELEASE) {
                if (s.hnav_dir == (int8_t)hdir) {
                    s.hnav_dir = 0;
                    const int next = quick_page_step(s.quick_page, hdir);
                    if (next < 0) {
                        scene_slide(SC_DEVICE, 1, hdir);
                    } else {
                        quick_goto(next);
                        slide_begin(1, hdir);
                    }
                }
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
            int cx, cy;
            profile_slot_center(s.profile_slot, &cx, &cy);
            scene_ripple_at(SC_PROFILE_SLOT, 1, cx, cy);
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
        } else if ((ev->key == V2_KEY_LEFT || ev->key == V2_KEY_RIGHT) &&
                   (press || longp)) {
            // either side contracts back into the slot card it came from
            int cx, cy;
            profile_slot_center(s.profile_slot, &cx, &cy);
            scene_ripple_at(SC_PROFILE, -1, cx, cy);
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
                    profile_start_apply(false);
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

    if (s.scene == SC_ABOUT) {
        if (ev->key == V2_KEY_DOWN && press) {
            scene_t back = s.about_back;
            if (back == SC_ABOUT) {
                back = SC_DEVICE;
            }
            scene_slide(back, 0, 1);
        }
        return;
    }

    if (s.monitor) {
        if (ev->key == V2_KEY_DOWN) {
            const uint32_t tnow = now_ms();
            if (ev->evt == V2_KEY_EVT_PRESS && s.scene == SC_DEVICE) {
                if (v2_bridge_ble_config_active()) {
                    s.ota_hold_active = false;
                    toast("BLE CONFIG MODE");
                } else {
                    s.ota_hold_active = true;
                    s.ota_hold_ms = tnow;
                }
            } else if ((ev->evt == V2_KEY_EVT_REPEAT ||
                        ev->evt == V2_KEY_EVT_LONG) &&
                       s.ota_hold_active && s.scene == SC_DEVICE) {
                if (v2_bridge_ble_config_active()) {
                    s.ota_hold_active = false;
                    toast("BLE CONFIG MODE");
                } else if ((uint32_t)(tnow - s.ota_hold_ms) >= V2_OTA_HOLD_MS) {
                    s.ota_hold_active = false;
                    mode_confirm_open(MODE_CONFIRM_OTA);
                }
            } else if (ev->evt == V2_KEY_EVT_RELEASE) {
                s.ota_hold_active = false;
            }
            return;
        }
        if (ev->key == V2_KEY_LEFT || ev->key == V2_KEY_RIGHT) {
            const int mdir = ev->key == V2_KEY_RIGHT ? 1 : -1;
            if (press) {
                s.hnav_dir = (int8_t)mdir;
            } else if (longp) {
                s.hnav_dir = 0;
                if (s.scene != SC_DEVICE) {
                    scene_slide(SC_DEVICE, 1, mdir);
                }
            } else if (ev->evt == V2_KEY_EVT_RELEASE) {
                if (s.hnav_dir == (int8_t)mdir) {
                    s.hnav_dir = 0;
                    monitor_page_step(mdir);
                }
            }
        } else if (ev->key == V2_KEY_UP && press) {
            s.about_back = s.scene;
            scene_slide(SC_ABOUT, 0, -1);
        } else if (ev->key == V2_KEY_CENTER && press && s.scene == SC_TLM_CH) {
            s.ch_numeric = !s.ch_numeric;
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
        if (crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS) {
            open_param_tree();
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
        if (crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS) {
            return;
        }
        s.bind_sel = 1;   // BIND is preselected on entry
        s.uid_req_ms = 0;
        s.sel_from = 1;
        s.sel_anim_ms = 0;
        scene_slide(SC_BINDING, 0, 1);
    } else if (ev->key == V2_KEY_UP) {
        /* UP opens PROFILE on release so holding it can open the shared
         * parameter tree without the page switch swallowing the long press. */
        if (ev->evt == V2_KEY_EVT_PRESS) {
            s.up_hold_used = false;
        } else if (ev->evt == V2_KEY_EVT_LONG) {
            s.up_hold_used = true;
            open_param_tree();
        } else if (ev->evt == V2_KEY_EVT_RELEASE) {
            if (!s.up_hold_used &&
                crsf_driver_get_module_family() != CRSF_MODULE_FAMILY_TBS) {
                profiles_refresh_meta();
                s.profile_sel = 0;
                scene_slide(SC_PROFILE, 0, -1);
            }
            s.up_hold_used = false;
        }
    }
}

// ---------------------------------------------------------------- polling

static void poll_crsf(uint32_t now)
{
    crsf_driver_get_status_snapshot(&s.status);
    crsf_driver_get_link_stats_snapshot(&s.link);
    crsf_driver_get_monitor_snapshot(&s.mon);
    crsf_driver_get_telemetry_snapshot(&s.tlm);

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
            hist_push((uint8_t)s.link.uplink_lq);
        } else {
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
            s.params_load_seq++;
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

    ble_prompt_ui_poll(now);
    profile_ble_poll(now);

    if (s.monitor) {
        if (s_apply_active && s_apply_external) {
            profile_apply_step(now);
        }
        return;
    }

    profile_apply_step(now);

    if (s.rebuild_pending) {
        s.rebuild_pending = false;
        s.params_loaded = true;
        s.load_requested = false;
        s.params_rev = crsf_params_get_revision();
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
        if (crsf_driver_trigger_param_load()) {
            s.load_requested = true;
            toast("LOADING PARAMS");
        } else if (crsf_driver_param_load_active()) {
            s.load_requested = true;
        }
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
        s.scene = SC_DEVICE;
        s.scene_ms = now;
        s.last_draw_ms = now;
        s.last_poll_ms = now;
        s.last_hist_ms = now;
        s.last_fps_ms = now;
        s.last_input_ms = now;
        s.ota_hold_active = false;
        s.hnav_dir = 0;
    }

    while (1) {
        now = now_ms();

        v2_key_event_t ev;
        bool key_seen = false;
        while (v2_key_poll(&ev)) {
            handle_key(&ev);
            key_seen = true;
        }

        // BLE config ownership: show the pending enter/exit toast and keep the
        // local UI in monitor mode. A confirm page opened before BLE took over
        // is dismissed instead of being allowed to enter settings/OTA.
        const int8_t ble_note = s_ble_notify_pending;
        if (ble_note >= 0 && !s.particle_active) {
            s_ble_notify_pending = -1;
            toast(ble_note ? "BLE CONFIG ON" : "BLE CONFIG OFF");
        }
        if (v2_bridge_ble_config_active() && !s.particle_active &&
            s.scene == SC_MODE_CONFIRM &&
            (s.mode_confirm_kind == MODE_CONFIRM_ENTER_SETUP ||
             s.mode_confirm_kind == MODE_CONFIRM_OTA)) {
            mode_confirm_close_to(SC_DEVICE);
        }

        if (s.scene == SC_BIND && (int32_t)(now - s.scene_ms) >= 15000) {
            go_home();
        }

        if ((int32_t)(now - s.last_poll_ms) >= 100) {
            s.last_poll_ms = now;
            poll_crsf(now);
        }

        // Helper OTA hotspot: opened from the monitor home page confirm page.
        // A module connection closes it, unless an upload is running; an
        // upload locks the page until it completes and the device reboots.
        if (s.scene != SC_OTA_WIFI && ota_wifi_running()) {
            v2_bridge_ota_exit();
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
            } else if (s.status.connected && !ota_wifi_busy() &&
                       !s.particle_active) {
                ota_scene_leave();
                toast("MODULE CONNECTED");
            }
        }

        const uint32_t val_dur = motion_dur(V2_UI_VAL_MS);
        const uint32_t btn_dur = motion_dur(PROFILE_BTN_ANIM_MS);
        const uint32_t mode_dur = motion_dur(MODE_CONFIRM_ANIM_MS);
        const bool val_anim =
            (s.scene == SC_QUICK && s.quick_val_ms != 0 &&
             (int32_t)(now - s.quick_val_ms) < (int32_t)val_dur) ||
            (s.scene == SC_MODEL && s.model_val_ms != 0 &&
             (int32_t)(now - s.model_val_ms) < (int32_t)val_dur);
        const bool row_anim =
            (s.scene == SC_QUICK && s.quick_sel_ms != 0 &&
             (int32_t)(now - s.quick_sel_ms) < (int32_t)val_dur &&
             s.quick_sel_from != s.quick_sel) ||
            (s.scene == SC_MODEL && s.model_row_ms != 0 &&
             (int32_t)(now - s.model_row_ms) < (int32_t)val_dur &&
             s.model_row_from != (int8_t)s.model_row);
        const bool prompt_ripple =
            s.ble_prompt_active && s.scene == SC_MODE_CONFIRM &&
            s.ble_prompt_opened_ms != 0 &&
            (int32_t)(now - s.ble_prompt_opened_ms) <
                (int32_t)motion_dur(PROMPT_RIPPLE_MS);
        const bool prof_anim =
            (s.scene == SC_PROFILE && s.profile_sel_ms != 0 &&
             (int32_t)(now - s.profile_sel_ms) < (int32_t)val_dur) ||
            (s.scene == SC_PROFILE_SLOT && s.profile_btn_ms != 0 &&
             (int32_t)(now - s.profile_btn_ms) < (int32_t)btn_dur) ||
            (s.scene == SC_MODE_CONFIRM && s.mode_confirm_ms != 0 &&
             (int32_t)(now - s.mode_confirm_ms) < (int32_t)mode_dur &&
             s.mode_confirm_from != s.mode_confirm_sel) ||
            prompt_ripple;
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
        // Forwarding mode has no antenna icon on the device page; redraw
        // the page normally so the RSSI / LQ values refresh. The ELRS
        // layout has no icon either, so keep the sweep off there too.
        const bool ant_flow = s.scene == SC_DEVICE && s.status.connected &&
                              !s.monitor && !s.slide_active &&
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
            s.particle_active
                ? V2_UI_FLOW_FRAME_MS
                : ((val_anim || row_anim || prof_anim)
                       ? V2_UI_ANIM_FRAME_MS
                       : ((s.slide_active || hatch_flow || ant_flow || pad_flow)
                              ? (s_bg_animating ? V2_UI_FRAME_MS : V2_UI_FLOW_FRAME_MS)
                              : (ota_busy ? V2_OTA_PROGRESS_MS
                                          : ((s.monitor &&
                                              v2_theme_ui_style() != V2_THEME_UI_ELRS)
                                                 ? V2_UI_MONITOR_FRAME_MS
                                                 : V2_UI_FRAME_MS))));
        // a flow-only frame skips draw_scene, so re-sync the whole panel
        // every V2_UI_FLOW_SYNC_MS to pick up anything else that changed
        const bool flow_sync =
            (int32_t)(now - s.last_full_ms) >= V2_UI_FLOW_SYNC_MS;
        if (key_seen ||
            (int32_t)(now - s.last_draw_ms) >= (int32_t)frame_ms) {
            s.last_draw_ms = now;
            if (s.particle_active) {
                // full-screen particle dissolve / reassembly; sample a fresh
                // tick because the triggering key ran after `now` was taken
                (void)particle_frame(now_ms());
            } else if (hatch_flow && s.hatch_flush_on && !flow_sync &&
                       !s_bg_animating) {
                // flow-only frame: repaint the hatch rect and flush just that
                // band (a full-frame flush would take ~13 ms over SPI)
                quick_draw_hatch(s.hatch_x, s.hatch_y, s.hatch_w, 7,
                                 motion_hatch_phase(now));
                v2_display_flush_strip(s.hatch_x, s.hatch_y, s.hatch_w, 7, 0);
            } else if (ant_flow && s.ant_flush_on && !flow_sync &&
                       !s_bg_animating) {
                // arc sweep frame: repaint the icon rect and push its four
                // 8-row strips
                draw_antenna_icon(ANT_ICON_X, ANT_ICON_Y, s.rf_ant,
                                  (int)((now / motion_dur(V2_UI_ANT_STEP_MS)) % 3));
                for (int ay = ANT_ICON_Y; ay < ANT_ICON_Y + ICON_H; ay += 8) {
                    v2_display_flush_strip(ANT_ICON_X, ay, ICON_W, 8, 0);
                }
            } else if (pad_flow && s.pad_flush_on && !flow_sync &&
                       !s_bg_animating) {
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
                const int phase = motion_hatch_phase(now);
                if (phase != s.live_phase) {
                    live_hatch(phase);
                    live_hatch_flush();
                    s.live_phase = phase;
                }
            } else {
                draw_scene();
                if (s.slide_active) {
                    // reveal the new page as a band; the rest of the panel
                    // still shows the previous page (no second framebuffer).
                    // Use a fresh tick: the key that started this transition
                    // was handled after `now` was sampled, so subtracting
                    // slide_start_ms from it underflows and ends the
                    // transition on its first frame.
                    const uint32_t draw_now = now_ms();
                    const uint32_t el = draw_now - s.slide_start_ms;
                    const uint32_t slide_dur = motion_dur(V2_UI_SLIDE_MS);
                    if ((int32_t)(el - slide_dur) >= 0) {
                        s.slide_active = false;
                        v2_display_flush();
                    } else {
                        int stage = motion_stage(el, slide_dur,
                                                 V2_UI_DISSOLVE_STEPS);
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

bool v2_ui_profile_get_meta(uint8_t slot, v2_profile_meta_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (slot >= PROFILE_SLOTS) {
        return false;
    }
    profile_blob_t *b = (profile_blob_t *)malloc(sizeof(*b));
    if (!b) {
        return false;
    }
    const bool valid = profile_read_slot(slot, b);
    if (valid) {
        out->occupied = true;
        out->model = b->model;
        out->param_count = b->count;
        profile_copy_str(out->device, sizeof(out->device), b->device);
    }
    free(b);
    return valid;
}

uint8_t v2_ui_profile_save(uint8_t slot)
{
    if (slot >= PROFILE_SLOTS) {
        return V2_PROFILE_SAVE_BAD_SLOT;
    }
    if (!crsf_params_is_loaded(MODULE_ID)) {
        return V2_PROFILE_SAVE_NOT_LOADED;
    }
    profile_blob_t *b = (profile_blob_t *)malloc(sizeof(*b));
    if (!b) {
        return V2_PROFILE_SAVE_STORAGE_ERROR;
    }
    if (!profile_collect(b)) {
        free(b);
        return V2_PROFILE_SAVE_EMPTY;
    }
    const bool ok = profile_write_slot(slot, b);
    free(b);
    return ok ? V2_PROFILE_SAVE_OK : V2_PROFILE_SAVE_STORAGE_ERROR;
}

bool v2_ui_profile_apply_request(uint8_t slot)
{
    if (slot >= PROFILE_SLOTS) {
        return false;
    }
    bool accepted = false;
    portENTER_CRITICAL(&s_profile_ext_lock);
    if (s_ext_apply_state != V2_PROFILE_APPLY_RUNNING) {
        s_ext_apply_req = (int8_t)slot;
        s_ext_apply_cancel = false;
        s_ext_apply_state = V2_PROFILE_APPLY_RUNNING;
        s_ext_apply_error = V2_PROFILE_ERR_NONE;
        s_ext_apply_processed = 0;
        s_ext_apply_total = 0;
        accepted = true;
    }
    portEXIT_CRITICAL(&s_profile_ext_lock);
    return accepted;
}

void v2_ui_profile_apply_cancel(void)
{
    portENTER_CRITICAL(&s_profile_ext_lock);
    if (s_ext_apply_state == V2_PROFILE_APPLY_RUNNING) {
        s_ext_apply_cancel = true;
    } else {
        s_ext_apply_req = PROFILE_EXT_SLOT_NONE;
        s_ext_apply_cancel = false;
        s_ext_apply_state = V2_PROFILE_APPLY_IDLE;
        s_ext_apply_error = V2_PROFILE_ERR_NONE;
        s_ext_apply_processed = 0;
        s_ext_apply_total = 0;
    }
    portEXIT_CRITICAL(&s_profile_ext_lock);
}

void v2_ui_profile_apply_get_status(v2_profile_apply_status_t *out)
{
    if (!out) {
        return;
    }
    portENTER_CRITICAL(&s_profile_ext_lock);
    out->state = s_ext_apply_state;
    out->error = s_ext_apply_error;
    out->processed = s_ext_apply_processed;
    out->total = s_ext_apply_total;
    portEXIT_CRITICAL(&s_profile_ext_lock);
}

/* Whether a page transition is still on screen. The ELRS pages animate all
 * the time now, so "the last two frames are identical" no longer tells a
 * finished dissolve from a running one; a test needs the firmware's own flag. */
uint8_t v2_ui_slide_active(void)
{
    return s.slide_active ? 1 : 0;
}

/* 1 while the UI is in forwarding/monitor mode (bridge home + telemetry pages),
 * 0 in settings mode. Lets the editor's preview enter settings mode after boot. */
uint8_t v2_ui_monitor_mode(void)
{
    return s.monitor ? 1 : 0;
}

/* 1 while the OTA Wi-Fi page/hotspot owns the mode claim. Read through the
 * bridge's lock-protected claim rather than touching UI state from the BLE
 * task, so OTA and BLE config cannot overlap. */
uint8_t v2_ui_ota_active(void)
{
    return v2_bridge_ota_active() ? 1 : 0;
}

void v2_ui_ble_config_notify(bool active)
{
    s_ble_notify_pending = active ? 1 : 0;
}

bool v2_ui_ble_prompt_show(uint8_t kind, uint32_t session, uint32_t code,
                           uint8_t count)
{
    if (kind != V2_UI_BLE_PROMPT_PAIR && kind != V2_UI_BLE_PROMPT_CLEAR) {
        return false;
    }
    portENTER_CRITICAL(&s_ble_prompt_lock);
    s_bp_req_kind = kind;
    s_bp_req_session = session;
    s_bp_req_code = code;
    s_bp_req_count = count;
    s_bp_req_id++;
    s_bp_result_pending = false;
    portEXIT_CRITICAL(&s_ble_prompt_lock);
    return true;
}

void v2_ui_ble_prompt_close(uint32_t session)
{
    portENTER_CRITICAL(&s_ble_prompt_lock);
    s_bp_dismiss_session = session;
    s_bp_dismiss_id++;
    portEXIT_CRITICAL(&s_ble_prompt_lock);
}

bool v2_ui_ble_prompt_poll(uint32_t session, uint8_t *decision)
{
    if (!decision) {
        return false;
    }
    bool got = false;
    portENTER_CRITICAL(&s_ble_prompt_lock);
    if (s_bp_result_pending && s_bp_result_session == session) {
        *decision = s_bp_result_decision;
        s_bp_result_pending = false;
        got = true;
    }
    portEXIT_CRITICAL(&s_ble_prompt_lock);
    return got;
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
    memset(&s, 0, sizeof(s));
    s.id_rate = s.id_power = s.id_tlm = s.id_temp = s.id_dynamic = -1;
    s.id_model_match = -1;
    s.lock_cmd_id = -1;
    profiles_refresh_meta();
    // Boot into the passive bridge/monitor UI; long-press CENTER opens the
    // confirm page to enter settings mode.
    s.monitor = true;

    if (v2_display_init() != ESP_OK) {
        ESP_LOGW(TAG, "display init failed; UI will run without a panel");
    }

    ESP_LOGI(TAG, "boot mode: BRIDGE MONITOR");
    xTaskCreate(v2_ui_task, "v2_ui", 8192, NULL, 2, NULL);
}
