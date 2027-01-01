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
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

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
void heap_caps_free(void *p) { free(p); }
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
 * the idle level the 10k pull-up produces. The firmware now maps calibrated
 * millivolts, so adc_cali_raw_to_voltage() below reproduces the curve measured
 * on the real board; these raw values still select the same keys.
 */
#define KEY_UP 2330
#define KEY_LEFT 2540
#define KEY_RIGHT 3325
#define KEY_DOWN 3820
#define KEY_CENTER 1615
#define KEY_NONE 4095

/*
 * Calibration points measured on the bridge board (raw count, millivolts),
 * straight from the comments in main/v2/v2_key.c plus the idle level. The host
 * has no eFuse calibration, so it interpolates this table instead: the firmware
 * keeps its real millivolt code path and picks the same keys.
 */
static const struct {
    int raw;
    int mv;
} s_cali_points[] = {
    {1617, 1160},   // CENTER, F1 2.7k
    {2395, 1707},   // UP,     F2 7.5k
    {2541, 1808},   // LEFT,   F3 18k
    {3472, 2442},   // RIGHT,  F4 30k
    {3825, 2670},   // DOWN,   F5 68k
    {4095, 2838},   // idle
};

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

/*
 * ADC calibration stand-in. The firmware converts raw counts to millivolts and
 * then matches the nearest calibrated key centre, so the shim interpolates the
 * measured table above (piecewise linear, clamped at both ends). Returns the
 * real ESP-IDF error code on a NULL handle, which the firmware treats as "no
 * calibration data" and falls back to raw counts - the same path the device
 * takes on a chip without calibration.
 */
int adc_cali_create_scheme_curve_fitting(
    const adc_cali_curve_fitting_config_t *config, adc_cali_handle_t *ret_handle)
{
    (void)config;
    if (ret_handle == NULL) {
        return -1;   /* ESP_ERR_INVALID_ARG */
    }
    *ret_handle = (adc_cali_handle_t)&s_cali_points[0];
    return 0;        /* ESP_OK */
}

int adc_cali_raw_to_voltage(adc_cali_handle_t handle, int raw, int *voltage)
{
    if (handle == NULL || voltage == NULL) {
        return -1;   /* ESP_ERR_INVALID_ARG */
    }
    const int n = (int)(sizeof(s_cali_points) / sizeof(s_cali_points[0]));
    if (raw <= s_cali_points[0].raw) {
        *voltage = s_cali_points[0].mv;
        return 0;
    }
    for (int i = 1; i < n; i++) {
        if (raw <= s_cali_points[i].raw) {
            const int raw0 = s_cali_points[i - 1].raw;
            const int raw1 = s_cali_points[i].raw;
            const int mv0 = s_cali_points[i - 1].mv;
            const int mv1 = s_cali_points[i].mv;
            *voltage = mv0 + (raw - raw0) * (mv1 - mv0) / (raw1 - raw0);
            return 0;
        }
    }
    *voltage = s_cali_points[n - 1].mv;
    return 0;
}

/*
 * In-memory NVS: the device stores its three profile slots in flash NVS. The
 * old stub always answered NOT_FOUND, so a profile saved on the Confirm page
 * came back as EMPTY and could never be applied - the simulator's profile
 * submenu looked broken. The UI only uses the "profiles" namespace, so a small
 * keyed list is enough; the store survives reboots like flash does.
 */
#define SIM_ERR_NVS_INVALID_LENGTH 0x1103

typedef struct nvs_sim_entry {
    char key[16];
    size_t len;
    uint8_t *data;
    struct nvs_sim_entry *next;
} nvs_sim_entry_t;

static nvs_sim_entry_t *s_nvs_entries;

static nvs_sim_entry_t *nvs_sim_find(const char *k)
{
    for (nvs_sim_entry_t *e = s_nvs_entries; e != NULL; e = e->next) {
        if (strncmp(e->key, k, sizeof(e->key)) == 0) {
            return e;
        }
    }
    return NULL;
}

