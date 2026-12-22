#include "v2_radio_link.h"

#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_rx.h"
#include "driver/rmt_tx.h"
#include "esp_attr.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 5, 0)
// gpio_output_disable() moved into the public driver/gpio.h in IDF 5.5.
#include "esp_private/gpio.h"
#endif
#include "esp_rom_gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/gpio_sig_map.h"

#include "v2_config.h"

static const char *TAG = "radio_link";

#define RADIO_RMT_RES_HZ      80000000U
#define RADIO_MAX_FRAME_LEN   64
// 80 MHz / 416000 baud = 192.3077 ticks per bit. 192 is 0.16 % fast.
#define RADIO_BIT_TICKS       192U
#define RADIO_STOP_HALF_TICKS (RADIO_BIT_TICKS / 2U)

// RX symbol buffer (one RMT symbol = two runs, up to 2 runs per bit).
// A 64-byte 8N0.5 frame has at most ~640 runs (320 symbols). The bus idles
// high for ~14 ms between radio frames; a 25 us idle ends reception shortly
// after the 0.5-bit stop of the last byte. The longest in-frame run is 9
// bits (~21.6 us, e.g. all-zero data incl. start bit), so 25 us never splits
// a frame.
#define RADIO_RX_SYMBOLS      384
#define RADIO_IDLE_STOP_NS    25000U
#define RADIO_GLITCH_MIN_NS   300U

// Bit time in ns*1000: 1e12 / 416000 = 2403846.15. RMT tick = 12.5 ns.
#define RADIO_BIT_NS_MILLI    2403846LL
#define RADIO_TICK_NS_MILLI   12500LL

#define RADIO_MAX_RUNS        768
static uint8_t s_run_level[RADIO_MAX_RUNS];
// Run times are ns*1000 and fit in 32 bits for a full 64-byte frame
// (~1.54e9); uint32 halves these two arrays from 12 KB to 6 KB of DRAM.
static uint32_t s_run_start[RADIO_MAX_RUNS];
static uint32_t s_run_end[RADIO_MAX_RUNS];
static size_t s_run_count = 0;

static rmt_channel_handle_t s_tx_chan = NULL;
static rmt_channel_handle_t s_rx_chan = NULL;
static rmt_encoder_handle_t s_copy_encoder = NULL;

static rmt_symbol_word_t s_rx_buf[RADIO_RX_SYMBOLS];
static rmt_symbol_word_t s_tx_buf[RADIO_RX_SYMBOLS];
static size_t s_prepared_syms = 0;

static TaskHandle_t s_owner = NULL;
static portMUX_TYPE s_rx_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_rx_enabled = false;
static bool s_rx_armed = false;
static volatile bool s_rx_done = false;
static volatile uint32_t s_rx_num_symbols = 0;
static volatile int64_t s_rx_done_us = 0;
static bool s_inited = false;
static uint32_t s_rx_events = 0;
static uint32_t s_rx_bad = 0;

static const rmt_receive_config_t s_recv_cfg = {
    .signal_range_min_ns = RADIO_GLITCH_MIN_NS,
    .signal_range_max_ns = RADIO_IDLE_STOP_NS,
};

static uint8_t crc8_d5(const uint8_t *data, size_t len)
{
    uint8_t crc = 0;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0xD5)
                               : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static bool valid_header(uint8_t b)
{
    return b == 0xC8 || b == 0xEA || b == 0xEE || b == 0xEC || b == 0x00;
}

static bool IRAM_ATTR radio_rx_done_cb(rmt_channel_handle_t chan,
                                       const rmt_rx_done_event_data_t *edata,
                                       void *user_data)
{
    (void)chan;
    (void)user_data;
    BaseType_t woken = pdFALSE;
    portENTER_CRITICAL_ISR(&s_rx_lock);
    s_rx_num_symbols = (uint32_t)edata->num_symbols;
    s_rx_done_us = esp_timer_get_time();
    s_rx_done = true;
    portEXIT_CRITICAL_ISR(&s_rx_lock);
    if (s_owner) {
        vTaskNotifyGiveFromISR(s_owner, &woken);
    }
    return woken == pdTRUE;
}

