/*
 * Host side of the wasm simulator: drives the REAL v2_ui.c task from JS.
 *
 * v2_ui_task() is an infinite loop gated by vTaskDelay(). Here vTaskDelay
 * advances a virtual clock and, once the requested budget is spent, calls an
 * imported function that throws a JS exception. That unwinds the wasm frames
 * and hands control back to JS, so no setjmp is needed (setjmp/longjmp require
 * the wasm exception-handling proposal, which no shipping engine implements).
 *
 * The unwind does NOT lose the loop position: all loop state is file-scope in
 * v2_ui.c and the one-time boot setup is behind a `booted` guard, so the next
 * call resumes where the throw happened. Measured: stepping 8000 ms in 16 ms
 * frames produces byte-identical panel output and the same push count as one
 * 8000 ms run.
 *
 * Two things the JS side must do, both verified necessary:
 *   - restore __stack_pointer after every aborted step, or each step leaks
 *     ~1359 bytes of stack (3000 steps = 4 MB);
 *   - call sim_boot() once, which mirrors v2_main.c's init order. Skipping
 *     v2_theme_init() leaves the palette zeroed and the panel renders black.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "nvs.h"

#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"

#include "crsf_driver.h"
#include "crsf_params.h"
#include "halfduplex_uart.h"
#include "ota_wifi.h"
#include "v2_anim.h"
#include "v2_assets.h"
#include "v2_display.h"
#include "v2_font.h"
#include "v2_key.h"
#include "v2_theme.h"
#include "v2_ui.h"

/* Supplied by the partition shim. */
void sim_partition_set(const uint8_t *blob, uint32_t len);
const uint8_t *sim_partition_blob(void);
uint32_t sim_partition_len(void);

/* Provided by the JS host: throws to end the current run. */
extern void js_yield(void) __attribute__((import_module("env"), import_name("js_yield")));

/* ------------------------------------------------------------------ clock */

static uint32_t s_now_ms;
static uint32_t s_deadline_ms;
static bool s_in_task;

TickType_t xTaskGetTickCount(void)
{
    return (TickType_t)s_now_ms;
}

void vTaskDelay(TickType_t ticks)
{
    s_now_ms += (uint32_t)ticks;
    if (s_in_task && (int32_t)(s_now_ms - s_deadline_ms) >= 0) {
        js_yield();
    }
}

static void (*s_task_fn)(void *);
static void *s_task_arg;

BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack,
                       void *arg, int prio, TaskHandle_t *out)
{
    (void)name; (void)stack; (void)prio; (void)out;
    s_task_fn = fn;
    s_task_arg = arg;
    return pdPASS;
}

void vTaskDelete(TaskHandle_t t) { (void)t; }

QueueHandle_t xQueueCreate(uint32_t len, uint32_t item) { (void)len; (void)item; return NULL; }
BaseType_t xQueueReceive(QueueHandle_t q, void *out, TickType_t wait)
{ (void)q; (void)out; (void)wait; return pdFALSE; }
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{ (void)q; (void)item; (void)wait; return pdFALSE; }

/* ------------------------------------------------------------ esp shims */

void *heap_caps_malloc(size_t n, int caps) { (void)caps; return malloc(n); }
void esp_restart(void) {}
void halfduplex_uart_set_baudrate(uint32_t b) { (void)b; }
bool halfduplex_uart_get_inverted(void) { return true; }

static int s_gpio_mode_level = 1;   /* IO7 high = master mode */
int gpio_config(const gpio_config_t *c) { (void)c; return 0; }
int gpio_set_level(gpio_num_t p, uint32_t l) { (void)p; (void)l; return 0; }
int gpio_get_level(gpio_num_t p) { return p == GPIO_NUM_7 ? s_gpio_mode_level : 0; }
int gpio_set_pull_mode(gpio_num_t p, gpio_pull_mode_t m) { (void)p; (void)m; return 0; }

/*
 * The five-way ladder, in raw ADC counts, from main/v2/v2_key.c. KEY_NONE is
 * the idle level the 10k pull-up produces.
 */
#define KEY_UP 1060
#define KEY_LEFT 1220
#define KEY_RIGHT 2000
#define KEY_DOWN 2500
#define KEY_CENTER 750
#define KEY_NONE 4095