int nvs_open(const char *ns, int mode, nvs_handle_t *out)
{
    (void)ns; (void)mode;
    *out = 1;
    return 0;
}
int nvs_get_blob(nvs_handle_t h, const char *k, void *o, size_t *len)
{
    (void)h;
    const nvs_sim_entry_t *e = nvs_sim_find(k);
    if (e == NULL || len == NULL) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (o == NULL || *len < e->len) {
        *len = e->len;
        return SIM_ERR_NVS_INVALID_LENGTH;
    }
    memcpy(o, e->data, e->len);
    *len = e->len;
    return 0;
}
int nvs_set_blob(nvs_handle_t h, const char *k, const void *v, size_t len)
{
    (void)h;
    nvs_sim_entry_t *e = nvs_sim_find(k);
    if (e == NULL) {
        e = (nvs_sim_entry_t *)calloc(1, sizeof(*e));
        if (e == NULL) {
            return ESP_FAIL;
        }
        snprintf(e->key, sizeof(e->key), "%s", k);
        e->next = s_nvs_entries;
        s_nvs_entries = e;
    }
    uint8_t *copy = (uint8_t *)malloc(len > 0 ? len : 1);
    if (copy == NULL) {
        return ESP_FAIL;
    }
    if (len > 0) {
        memcpy(copy, v, len);
    }
    free(e->data);
    e->data = copy;
    e->len = len;
    return 0;
}
int nvs_commit(nvs_handle_t h) { (void)h; return 0; }
void nvs_close(nvs_handle_t h) { (void)h; }

/* Helper OTA hotspot: the preview starts and stops the hotspot like the device
 * does, and sim_ota_set() lets a test step through uploading and done so the
 * OTA page can be exercised. */
static bool s_ota_running;
static int s_ota_pct = -1;   /* -1 idle, 0..100 uploading */
static bool s_ota_done;
bool ota_wifi_start(void) { s_ota_running = true; s_ota_pct = -1; s_ota_done = false; return true; }
void ota_wifi_stop(void) { s_ota_running = false; s_ota_pct = -1; s_ota_done = false; }
bool ota_wifi_running(void) { return s_ota_running; }
bool ota_wifi_busy(void) { return s_ota_running && s_ota_pct >= 0; }
bool ota_wifi_done(void) { return s_ota_running && s_ota_done; }
bool ota_wifi_take_failed(void) { return false; }
int ota_wifi_percent(void) { return s_ota_running && s_ota_pct >= 0 ? s_ota_pct : -1; }
__attribute__((export_name("sim_ota_set")))
void sim_ota_set(int pct, int done) { s_ota_pct = pct; s_ota_done = done != 0; }

/* ---------------------------------------------------- CRSF fake module */

static crsf_status_t s_status;
static crsf_link_stats_t s_link;
static crsf_monitor_t s_mon;
static crsf_elrs_status_t s_elrs;
static crsf_telemetry_t s_tlm;
static uint8_t s_model_id = 12;

esp_err_t crsf_driver_init(void) { return ESP_OK; }
const crsf_status_t *crsf_driver_get_status(void) { return &s_status; }
void crsf_driver_get_status_snapshot(crsf_status_t *out) { *out = s_status; }
QueueHandle_t crsf_driver_get_event_queue(void) { return NULL; }
/* Deterministic triangle wave 0..amp so fixtures evolve with virtual time, the
 * same way hardware link, channel and telemetry streams change on the desk. */
static int host_tri(uint32_t t, uint32_t period, int amp)
{
    if (period < 2u || amp <= 0) {
        return 0;
    }
    uint32_t ph = t % period;
    const uint32_t half = period / 2u;
    if (ph >= half) {
        ph = period - ph;
    }
    return (int)((ph * (uint32_t)amp) / half);
}