static esp_err_t arm_rx(void)
{
    esp_err_t err = rmt_receive(s_rx_chan, s_rx_buf, sizeof(s_rx_buf), &s_recv_cfg);
    s_rx_armed = (err == ESP_OK);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "rmt_receive: %s", esp_err_to_name(err));
    }
    return err;
}

static void run_append(uint8_t level, int32_t ticks)
{
    if (ticks <= 0 || s_run_count >= RADIO_MAX_RUNS) {
        return;
    }
    const uint64_t add = (uint64_t)(uint32_t)ticks * (uint64_t)RADIO_TICK_NS_MILLI;
    if (s_run_count > 0 && s_run_level[s_run_count - 1] == level) {
        const uint64_t end = (uint64_t)s_run_end[s_run_count - 1] + add;
        if (end > UINT32_MAX) {
            return;
        }
        s_run_end[s_run_count - 1] = (uint32_t)end;
    } else {
        const uint32_t start = (s_run_count > 0) ? s_run_end[s_run_count - 1] : 0;
        const uint64_t end = (uint64_t)start + add;
        if (end > UINT32_MAX) {
            return;
        }
        s_run_level[s_run_count] = level;
        s_run_start[s_run_count] = start;
        s_run_end[s_run_count] = (uint32_t)end;
        s_run_count++;
    }
}

static uint8_t sample_level(size_t *si, int64_t t)
{
    while (*si + 1 < s_run_count && t >= s_run_end[*si]) {
        (*si)++;
    }
    if (t >= s_run_end[*si]) {
        // Past the last recorded edge the UART line idles high. The RMT RX
        // hardware flushes the still-active final level (the stop bit) with
        // no duration when the idle timeout ends the reception, so the
        // trailing high level may be missing from the symbols.
        return 1;
    }
    return s_run_level[*si];
}

// Decode 8N0.5 UART bytes from RMT edges. Each byte is anchored on its own
// start-bit falling edge, so a small clock mismatch between the radio and
// the RMT clock never accumulates across the 26-byte frame. Per byte:
// start (0, 1 bit), 8 data bits LSB first, stop (1, 0.5 bit).
static size_t decode_symbols_to_frame(const rmt_symbol_word_t *sym, size_t nsym,
                                      uint8_t out[RADIO_MAX_FRAME_LEN])
{
    s_run_count = 0;
    for (size_t i = 0; i < nsym; i++) {
        run_append((uint8_t)(sym[i].level0 & 1), (int32_t)sym[i].duration0);
        run_append((uint8_t)(sym[i].level1 & 1), (int32_t)sym[i].duration1);
    }
    if (s_run_count < 2 || s_run_level[0] != 0) {
        // The first edge must be the falling edge of the start bit.
        return 0;
    }

    const int64_t bit_ns = RADIO_BIT_NS_MILLI;
    const int64_t start_off = bit_ns / 2;          // 0.5 bit
    const int64_t data_off0 = bit_ns * 3 / 2;      // 1.5 bit
    const int64_t stop_off = bit_ns * 37 / 4;      // 9.25 bit
    const int64_t next_min_off = bit_ns * 35 / 4;  // 8.75 bit

    uint8_t decoded[RADIO_MAX_FRAME_LEN];
    size_t nbytes = 0;
    size_t ri = 0;
    int64_t prev_base = 0;

    while (nbytes < sizeof(decoded)) {
        int64_t base;
        if (nbytes == 0) {
            base = 0;
        } else {
            const int64_t min_t = prev_base + next_min_off;
            while (ri < s_run_count &&
                   (s_run_level[ri] != 0 || s_run_start[ri] < min_t)) {
                ri++;
            }
            if (ri >= s_run_count) {
                break;
            }
            base = s_run_start[ri];
        }
        size_t si = ri;

        if (sample_level(&si, base + start_off) != 0) {
            break;
        }
        si = ri;

        uint8_t b = 0;
        for (int bit = 0; bit < 8; bit++) {
            const int64_t t = base + data_off0 + (int64_t)bit * bit_ns;
            if (sample_level(&si, t)) {
                b |= (uint8_t)(1U << bit);
            }
        }
        if (sample_level(&si, base + stop_off) != 1) {
            break; // missing stop bit
        }
        decoded[nbytes++] = b;
        prev_base = base;
        ri = si;
    }

    if (nbytes < 4) {
        return 0;
    }
    const uint8_t addr = decoded[0];
    const uint8_t payload_len = decoded[1];
    if (!valid_header(addr) || payload_len < 2 || payload_len > 62) {
        return 0;
    }
    const size_t flen = (size_t)payload_len + 2;
    if (flen > nbytes) {
        return 0;
    }
    if (crc8_d5(&decoded[2], (size_t)payload_len - 1) != decoded[flen - 1]) {
        return 0;
    }
    if (flen > RADIO_MAX_FRAME_LEN) {
        return 0;
    }
    memcpy(out, decoded, flen);
    return flen;
}

