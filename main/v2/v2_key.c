#include "v2_key.h"

#include <stddef.h>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

#include "v2_config.h"

static adc_oneshot_unit_handle_t s_adc = NULL;
static adc_cali_handle_t s_cali = NULL;
static bool s_cali_ok = false;

// Average several oneshot reads to reduce ADC noise on the key ladder.
#define V2_KEY_ADC_AVG_SAMPLES 4

// Guard band between the DOWN centre (raw ~3825) and the open-switch level
// (idle ~4095): readings in [V2_KEY_DOWN_GUARD_RAW, V2_KEY_IDLE_ABOVE] are
// treated as no key instead of snapping to DOWN.
#define V2_KEY_DOWN_GUARD_RAW (V2_KEY_IDLE_ABOVE - 60)

typedef struct {
    int center;
    v2_key_t key;
} key_cal_t;

// R3 10k pull-up; new board ladder F1..F5 = 2.7k/7.5k/18k/30k/68k to GND.
// Calibrated voltages (curve-fitting ADC calibration, 4-sample average) are
// measured on the real bridge board (2026-12-18). If the network changes, set
// V2_KEY_LOG_ADC to 1, press each key and copy the stable mV values here.
static const key_cal_t s_cal_mv[] = {
    {1160, V2_KEY_CENTER},   // F1 2.7k  (raw ~1617)
    {1707, V2_KEY_UP},       // F2 7.5k  (raw ~2395)
    {1808, V2_KEY_LEFT},     // F3 18k   (raw ~2541; pressing left can briefly show ~1988 mV first)
    {2442, V2_KEY_RIGHT},    // F4 30k   (raw ~3472)
    {2670, V2_KEY_DOWN},     // F5 68k   (raw ~3825)
};

// Fallback used only if the chip has no ADC calibration data (should not
// happen on ESP32-C3): the same keys in raw ADC counts.
static const key_cal_t s_cal_raw[] = {
    {1617, V2_KEY_CENTER},
    {2395, V2_KEY_UP},
    {2541, V2_KEY_LEFT},
    {3472, V2_KEY_RIGHT},
    {3825, V2_KEY_DOWN},
};

#define EVENT_QUEUE_LEN 6

static v2_key_t s_stable = V2_KEY_NONE;
static v2_key_t s_candidate = V2_KEY_NONE;
static v2_key_t s_active_key = V2_KEY_NONE;
static TickType_t s_candidate_since = 0;
static bool s_down = false;
static TickType_t s_down_tick = 0;
static TickType_t s_last_repeat_tick = 0;
static bool s_long_sent = false;
static bool s_press_pending = false;

static v2_key_event_t s_events[EVENT_QUEUE_LEN];
static uint8_t s_evt_head = 0;
static uint8_t s_evt_tail = 0;

static void push_event(v2_key_t key, v2_key_evt_t evt)
{
    const uint8_t next = (uint8_t)((s_evt_tail + 1) % EVENT_QUEUE_LEN);
    if (next == s_evt_head) {
        return;
    }
    s_events[s_evt_tail].key = key;
    s_events[s_evt_tail].evt = evt;
    s_evt_tail = next;
}

static void release_active_key(void)
{
    if (s_active_key == V2_KEY_CENTER && s_press_pending) {
        s_press_pending = false;
        push_event(s_active_key, V2_KEY_EVT_PRESS);
    }
    push_event(s_active_key, V2_KEY_EVT_RELEASE);
    s_down = false;
    s_active_key = V2_KEY_NONE;
}

static v2_key_t map_nearest(const key_cal_t *cal, size_t n, int val)
{
    int best = 0x7FFFFFFF;
    v2_key_t best_key = V2_KEY_NONE;
    for (size_t i = 0; i < n; i++) {
        int d = val - cal[i].center;
        if (d < 0) {
            d = -d;
        }
        if (d < best) {
            best = d;
            best_key = cal[i].key;
        }
    }
    return best_key;
}

static v2_key_t map_adc(int raw, int mv, bool mv_ok)
{
    if (raw > V2_KEY_IDLE_ABOVE || raw >= V2_KEY_DOWN_GUARD_RAW) {
        return V2_KEY_NONE;   // switch open or drifting near the idle level
    }
    if (mv_ok) {
        return map_nearest(s_cal_mv,
                           sizeof(s_cal_mv) / sizeof(s_cal_mv[0]), mv);
    }
    return map_nearest(s_cal_raw, sizeof(s_cal_raw) / sizeof(s_cal_raw[0]),
                       raw);
}