void crsf_driver_get_link_stats_snapshot(crsf_link_stats_t *out)
{
    *out = s_link;
    const uint32_t t = xTaskGetTickCount();
    if (out->valid) {
        out->uplink_rssi1 = (uint8_t)(58 + host_tri(t, 3200u, 7));
        out->uplink_rssi2 = (uint8_t)(55 + host_tri(t + 800u, 3800u, 8));
        out->uplink_lq = (uint8_t)(94 + host_tri(t, 4200u, 6));
        out->downlink_rssi = (uint8_t)(54 + host_tri(t + 300u, 4600u, 8));
        out->downlink_lq = (uint8_t)(96 + host_tri(t + 1100u, 5600u, 4));
        out->uplink_snr = (int8_t)(6 + host_tri(t + 200u, 2600u, 5));
        out->downlink_snr = (int8_t)(5 + host_tri(t + 900u, 3000u, 6));
        out->active_antenna = (uint8_t)((t / 2500u) & 1u);
        /* The fake module keeps reporting, so a live fixture never goes stale. */
        out->last_tick = t;
    }
}
void crsf_driver_get_monitor_snapshot(crsf_monitor_t *out)
{
    *out = s_mon;
    const uint32_t t = xTaskGetTickCount();
    out->radio_frames = 1200u + (t * 250u) / 1000u;
    out->module_frames = 2400u + (t * 150u) / 1000u;
    out->total_frames = 1u + out->radio_frames + out->module_frames;
    out->last_radio_tick = t;
    out->last_module_tick = t;
    if (out->channels_valid) {
        for (int i = 0; i < CRSF_CHANNELS_COUNT; i++) {
            const uint32_t period = 2400u + (uint32_t)i * 260u;
            out->channels[i] = (uint16_t)(172u + host_tri(
                t + (uint32_t)i * 310u, period, 1639));
        }
        out->channels_tick = t;
    }
}
void crsf_driver_get_elrs_status_snapshot(crsf_elrs_status_t *out)
{
    *out = s_elrs;
    const uint32_t t = xTaskGetTickCount();
    if (out->valid) {
        out->pkts_good = (uint16_t)(94 + host_tri(t, 4800u, 6));
        out->pkts_bad = (uint8_t)host_tri(t + 1500u, 6000u, 2);
        out->last_tick = t;
    }
}
void crsf_driver_get_telemetry_snapshot(crsf_telemetry_t *out)
{
    if (!out) return;
    *out = s_tlm;
    const uint32_t t = xTaskGetTickCount();
    if (out->battery.valid) {
        out->battery.voltage_dv = (int16_t)(121 + host_tri(t, 7000u, 5));
        out->battery.current_da = (int16_t)(10 + host_tri(t + 400u, 4000u, 8));
        out->battery.capacity_mah = 345u + t / 3600u;
        out->battery.remaining_pct = (uint8_t)(82 + host_tri(t, 12000u, 5));
        out->battery.last_tick = t;
    }
    if (out->cells.valid) {
        out->cells.last_tick = t;
    }
    if (out->gps.valid) {
        out->gps.latitude = 312304000 + (host_tri(t, 8000u, 200) - 100);
        out->gps.longitude = 1214735000 + (host_tri(t + 700u, 9000u, 240) - 120);
        out->gps.groundspeed = (uint16_t)(440 + host_tri(t, 3200u, 30));
        out->gps.heading = (uint16_t)(27000u + (uint32_t)host_tri(t, 9000u, 340) + 340u);
        out->gps.altitude = (uint16_t)(1110 + host_tri(t + 200u, 5000u, 20));
        out->gps.satellites = (uint8_t)(11 + host_tri(t, 6000u, 3));
        out->gps.last_tick = t;
    }
    if (out->gps_time.valid) {
        const uint32_t sec = 10u * 3600u + 30u * 60u + 15u + t / 1000u;
        out->gps_time.hour = (uint8_t)((sec / 3600u) % 24u);
        out->gps_time.minute = (uint8_t)((sec / 60u) % 60u);
        out->gps_time.second = (uint8_t)(sec % 60u);
        out->gps_time.millisecond = (uint16_t)(t % 1000u);
        out->gps_time.last_tick = t;
    }
    if (out->attitude.valid) {
        out->attitude.pitch = (int16_t)(460 + host_tri(t, 3000u, 120));
        out->attitude.roll = (int16_t)(-410 + host_tri(t + 500u, 3600u, 140));
        out->attitude.yaw = (int16_t)((12345 + (t * 60u) / 1000u) % 36000);
        out->attitude.last_tick = t;
    }
    if (out->flight_mode.valid) {
        out->flight_mode.last_tick = t;
    }
}
/* Forwarding-mode bridge link: the simulator has no RMT/UART bridge to put in
 * settings mode, so the switch is a no-op here. BLE config is never active in
 * the simulator, so the UI's BLE ownership guard stays off. */