// Build 8N0.5 RMT symbols: per byte start low (1 bit), 8 data bits LSB first,
// stop high (0.5 bit). Equal adjacent levels merge into one run.
static size_t build_tx_symbols(const uint8_t *frame, size_t len,
                               rmt_symbol_word_t *out, size_t max_syms)
{
    s_run_count = 0;
    for (size_t i = 0; i < len; i++) {
        const uint8_t b = frame[i];
        run_append(0, (int32_t)RADIO_BIT_TICKS);
        for (int bit = 0; bit < 8; bit++) {
            run_append((uint8_t)((b >> bit) & 1U), (int32_t)RADIO_BIT_TICKS);
        }
        run_append(1, (int32_t)RADIO_STOP_HALF_TICKS);
    }
    if (s_run_count == 0 || (s_run_count & 1U) != 0) {
        return 0;
    }
    const size_t nsym = s_run_count / 2;
    if (nsym > max_syms) {
        return 0;
    }
    for (size_t i = 0; i < nsym; i++) {
        const int64_t t0 = (s_run_end[2 * i] - s_run_start[2 * i]) / RADIO_TICK_NS_MILLI;
        const int64_t t1 = (s_run_end[2 * i + 1] - s_run_start[2 * i + 1]) / RADIO_TICK_NS_MILLI;
        if (t0 > 32767 || t1 > 32767) {
            return 0;
        }
        out[i].level0 = s_run_level[2 * i];
        out[i].duration0 = (uint16_t)t0;
        out[i].level1 = s_run_level[2 * i + 1];
        out[i].duration1 = (uint16_t)t1;
    }
    return nsym;
}

