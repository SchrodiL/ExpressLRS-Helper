#include "v2_key.h"

#include <stddef.h>

#include "freertos/FreeRTOS.h"

#include "v2_config.h"

static adc_oneshot_unit_handle_t s_adc = NULL;

typedef struct {
    int center;
    v2_key_t key;
} key_cal_t;

// R3 10k pull-up, F1..F5 through 1k/2.2k/4.7k/10k/20k to GND.
static const key_cal_t s_cal[] = {
    // Measured on the actual board (2026-12): idle is ~4095.
    {750, V2_KEY_CENTER},
    {1060, V2_KEY_UP},
    {1220, V2_KEY_LEFT},
    {2000, V2_KEY_RIGHT},
    {2500, V2_KEY_DOWN},
};

#define EVENT_QUEUE_LEN 6

static v2_key_t s_stable = V2_KEY_NONE;
static v2_key_t s_candidate = V2_KEY_NONE;
static v2_key_t s_active_key = V2_KEY_NONE;
static uint8_t s_candidate_count = 0;
static bool s_down = false;
static TickType_t s_down_tick = 0;
static TickType_t s_last_repeat_tick = 0;
static bool s_long_sent = false;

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
    s_candidate_count = 0;
    s_down = false;
    s_evt_head = s_evt_tail = 0;

    return ESP_OK;
}

bool v2_key_poll(v2_key_event_t *out)
{
    int val = 0;
    const bool read_ok = adc_oneshot_read(s_adc, V2_KEY_ADC_CHANNEL, &val) == ESP_OK;
    if (read_ok) {
        const v2_key_t key = map_adc(val);
        if (key == s_candidate) {
            if (s_candidate_count < 255) {
                s_candidate_count++;
            }
        } else {
            s_candidate = key;
            s_candidate_count = 1;
        }
        if (s_candidate_count >= V2_KEY_DEBOUNCE) {
            s_stable = s_candidate;
        }
    }

    const TickType_t now = xTaskGetTickCount();

    if (s_stable != V2_KEY_NONE) {
        if (s_down && s_stable != s_active_key) {
            push_event(s_active_key, V2_KEY_EVT_RELEASE);
            s_down = false;
        }
        if (!s_down) {
            s_down = true;
            s_active_key = s_stable;
            s_down_tick = now;
            s_last_repeat_tick = now;
            s_long_sent = false;
            push_event(s_active_key, V2_KEY_EVT_PRESS);
        } else {
            if (!s_long_sent &&
                (now - s_down_tick) >= pdMS_TO_TICKS(V2_KEY_LONG_MS)) {
                s_long_sent = true;
                push_event(s_active_key, V2_KEY_EVT_LONG);
            }
            if ((now - s_down_tick) >= pdMS_TO_TICKS(V2_KEY_REPEAT_DELAY_MS) &&
                (now - s_last_repeat_tick) >= pdMS_TO_TICKS(V2_KEY_REPEAT_MS)) {
                s_last_repeat_tick = now;
                push_event(s_active_key, V2_KEY_EVT_REPEAT);
            }
        }
    } else if (s_down) {
        s_down = false;
        push_event(s_active_key, V2_KEY_EVT_RELEASE);
        s_active_key = V2_KEY_NONE;
    }

    if (s_evt_head == s_evt_tail || !out) {
        return false;
    }
    *out = s_events[s_evt_head];
    s_evt_head = (uint8_t)((s_evt_head + 1) % EVENT_QUEUE_LEN);
    return true;
}