bool v2_bridge_set_settings_mode(bool enable) { (void)enable; return true; }
bool v2_bridge_ble_config_enter(void) { return false; }
void v2_bridge_ble_config_exit(void) {}
bool v2_bridge_ble_config_active(void) { return false; }
static bool s_ota_claimed;
bool v2_bridge_ota_enter(void) { s_ota_claimed = true; return true; }
void v2_bridge_ota_exit(void) { s_ota_claimed = false; }
bool v2_bridge_ota_active(void) { return s_ota_claimed; }
bool v2_bridge_settings_active(void) { return false; }
/* The simulator fixtures describe an ExpressLRS module; v2_ui.c reads the
 * family for the TBS-specific labels and page gating. */
crsf_module_family_t crsf_driver_get_module_family(void) { return CRSF_MODULE_FAMILY_ELRS; }
uint8_t crsf_driver_get_model_id(void) { return s_model_id; }
bool crsf_driver_send_model_id(uint8_t m) { s_model_id = m; return true; }
void crsf_driver_set_listen_only(bool e) { (void)e; }
bool crsf_driver_request_elrs_status(void) { return true; }
bool crsf_driver_request_uid(void) { return true; }
bool crsf_driver_set_bind_phrase(const char *p, size_t n) { (void)p; (void)n; return true; }
bool crsf_driver_trigger_param_load(void) { return true; }
bool crsf_driver_param_load_active(void) { return false; }
bool crsf_driver_write_param(uint8_t d, uint8_t f, const uint8_t *v, size_t n)
{
    crsf_param_field_t field;
    if (v != NULL && n > 0 && crsf_params_get_field_snapshot(d, f, &field) &&
        (field.type & 0x7F) == PARAM_FIELD_COMMAND) {
        /*
         * Commands are carried out by the module, not applied locally. The long
         * running ENABLE WIFI and BLE JOYSTICK modes report "executing" (2) from
         * the moment they are confirmed until lcsCancel (5) arrives; that is
         * what holds the UI on its locked status page and lets OK STOP leave it
         * again, the same way the real module does.
         */
        const bool mode_cmd = strstr(field.name, "ENABLE WIFI") != NULL ||
                              strstr(field.name, "BLE JOYSTICK") != NULL;
        const uint8_t status = (mode_cmd && v[0] != 5) ? 2 : 0;
        crsf_params_apply_write(d, f, &status, 1);
    }
    return true;
}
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
    s_link.downlink_snr = 8;
    s_link.active_antenna = 0;
    s_link.rf_mode = 7;
    s_link.tx_power = 4;
    s_link.last_tick = 0;
    s_mon.radio_frames = 1200;
    s_mon.module_frames = 2400;
    s_mon.total_frames = 1;
    s_mon.channels_valid = true;
    for (int i = 0; i < CRSF_CHANNELS_COUNT; i++) {
        s_mon.channels[i] = (uint16_t)(172 + ((i * 277 + 300) % 1640));
    }
    s_elrs.valid = true;
    s_elrs.connected = true;
    s_elrs.pkts_good = 100;
    /* A plausible telemetry stream so the monitor pages show real values. */
    memset(&s_tlm, 0, sizeof(s_tlm));
    s_tlm.battery.valid = true;
    s_tlm.battery.voltage_dv = 123;
    s_tlm.battery.current_da = 12;
    s_tlm.battery.capacity_mah = 345;
    s_tlm.battery.remaining_pct = 85;
    s_tlm.cells.valid = true;
    s_tlm.cells.cell_count = 4;
    s_tlm.gps.valid = true;
    s_tlm.gps.latitude = 31230400 * 10;   /* 31.23040 deg */
    s_tlm.gps.longitude = 121473500 * 10; /* 121.47350 deg */
    s_tlm.gps.satellites = 12;
    s_tlm.gps.altitude = 1000 + 123;
    s_tlm.gps.groundspeed = 456;
    s_tlm.gps.heading = 27450;
    s_tlm.gps_time.valid = true;
    s_tlm.gps_time.year = 2026;
    s_tlm.gps_time.month = 12;
    s_tlm.gps_time.day = 18;
    s_tlm.gps_time.hour = 10;
    s_tlm.gps_time.minute = 30;
    s_tlm.gps_time.second = 15;
    s_tlm.attitude.valid = true;
    s_tlm.attitude.pitch = 520;
    s_tlm.attitude.roll = -340;
    s_tlm.attitude.yaw = 12345;
    s_tlm.flight_mode.valid = true;
    strcpy(s_tlm.flight_mode.mode, "ANGLE");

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