esp_err_t v2_key_init(void)
{
    adc_oneshot_unit_init_cfg_t init_cfg = {
        .unit_id = V2_KEY_ADC_UNIT,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_cfg, &s_adc));

    adc_oneshot_chan_cfg_t chan_cfg = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        .atten = ADC_ATTEN_DB_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc, V2_KEY_ADC_CHANNEL, &chan_cfg));

    const adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = V2_KEY_ADC_UNIT,
        .chan = V2_KEY_ADC_CHANNEL,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    s_cali = NULL;
    s_cali_ok =
        adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_cali) == ESP_OK &&
        s_cali != NULL;

    s_stable = V2_KEY_NONE;
    s_candidate = V2_KEY_NONE;
    s_candidate_since = 0;
    s_down = false;
    s_press_pending = false;
    s_evt_head = s_evt_tail = 0;

    return ESP_OK;
}

bool v2_key_poll(v2_key_event_t *out)
{
    const TickType_t now = xTaskGetTickCount();
    int val = 0;
    int sum = 0;
    int ok_count = 0;
    for (int i = 0; i < V2_KEY_ADC_AVG_SAMPLES; i++) {
        int sample = 0;
        if (adc_oneshot_read(s_adc, V2_KEY_ADC_CHANNEL, &sample) == ESP_OK) {
            sum += sample;
            ok_count++;
        }
    }
    const bool read_ok = ok_count > 0;
    if (read_ok) {
        val = sum / ok_count;
    }
    int mv = 0;
    const bool mv_ok =
        read_ok && s_cali_ok &&
        adc_cali_raw_to_voltage(s_cali, val, &mv) == ESP_OK;
    v2_key_t key = V2_KEY_NONE;
    if (read_ok) {
        key = map_adc(val, mv, mv_ok);
#if V2_KEY_LOG_ADC
        // ADC mirror on the USB-Serial-JTAG console: printed from boot
        // regardless of the log gate, on every change and once per second.
        static const char *const names[] = {
            "NONE", "UP", "DOWN", "LEFT", "RIGHT", "CENTER"};
        static int s_last_logged = -1000;
        static int s_last_mv_logged = -1000;
        static int s_last_key_logged = -1;
        static TickType_t s_last_log_tick = 0;
        const int mv_log = mv_ok ? mv : -1;
        const TickType_t log_now = xTaskGetTickCount();
        if (val != s_last_logged || mv_log != s_last_mv_logged ||
            (int)key != s_last_key_logged ||
            (TickType_t)(log_now - s_last_log_tick) >= pdMS_TO_TICKS(1000)) {
            s_last_logged = val;
            s_last_mv_logged = mv_log;
            s_last_key_logged = (int)key;
            s_last_log_tick = log_now;
            if (mv_ok) {
                printf("ADC %d mV %d KEY %s\n", val, mv, names[(int)key]);
            } else {
                printf("ADC %d KEY %s\n", val, names[(int)key]);
            }
            fflush(stdout);
        }
#endif
    }
    // Time-based debounce: the mapped key must stay unchanged for
    // V2_KEY_DEBOUNCE_MS before it becomes the stable state. This rejects
    // both contact bounce and the intermediate ADC levels seen while a key
    // is being pressed or released. A failed ADC read maps to NONE, so a
    // read error releases a held key instead of leaving it stuck repeating.
    if (key != s_candidate) {
        s_candidate = key;
        s_candidate_since = now;
    } else if (s_stable != s_candidate &&
               (TickType_t)(now - s_candidate_since) >=
                   pdMS_TO_TICKS(V2_KEY_DEBOUNCE_MS)) {
        s_stable = s_candidate;
    }

    if (s_stable != V2_KEY_NONE) {
        if (s_down && s_stable != s_active_key) {
            release_active_key();
        }
        if (!s_down) {
            s_down = true;
            s_active_key = s_stable;
            s_down_tick = now;
            s_last_repeat_tick = now;
            s_long_sent = false;
            // CENTER short press is emitted on release so holding it can
            // become a long press without executing the page action first.
            if (s_active_key == V2_KEY_CENTER) {
                s_press_pending = true;
            } else {
                push_event(s_active_key, V2_KEY_EVT_PRESS);
            }
        } else {
            if (!s_long_sent &&
                (now - s_down_tick) >= pdMS_TO_TICKS(V2_KEY_LONG_MS)) {
                s_long_sent = true;
                s_press_pending = false;
                push_event(s_active_key, V2_KEY_EVT_LONG);
            }
            if (s_active_key != V2_KEY_CENTER &&
                (now - s_down_tick) >= pdMS_TO_TICKS(V2_KEY_REPEAT_DELAY_MS) &&
                (now - s_last_repeat_tick) >= pdMS_TO_TICKS(V2_KEY_REPEAT_MS)) {
                s_last_repeat_tick = now;
                push_event(s_active_key, V2_KEY_EVT_REPEAT);
            }
        }
    } else if (s_down) {
        release_active_key();
    }

    if (s_evt_head == s_evt_tail || !out) {
        return false;
    }
    *out = s_events[s_evt_head];
    s_evt_head = (uint8_t)((s_evt_head + 1) % EVENT_QUEUE_LEN);
    return true;
}
