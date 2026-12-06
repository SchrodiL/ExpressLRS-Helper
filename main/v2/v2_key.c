#include "v2_key.h"

#include <stddef.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"

#include "v2_config.h"

#if V2_KEY_LOG_ADC || V2_KEY_PROBE
static const char *TAG = "key";
#endif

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
static int s_last_raw = 0;

#if V2_KEY_LOG_ADC
static TickType_t s_last_log_tick = 0;
#endif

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


#if V2_KEY_PROBE
// One-shot wiring check. R3 10k pulls BUTN up to 3V3, so idle should be
// ~4095; the internal pull-down (~45k) should drag it to ~2.7 V. If the pin
// sits at 0 V, the internal pull-up test tells a hard GND short (stays low)
// apart from an open R3/BUTN net (jumps to ~3.3 V).
static void key_probe(void)
{
    int idle = -1, pulldn = -1, mid = -1, pullup = -1, back = -1;

    if (adc_oneshot_read(s_adc, V2_KEY_ADC_CHANNEL, &idle) != ESP_OK) {
        ESP_LOGW(TAG, "probe: ADC read failed");
        return;
    }
    gpio_set_pull_mode(V2_KEY_GPIO, GPIO_PULLDOWN_ONLY);
    vTaskDelay(pdMS_TO_TICKS(20));
    adc_oneshot_read(s_adc, V2_KEY_ADC_CHANNEL, &pulldn);
    gpio_set_pull_mode(V2_KEY_GPIO, GPIO_FLOATING);
    vTaskDelay(pdMS_TO_TICKS(20));
    adc_oneshot_read(s_adc, V2_KEY_ADC_CHANNEL, &mid);
    gpio_set_pull_mode(V2_KEY_GPIO, GPIO_PULLUP_ONLY);
    vTaskDelay(pdMS_TO_TICKS(20));
    adc_oneshot_read(s_adc, V2_KEY_ADC_CHANNEL, &pullup);
    gpio_set_pull_mode(V2_KEY_GPIO, GPIO_FLOATING);
    vTaskDelay(pdMS_TO_TICKS(20));
    adc_oneshot_read(s_adc, V2_KEY_ADC_CHANNEL, &back);

    ESP_LOGI(TAG, "probe idle=%d pulldn=%d float=%d pullup=%d float2=%d",
             idle, pulldn, mid, pullup, back);

    if (idle < 50 && pullup < 50) {
        ESP_LOGW(TAG, "GPIO2 held low even with pull-up: BUTN shorted to GND");
    } else if (idle < 50 && pullup > 4000) {
        ESP_LOGW(TAG, "GPIO2 floating: R3/U1 pin4/BUTN net open");
    } else if (idle > 4000 && pulldn > 4000) {
        ESP_LOGW(TAG, "GPIO2 not driven by R3/BUTN: check R3, SW2 common, U1 pin 4");
    }
}
#endif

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

#if V2_KEY_PROBE
    key_probe();
#endif
    return ESP_OK;
}

bool v2_key_poll(v2_key_event_t *out)
{
    int val = 0;
    const bool read_ok = adc_oneshot_read(s_adc, V2_KEY_ADC_CHANNEL, &val) == ESP_OK;
    if (read_ok) {
        s_last_raw = val;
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

#if V2_KEY_LOG_ADC
    // Calibration aid: live raw ADC readout at 10 Hz.
    if (read_ok && (now - s_last_log_tick) >= pdMS_TO_TICKS(100)) {
        ESP_LOGI(TAG, "raw=%d -> %s", val, v2_key_name(map_adc(val)));
        s_last_log_tick = now;
    }
#endif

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

const char *v2_key_name(v2_key_t key)
{
    switch (key) {
    case V2_KEY_UP: return "UP";
    case V2_KEY_DOWN: return "DOWN";
    case V2_KEY_LEFT: return "LEFT";
    case V2_KEY_RIGHT: return "RIGHT";
    case V2_KEY_CENTER: return "CENTER";
    default: return "NONE";
    }
}

int v2_key_get_raw(void)
{
    return s_last_raw;
}

v2_key_t v2_key_get_raw_key(void)
{
    return map_adc(s_last_raw);
}

uint8_t v2_key_cal_count(void)
{
    return (uint8_t)(sizeof(s_cal) / sizeof(s_cal[0]));
}

int v2_key_cal_center(uint8_t i)
{
    return i < sizeof(s_cal) / sizeof(s_cal[0]) ? s_cal[i].center : -1;
}

v2_key_t v2_key_cal_key(uint8_t i)
{
    return i < sizeof(s_cal) / sizeof(s_cal[0]) ? s_cal[i].key : V2_KEY_NONE;
}