/*
 * Interactive hold: the on-screen joystick keeps a key down for as long as the
 * pointer is held, so the firmware's own debounce, auto-repeat and long-press
 * timing play out in real order. A hold wins over the scripted timeline: a
 * pointer and a scripted tap cannot happen at once, and a stale script must not
 * silence the stick.
 */
static int s_held_adc = KEY_NONE;
static int s_adc_unit;
/* Defined in the schedule section below; the ADC shim needs them early. */
#define SCRIPT_MAX 32
static int s_script_n;
static int adc_at(uint32_t t);
int adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *c, adc_oneshot_unit_handle_t *out)
{ (void)c; *out = &s_adc_unit; return 0; }
int adc_oneshot_config_channel(adc_oneshot_unit_handle_t h, adc_channel_t ch,
                               const adc_oneshot_chan_cfg_t *c)
{ (void)h; (void)ch; (void)c; return 0; }
int adc_oneshot_read(adc_oneshot_unit_handle_t h, adc_channel_t ch, int *out)
{
    (void)h; (void)ch;
    *out = s_held_adc != KEY_NONE
               ? s_held_adc
               : (s_script_n > 0 ? adc_at(s_now_ms) : KEY_NONE);
    return 0;
}

int nvs_open(const char *ns, int mode, nvs_handle_t *out) { (void)ns; (void)mode; *out = 1; return 0; }
int nvs_get_blob(nvs_handle_t h, const char *k, void *o, size_t *len)
{ (void)h; (void)k; (void)o; (void)len; return ESP_ERR_NVS_NOT_FOUND; }
int nvs_set_blob(nvs_handle_t h, const char *k, const void *v, size_t len)
{ (void)h; (void)k; (void)v; (void)len; return 0; }
int nvs_commit(nvs_handle_t h) { (void)h; return 0; }
void nvs_close(nvs_handle_t h) { (void)h; }

bool ota_wifi_start(void) { return false; }
void ota_wifi_stop(void) {}
bool ota_wifi_running(void) { return false; }
bool ota_wifi_busy(void) { return false; }
bool ota_wifi_done(void) { return false; }
bool ota_wifi_take_failed(void) { return false; }
int ota_wifi_percent(void) { return -1; }

/* ---------------------------------------------------- CRSF fake module */

static crsf_status_t s_status;
static crsf_link_stats_t s_link;
static crsf_monitor_t s_mon;
static crsf_elrs_status_t s_elrs;
static uint8_t s_model_id = 12;

esp_err_t crsf_driver_init(void) { return ESP_OK; }
const crsf_status_t *crsf_driver_get_status(void) { return &s_status; }
void crsf_driver_get_status_snapshot(crsf_status_t *out) { *out = s_status; }
QueueHandle_t crsf_driver_get_event_queue(void) { return NULL; }
void crsf_driver_get_link_stats_snapshot(crsf_link_stats_t *out) { *out = s_link; }
void crsf_driver_get_monitor_snapshot(crsf_monitor_t *out) { *out = s_mon; }
void crsf_driver_get_elrs_status_snapshot(crsf_elrs_status_t *out) { *out = s_elrs; }
uint8_t crsf_driver_get_model_id(void) { return s_model_id; }
void crsf_driver_send_model_id(uint8_t m) { s_model_id = m; }
void crsf_driver_set_listen_only(bool e) { (void)e; }
bool crsf_driver_request_elrs_status(void) { return true; }
bool crsf_driver_request_uid(void) { return true; }
bool crsf_driver_set_bind_phrase(const char *p, size_t n) { (void)p; (void)n; return true; }
bool crsf_driver_trigger_param_load(void) { return true; }
bool crsf_driver_write_param(uint8_t d, uint8_t f, const uint8_t *v, size_t n)
{ (void)d; (void)f; (void)v; (void)n; return true; }
uint32_t crsf_driver_get_current_baudrate(void) { return 3750000; }
uint32_t crsf_driver_get_current_period_ms(void) { return 4; }

/* ------------------------------------------------------------- schedule */

/*
 * One scripted press: hold `key_adc` from `at_ms` for `hold_ms`. A press is only
 * a press if it survives the firmware's own 3-sample debounce, so the hold is
 * always far longer than 3 loop ticks.
 */
typedef struct { uint32_t at_ms; uint32_t hold_ms; int key_adc; } press_t;