/* Unplug / attach the fake module. Call after sim_boot() and before stepping:
 * the UI picks the change up on its next status poll (100 ms). */
__attribute__((export_name("sim_set_connected")))
void sim_set_connected(int on)
{
    s_status.connected = on != 0;
    s_status.device_info_ready = on != 0;
}

/* The SW3 bypass switch: 1 = silent monitor (GPIO7 low), 0 = master. Call
 * before sim_boot(), which samples the pin the way v2_ui_start() does. */
__attribute__((export_name("sim_set_monitor")))
void sim_set_monitor(int on) { s_gpio_mode_level = on ? 0 : 1; }

/*
 * Pretend the attached module is an ELRS 4.1 unit that exposes its UID, so the
 * binding page's UID row and SET BINDING PHRASE keypad path can be exercised.
 * Off by default: the host fixture is the ELRS 3.x module its parameter table
 * was written for. Call after sim_boot() and before stepping.
 */
__attribute__((export_name("sim_enable_uid")))
void sim_enable_uid(int on)
{
    if (on) {
        s_status.fw_major = 4;
        s_status.fw_minor = 1;
        s_status.uid_valid = true;
        static const uint8_t uid[6] = { 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC };
        memcpy(s_status.uid, uid, sizeof(uid));
    } else {
        s_status.fw_major = 3;
        s_status.fw_minor = 5;
        s_status.uid_valid = false;
    }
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

/* 1 while the UI is in forwarding/monitor mode, 0 in settings mode. */
__attribute__((export_name("sim_monitor_mode")))
int sim_monitor_mode(void) { return (int)v2_ui_monitor_mode(); }

/* The layout the firmware resolved from the theme (0 classic, 1 ELRS). */
__attribute__((export_name("sim_ui_style")))
int sim_ui_style(void) { return (int)v2_theme_ui_style(); }

/* Motion profile resolved from the theme (v3 payload; 100 / 0 otherwise). */
__attribute__((export_name("sim_theme_anim_speed")))
int sim_theme_anim_speed(void) { return (int)v2_theme_anim_speed(); }

__attribute__((export_name("sim_theme_anim_curve")))
int sim_theme_anim_curve(void) { return (int)v2_theme_anim_curve(); }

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