esp_err_t v2_radio_link_init(void)
{
    if (s_inited) {
        return ESP_OK;
    }
    s_owner = xTaskGetCurrentTaskHandle();

    // TX channel first so it gets channel 0 (RMT_SIG_OUT0_IDX on ESP32-C3).
    rmt_tx_channel_config_t tx_cfg = {
        .gpio_num = V2_RADIO_GPIO,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = RADIO_RMT_RES_HZ,
        .mem_block_symbols = 64,
        .trans_queue_depth = 1,
        .intr_priority = 0,
        .flags = {
            .invert_out = false,
            .with_dma = false,
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
            .init_level = true,
#endif
        },
    };
    esp_err_t err = rmt_new_tx_channel(&tx_cfg, &s_tx_chan);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "new TX channel: %s", esp_err_to_name(err));
        return err;
    }
    // Creating the channel routes the RMT output onto the pad and enables
    // its output driver; release it immediately so the radio owns the
    // half-duplex line.
    gpio_output_disable(V2_RADIO_GPIO);

    rmt_copy_encoder_config_t enc_cfg;
    err = rmt_new_copy_encoder(&enc_cfg, &s_copy_encoder);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "new copy encoder: %s", esp_err_to_name(err));
        return err;
    }
    err = rmt_enable(s_tx_chan);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "enable TX: %s", esp_err_to_name(err));
        return err;
    }
    // The RMT TX signal stays low after reset until the first transaction
    // sets the end-of-transmission idle level. Run a dummy high transfer
    // while the pad output is still disabled, so the very first real TX does
    // not pull the half-duplex line low before its start bit.
    {
        static const rmt_symbol_word_t idle_sym = {
            .level0 = 1, .duration0 = 8, .level1 = 1, .duration1 = 8,
        };
        rmt_transmit_config_t idle_cfg = {
            .loop_count = 0,
            .flags = {
                .eot_level = 1,
                .queue_nonblocking = false,
            },
        };
        err = rmt_transmit(s_tx_chan, s_copy_encoder, &idle_sym,
                           sizeof(idle_sym), &idle_cfg);
        if (err == ESP_OK) {
            err = rmt_tx_wait_all_done(s_tx_chan, 20);
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "TX idle init: %s", esp_err_to_name(err));
            return err;
        }
    }

    rmt_rx_channel_config_t rx_cfg = {
        .gpio_num = V2_RADIO_GPIO,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = RADIO_RMT_RES_HZ,
        .mem_block_symbols = 64,
        .intr_priority = 0,
        .flags = {
            .invert_in = false,
            .with_dma = false,
        },
    };
    err = rmt_new_rx_channel(&rx_cfg, &s_rx_chan);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "new RX channel: %s", esp_err_to_name(err));
        return err;
    }
    rmt_rx_event_callbacks_t cbs = {
        .on_recv_done = radio_rx_done_cb,
    };
    err = rmt_rx_register_event_callbacks(s_rx_chan, &cbs, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "register RX callback: %s", esp_err_to_name(err));
        return err;
    }

    gpio_pullup_en(V2_RADIO_GPIO);
    gpio_pulldown_dis(V2_RADIO_GPIO);
    gpio_input_enable(V2_RADIO_GPIO);

    err = rmt_enable(s_rx_chan);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "enable RX: %s", esp_err_to_name(err));
        return err;
    }
    s_rx_enabled = true;
    s_rx_done = false;
    s_rx_armed = false;
    err = arm_rx();
    if (err != ESP_OK) {
        return err;
    }

    s_inited = true;
    ESP_LOGI(TAG, "CRSF2 radio IO%d ready (416000 8N0.5, RMT RX/TX)",
             V2_RADIO_GPIO);
    return ESP_OK;
}

bool v2_radio_link_poll_rx(uint8_t out[64], size_t *out_len, int64_t *done_us)
{
    if (!s_inited) {
        return false;
    }
    // A failed arm or enable must not leave RX dead: retry it independently of
    // the done event (a failed rmt_receive never produces one).
    if (!s_rx_enabled) {
        if (rmt_enable(s_rx_chan) != ESP_OK) {
            return false;
        }
        s_rx_enabled = true;
        s_rx_armed = false;
    }
    if (!s_rx_armed && arm_rx() != ESP_OK) {
        return false;
    }
    size_t nsym;
    int64_t ts;
    portENTER_CRITICAL(&s_rx_lock);
    if (!s_rx_done) {
        portEXIT_CRITICAL(&s_rx_lock);
        return false;
    }
    nsym = s_rx_num_symbols;
    ts = s_rx_done_us;
    s_rx_done = false;
    portEXIT_CRITICAL(&s_rx_lock);

    if (nsym > RADIO_RX_SYMBOLS) {
        nsym = RADIO_RX_SYMBOLS;
    }
    size_t flen = 0;
    if (nsym > 0) {
        s_rx_events++;
        flen = decode_symbols_to_frame(s_rx_buf, nsym, out);
        if (flen == 0) {
            s_rx_bad++;
        }
    }
    // After a done event the channel is back in the ENABLE state, so the
    // next job can be queued directly. If this arm fails, s_rx_armed stays
    // false and the next poll retries it at the top of this function.
    if (s_rx_enabled) {
        (void)arm_rx();
    }
    if (flen == 0) {
        return false;
    }
    if (out_len) {
        *out_len = flen;
    }
    if (done_us) {
        *done_us = ts;
    }
    return true;
}