static press_t s_script[SCRIPT_MAX];

static int adc_at(uint32_t t)
{
    for (int i = 0; i < s_script_n; i++) {
        if (t >= s_script[i].at_ms && t < s_script[i].at_ms + s_script[i].hold_ms) {
            return s_script[i].key_adc;
        }
    }
    return KEY_NONE;
}

/* The key timeline is set up from JS before sim_run(), so one build can be
 * driven many ways - which is what makes this a test of the key path rather
 * than a recording of one hardcoded run. */
__attribute__((export_name("sim_clear_script")))
void sim_clear_script(void) { s_script_n = 0; s_held_adc = KEY_NONE; }

__attribute__((export_name("sim_add_press")))
void sim_add_press(uint32_t at_ms, uint32_t hold_ms, int key_adc)
{
    if (s_script_n >= SCRIPT_MAX) return;
    s_script[s_script_n].at_ms = at_ms;
    s_script[s_script_n].hold_ms = hold_ms;
    s_script[s_script_n].key_adc = key_adc;
    s_script_n++;
}

__attribute__((export_name("sim_key_code")))
int sim_key_code(const char *name);

/*
 * Interactive hold, in raw ladder values. The UI calls key_down when the
 * joystick leaves its dead zone and key_up on release; nothing is scheduled,
 * so the firmware samples the level every loop and produces PRESS, REPEAT and
 * LONG on its own clock - which is what makes a held joystick behave like the
 * physical switch instead of like a scripted tap.
 */
__attribute__((export_name("sim_key_down")))
void sim_key_down(int key_adc) { s_held_adc = key_adc; }

__attribute__((export_name("sim_key_up")))
void sim_key_up(void) { s_held_adc = KEY_NONE; }

/* --------------------------------------------------------------- exports */

/*
 * Load the parameter fixture through the real parser. Returns the number of
 * fields the cache accepted.
 *
 * Must run AFTER v2_ui_start(): that function memsets the UI state, so a
 * parameter load before it would be thrown away. sim_boot() calls this in the
 * right order; the export exists so a test can reload it.
 */
int load_params_fixture(void);

__attribute__((export_name("sim_boot")))
void sim_boot(void)
{
    s_now_ms = 0;
    /* A reboot is a fresh switch: nothing is held, or a stuck key from before
     * the reload would fire again on the first frame. */
    s_held_adc = KEY_NONE;
    s_status.connected = true;
    s_status.device_info_ready = true;
    strcpy(s_status.device_name, "ELRS 2.4GHz TX");
    /* The device page prints these; leaving them zero shows "FW 0.0.0". */
    s_status.fw_major = 3;
    s_status.fw_minor = 5;
    s_status.fw_revision = 0;
    s_link.valid = true;
    s_link.uplink_lq = 100;
    s_link.uplink_rssi1 = 62;
    s_link.uplink_rssi2 = 60;
    s_link.downlink_lq = 100;
    s_link.downlink_rssi = 58;
    s_link.uplink_snr = 9;
    s_link.rf_mode = 7;
    s_link.tx_power = 4;
    s_link.last_tick = 0;
    s_mon.total_frames = 1;
    s_mon.channels_valid = true;
    for (int i = 0; i < CRSF_CHANNELS_COUNT; i++) {
        s_mon.channels[i] = 992;
    }
    s_elrs.valid = true;
    s_elrs.connected = true;

    /* Same boot order as v2_main.c: assets, theme, font, then the UI. Without
     * v2_theme_init() the palette is zero-initialised, and with the UI reading
     * colours from the theme that means a black screen. */
    v2_theme_init();
    if (v2_theme_font_index() != 0xFF) {
        v2_font_set_active(v2_theme_font_index());
    }

    v2_ui_start();

    /*
     * After the UI has initialised its state, which memset(&s) wipes. The
     * firmware only resolves its name-matched rows (Rate, Power, Telem) once the
     * parameter cache is loaded, so without this the device page shows "--".
     */
    load_params_fixture();
    /*
     * The device reaches this through the parameter-loaded event. With no event
     * queue in the host, call it once so the name-matched rows (Rate, Power,
     * Telem) resolve instead of showing "--".
     */
    v2_ui_refresh_dashboard();
}

