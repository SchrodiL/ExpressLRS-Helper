#include "v2_key.h"

#include <stddef.h>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "esp_log.h"

#include "v2_config.h"

static adc_oneshot_unit_handle_t s_adc = NULL;

typedef struct {
    int center;
    v2_key_t key;
} key_cal_t;

// R3 10k pull-up; new board ladder F1..F5 = 2.7k/7.5k/15k/30k/68k to GND.
// Centres below are measured on the real bridge board (2026-12-17); if it
// reads differently, set V2_KEY_LOG_ADC to 1, press each key and copy the
// stable raw values here.
static const key_cal_t s_cal[] = {
    {1615, V2_KEY_CENTER},   // F1 2.7k
    {2330, V2_KEY_UP},       // F2 7.5k
    {2540, V2_KEY_LEFT},     // F3 15k
    {3325, V2_KEY_RIGHT},    // F4 30k
    {3820, V2_KEY_DOWN},     // F5 68k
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

static v2_key_t map_adc(int val)
{
    if (val > V2_KEY_IDLE_ABOVE) {
        return V2_KEY_NONE;   // switch open
    }
    int best = 0x7FFFFFFF;
    v2_key_t best_key = V2_KEY_NONE;
    for (size_t i = 0; i < sizeof(s_cal) / sizeof(s_cal[0]); i++) {
        int d = val - s_cal[i].center;
        if (d < 0) {
            d = -d;
        }
        if (d < best) {
            best = d;
            best_key = s_cal[i].key;
        }
    }
    return best_key;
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
    const bool read_ok = adc_oneshot_read(s_adc, V2_KEY_ADC_CHANNEL, &val) == ESP_OK;
    v2_key_t key = V2_KEY_NONE;
    if (read_ok) {
#if V2_KEY_LOG_ADC
        // Raw ADC mirror on the USB-Serial-JTAG console: printed from boot
        // regardless of the log gate, on every change and once per second.
        static int s_last_logged = -1000;
        static TickType_t s_last_log_tick = 0;
        const TickType_t log_now = xTaskGetTickCount();
        if (val != s_last_logged ||
            (TickType_t)(log_now - s_last_log_tick) >= pdMS_TO_TICKS(1000)) {
            s_last_logged = val;
            s_last_log_tick = log_now;
            printf("ADC %d\n", val);
            fflush(stdout);
        }
#endif
        key = map_adc(val);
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