bool v2_radio_link_prepare_tx(const uint8_t *frame, size_t len)
{
    s_prepared_syms = 0;
    if (!s_inited || !frame || len == 0 || len > RADIO_MAX_FRAME_LEN) {
        return false;
    }
    s_prepared_syms = build_tx_symbols(frame, len, s_tx_buf, RADIO_RX_SYMBOLS);
    return s_prepared_syms > 0;
}

bool v2_radio_link_send_prepared(void)
{
    if (!s_inited || s_prepared_syms == 0) {
        return false;
    }
    const size_t nsym = s_prepared_syms;
    s_prepared_syms = 0;

    // Stop RX so our own transmission is not captured as an incoming frame.
    // Track the channel enable state separately from whether a receive job
    // is queued, so a previously failed arm does not leave RX disabled.
    if (s_rx_enabled) {
        const esp_err_t derr = rmt_disable(s_rx_chan);
        if (derr != ESP_OK) {
            // Never transmit while RX could still capture the line (it would
            // feed our own reply back in as a received frame).
            ESP_LOGW(TAG, "disable RX failed: %s", esp_err_to_name(derr));
            return false;
        }
        s_rx_enabled = false;
        s_rx_armed = false;
    }
    portENTER_CRITICAL(&s_rx_lock);
    s_rx_done = false;
    portEXIT_CRITICAL(&s_rx_lock);

    bool ok = false;
    // Reconnect the RMT TX signal and enable the pad output only for the
    // duration of the frame (connect_out_signal sets the output enable).
    esp_rom_gpio_connect_out_signal(V2_RADIO_GPIO, RMT_SIG_OUT0_IDX,
                                    false, false);
    rmt_transmit_config_t tx_cfg = {
        .loop_count = 0,
        .flags = {
            .eot_level = 1,
            .queue_nonblocking = false,
        },
    };
    esp_err_t err = rmt_transmit(s_tx_chan, s_copy_encoder, s_tx_buf,
                                 nsym * sizeof(rmt_symbol_word_t), &tx_cfg);
    if (err == ESP_OK) {
        err = rmt_tx_wait_all_done(s_tx_chan, 20);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "radio TX failed: %s", esp_err_to_name(err));
    } else {
        ok = true;
    }
    gpio_output_disable(V2_RADIO_GPIO);

    // Hand the line back to the radio: re-enable and arm RX.
    if (!s_rx_enabled) {
        esp_err_t err = rmt_enable(s_rx_chan);
        if (err == ESP_OK) {
            s_rx_enabled = true;
        } else {
            ESP_LOGE(TAG, "re-enable RX: %s", esp_err_to_name(err));
        }
    }
    if (s_rx_enabled) {
        portENTER_CRITICAL(&s_rx_lock);
        s_rx_done = false;
        portEXIT_CRITICAL(&s_rx_lock);
        s_rx_armed = false;
        (void)arm_rx();
    }
    return ok;
}

bool v2_radio_link_send(const uint8_t *frame, size_t len)
{
    return v2_radio_link_prepare_tx(frame, len) && v2_radio_link_send_prepared();
}

void v2_radio_link_get_rx_counters(uint32_t *events, uint32_t *bad)
{
    if (events) {
        *events = s_rx_events;
    }
    if (bad) {
        *bad = s_rx_bad;
    }
}