/*
 * Hand the firmware an assets container exactly as the editor packs it.
 *
 * The host build has no assets partition, so the container is supplied through
 * the test seam. v2_theme_init() on the host reads its payload from
 * v2_theme_test_set_cfg() rather than from the container, so the theme entry is
 * looked up here and handed over - the same bytes the device would read, which
 * is what makes this a real check of the editor/firmware layout contract.
 *
 * Returns 1 when the container parsed and the theme was accepted, 0 otherwise.
 */
__attribute__((export_name("sim_load_assets")))
int sim_load_assets(const uint8_t *blob, uint32_t len)
{
    sim_partition_set(blob, len);
    /*
     * v2_assets_init() only runs the partition mmap the first time: s_mapped is
     * static and stays true. A second sim_load_assets() in the same instance
     * therefore kept parsing the first buffer (and reported success even for a
     * corrupt container). Re-point the module at the shim's new copy through its
     * blob seam on every load; the first call still takes the real mmap path.
     */
    v2_assets_test_set_blob(sim_partition_blob(), sim_partition_len());
    if (!v2_assets_init()) {
        return 0;
    }
    v2_theme_init();
    if (v2_theme_font_index() != 0xFF) {
        v2_font_set_active(v2_theme_font_index());
    }
    return v2_theme_ready() ? 1 : 0;
}

__attribute__((export_name("sim_page_count")))
int sim_page_count(void) { return v2_theme_page_count(); }

__attribute__((export_name("sim_page_at")))
int sim_page_at(int i) { return v2_theme_page_at((uint8_t)i); }

__attribute__((export_name("sim_color_bg")))
int sim_color_bg(void) { return v2_theme_color_bg(); }

/* Which scene the firmware is showing, so the editor's page list can follow it. */
__attribute__((export_name("sim_scene")))
int sim_scene(void) { return (int)v2_ui_current_scene(); }

/* The quick page id on screen (0..5) - the page id, not the carousel position. */
__attribute__((export_name("sim_quick_page")))
int sim_quick_page(void) { return (int)v2_ui_current_quick_page(); }

/* The selected row on a quick page, so a test can prove that a held joystick
 * auto-repeats and that releasing stops the repeats. */
__attribute__((export_name("sim_quick_row")))
int sim_quick_row(void) { return (int)v2_ui_current_quick_row(); }

/* 1 while the page dissolve is still revealing the new scene. */
__attribute__((export_name("sim_slide_active")))
int sim_slide_active(void) { return (int)v2_ui_slide_active(); }

/* The layout the firmware resolved from the theme (0 classic, 1 ELRS). */
__attribute__((export_name("sim_ui_style")))
int sim_ui_style(void) { return (int)v2_theme_ui_style(); }

/* The rest of the palette, so a test can pin the defaults and prove a custom
 * theme reaches the UI instead of only being parsed. */
__attribute__((export_name("sim_theme_color_panel")))
int sim_theme_color_panel(void) { return v2_theme_color_panel(); }

__attribute__((export_name("sim_theme_color_accent")))
int sim_theme_color_accent(void) { return v2_theme_color_accent(); }

__attribute__((export_name("sim_theme_color_alert")))
int sim_theme_color_alert(void) { return v2_theme_color_alert(); }

__attribute__((export_name("sim_theme_color_text")))
int sim_theme_color_text(void) { return v2_theme_color_text(); }

__attribute__((export_name("sim_theme_color_text_dim")))
int sim_theme_color_text_dim(void) { return v2_theme_color_text_dim(); }

/* Run the real UI loop from t=0 to t=ms. Restarts the task, so call once. */
/*
 * Advance the virtual clock to `ms`. v2_ui_task() resumes from wherever the
 * previous step's throw left it, because every piece of loop state lives in
 * v2_ui.c's file-scope `s`. The budget is spent by throwing from vTaskDelay, so
 * control returns to JS at a frame boundary rather than mid-draw.
 */
__attribute__((export_name("sim_run")))
void sim_run(uint32_t ms)
{
    s_deadline_ms = ms;
    s_in_task = true;
    v2_ui_task(NULL);
    s_in_task = false;
}

__attribute__((export_name("sim_now")))
uint32_t sim_now(void) { return s_now_ms; }

__attribute__((export_name("sim_fb")))
const uint16_t *sim_fb(void) { return v2_display_golden_fb(); }
