#include "v2_bridge.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"

#include "crsf_driver.h"
#include "fc_msp.h"
#include "halfduplex_uart.h"
#include "module_link.h"
#include "user_config.h"
#include "v2_config.h"
#include "v2_crsf2_wire.h"
#include "v2_radio_link.h"

static const char *TAG = "bridge";

// ---- Radio reply window (see CRSF2.md) ----
// PL18 sends a 26-byte 0xEE/0x16 frame (~594 us at 416000 8N0.5) and
// releases the half-duplex line ~800 us after the frame start. Our RMT RX
// done event fires ~25 us after the last edge (~620 us after the start).
// Wait until done + 300 us (~920 us after start) before driving the line.
#define BRIDGE_TX_START_DELAY_US  300
// Minimum idle gap between two module -> radio frames.
#define BRIDGE_TX_GAP_US          250
// Keep the end of the last transmission this far ahead of the next radio
// frame; also caps the usable window so a sudden faster frame rate cannot be
// collided with.
#define BRIDGE_WINDOW_GUARD_US    2500
#define BRIDGE_WINDOW_MAX_US      5000

// Module-bus helper scheduler. The radio's own traffic may never query the
// module (PL18 CRSF2 only sends channel frames), while the helper needs the
// module's device-info reply (0x29) for the DEVICE page, the ELRS status reply
// (0x2E) for armed / model-match / packet counters, and during CONFIG the
// parameter tree / UID / binding phrase / RX Model ID. All helper-origin
// frames are injected in free gaps of the module UART while RC forwarding
// stays active; their replies are fed to the driver without being forwarded
// to the radio.
#define BRIDGE_PING_PERIOD_US        1000000
#define BRIDGE_PING_INFO_RETRY_US    10000     // one ping slot until device info
#define BRIDGE_STATUS_PERIOD_US      1000000
#define BRIDGE_PING_IDLE_GAP_US      3000      // module reply to a forward is done
#define BRIDGE_PING_MOD_RX_QUIET_US  1000      // no module bytes in the last ms
#define BRIDGE_PING_RADIO_SLACK_US   5000      // stay clear of the next radio frame
#define BRIDGE_PING_REPLY_WINDOW_US  50000     // hide helper-query replies from the radio
#define BRIDGE_PING_WAKE_COUNT       16        // triggers ELRS autobaud when radio quiet
#define BRIDGE_PING_WAKE_RETRY_US    100000    // retry fast while autobaud is cycling
#define BRIDGE_PING_KNOWN_US         2500000
#define BRIDGE_RADIO_QUIET_US        200000
// FC MSP requests are tiny (~10 bytes, ~30 us at 3.75 Mbaud) and the FC reply
// comes back later over the RF link, so they only need a short clear gap ahead
// of the next radio frame. This lets a fetch run while forwarding even on
// links faster than the ping/status window threshold (8 ms).
#define BRIDGE_FC_MSP_RADIO_SLACK_US 1500
#define BRIDGE_FC_MSP_PERIOD_MIN_US  2000
#define BRIDGE_FC_MSP_PERIOD_MAX_US  25000
// CONFIG frames (parameter reads/writes, RX Model ID) trigger an immediate
// module reply on the half-duplex UART. s_last_done_us marks the previous
// radio frame's completion (~600 us frame time), so keep 3 ms slack to cover
// the next radio frame's start, the module's reply (~300 us) and jitter.
#define BRIDGE_DRIVER_RADIO_SLACK_US 3000

#define BRIDGE_FRAME_MAX          64
#define BRIDGE_TXQ_LEN            8
#define BRIDGE_UART_ACCUM_LEN     256
#define BRIDGE_UART_CHUNK         64

typedef struct {
    uint8_t len;
    uint8_t data[BRIDGE_FRAME_MAX];
} bridge_frame_t;

static bridge_frame_t s_txq[BRIDGE_TXQ_LEN];
static uint8_t s_tx_head = 0;
static uint8_t s_tx_tail = 0;
static uint8_t s_tx_count = 0;
// Set while bridge_try_tx() holds the head slot prepared for transmission;
// txq_push() must not evict that slot if the queue fills during a drain.
static bool s_tx_hold_head = false;

// Passive-parser frames queued in forwarding mode and fed to the CRSF driver
// after the critical module -> radio transmissions have been started.
#define BRIDGE_PARSEQ_LEN 32
static bridge_frame_t s_parseq[BRIDGE_PARSEQ_LEN];
static uint8_t s_parse_head = 0;
static uint8_t s_parse_tail = 0;
static uint8_t s_parse_count = 0;

static uint8_t s_acc[BRIDGE_UART_ACCUM_LEN];
static size_t s_acc_len = 0;

static bool s_have_last = false;
static int64_t s_last_done_us = 0;
static int s_period_samples = 0;
static int64_t s_period_us = 15000;
static bool s_tx_enabled = false;
static int64_t s_frame_period_us = 15000;
static bool s_frame_period_valid = false;
static int64_t s_window_start_us = 0;
static int64_t s_window_end_us = 0;
static int64_t s_next_tx_us = 0;
static int64_t s_last_mod_tx_us = 0;
static int64_t s_last_mod_rx_us = 0;
static int64_t s_next_ping_us = 0;
static int64_t s_next_status_us = 0;
static int64_t s_helper_reply_until_us = 0;
static int64_t s_module_reply_us = 0;
static module_link_state_t s_link;

/* Mode ownership is shared between the UI task, the BLE task and the bridge
 * task. Every check-and-set goes through s_mode_lock so only one owner can be
 * admitted, and the bridge reads the combined request under the same lock. */
static portMUX_TYPE s_mode_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_settings_req = false;
static bool s_ble_config_req = false;
static bool s_ota_req = false;
static bool s_settings_active = false;

typedef struct {
    uint32_t radio_rx;
    uint32_t radio_bad;
    uint32_t fwd_ok;
    uint32_t fwd_fail;
    uint32_t module_rx;
    uint32_t module_crc;
    uint32_t radio_tx;
    uint32_t radio_tx_fail;
    uint32_t tx_drop;
} bridge_stats_t;

static bridge_stats_t s_stats;

static bool valid_header(uint8_t b)
{
    return b == 0xC8 || b == 0xEA || b == 0xEE || b == 0xEC || b == 0x00;
}

static void txq_clear(void)
{
    s_tx_head = 0;
    s_tx_tail = 0;
    s_tx_count = 0;
}

static void parseq_push(const uint8_t *frame, size_t len)
{
    if (len == 0 || len > BRIDGE_FRAME_MAX) {
        return;
    }
    if (s_parse_count >= BRIDGE_PARSEQ_LEN) {
        // Keep the newest monitor data; the parser state tolerates gaps.
        s_parse_head = (uint8_t)((s_parse_head + 1) % BRIDGE_PARSEQ_LEN);
        s_parse_count--;
    }
    bridge_frame_t *slot = &s_parseq[s_parse_tail];
    slot->len = (uint8_t)len;
    memcpy(slot->data, frame, len);
    s_parse_tail = (uint8_t)((s_parse_tail + 1) % BRIDGE_PARSEQ_LEN);
    s_parse_count++;
}

static void bridge_process_parseq(void)
{
    while (s_parse_count > 0) {
        const bridge_frame_t *slot = &s_parseq[s_parse_head];
        crsf_driver_bridge_feed_frame(slot->data, slot->len, false);
        s_parse_head = (uint8_t)((s_parse_head + 1) % BRIDGE_PARSEQ_LEN);
        s_parse_count--;
    }
}

static void txq_push(const uint8_t *frame, size_t len)
{
    if (len == 0 || len > BRIDGE_FRAME_MAX) {
        return;
    }
    if (s_tx_count >= BRIDGE_TXQ_LEN) {
        if (s_tx_hold_head) {
            // A prepared frame is waiting at the head; drop the newest frame
            // instead of corrupting the head/count the sender relies on.
            s_stats.tx_drop++;
            return;
        }
        // Drop the oldest reply to keep the freshest telemetry.
        s_tx_head = (uint8_t)((s_tx_head + 1) % BRIDGE_TXQ_LEN);
        s_tx_count--;
        s_stats.tx_drop++;
    }
    bridge_frame_t *slot = &s_txq[s_tx_tail];
    slot->len = (uint8_t)len;
    memcpy(slot->data, frame, len);
    s_tx_tail = (uint8_t)((s_tx_tail + 1) % BRIDGE_TXQ_LEN);
    s_tx_count++;
}

static void module_handle_frame(const uint8_t *frame, size_t len)
{
    s_stats.module_rx++;
    module_link_note_valid_frame(&s_link, (uint64_t)esp_timer_get_time());

    // Module -> radio frames use sync 0xC8 (or already 0xEA on some
    // firmware); the PL18 CRSF2 radio expects 0xEA as the first byte. The
    // CRC only covers type..payload, so rewriting byte 0 needs no update.
    uint8_t norm[BRIDGE_FRAME_MAX];
    if (len > sizeof(norm)) {
        return;
    }
    memcpy(norm, frame, len);
    norm[0] = 0xEA;

    // Replies to helper-origin frames are consumed by crsf_driver for the UI /
    // BLE / CONFIG state and never forwarded to the radio, in both monitor and
    // CONFIG sessions. Normal module telemetry keeps flowing to the radio.
    const int64_t now_us = esp_timer_get_time();
    const uint8_t ftype = len >= 3 ? frame[2] : 0;
    const bool helper_dest = len >= 5 && frame[3] == 0xEA;
    const bool fc_msp_reply =
        helper_dest && ftype == 0x7B && frame[4] == 0xC8;
    const bool extended_helper_reply =
        helper_dest &&
        (ftype == 0x29 || ftype == 0x2B || ftype == 0x2D ||
         ftype == 0x2E || ftype == 0x7B || ftype == 0x7C);
    const bool helper_reply =
        fc_msp_reply || extended_helper_reply ||
        ((ftype == 0x29 || ftype == 0x2E) &&
         now_us < s_helper_reply_until_us);
    if (helper_reply) {
        s_module_reply_us = now_us;
    } else {
        // Translate standard CRSF link statistics into the CRSF2 wire format
        // the PL18 expects (positive-magnitude/dBm RSSI, active antenna at
        // offset 0, stale RSSI masked when the matching LQ is 0, recomputed
        // CRC). The parser still gets the raw frame.
        uint8_t radio[BRIDGE_FRAME_MAX];
        memcpy(radio, norm, len);
        (void)v2_crsf2_rewrite_link_stats(radio, len);
        txq_push(radio, len);
    }
    // Feed the parser for every valid frame so the driver can update ELRS
    // status, parameter cache and UID regardless of CONFIG ownership.
    parseq_push(norm, len);
}

static void module_feed_bytes(const uint8_t *data, size_t n)
{
    if (n == 0) {
        return;
    }
    if (n >= sizeof(s_acc)) {
        data += n - sizeof(s_acc);
        n = sizeof(s_acc);
        s_acc_len = 0;
    }
    if (s_acc_len + n > sizeof(s_acc)) {
        const size_t drop = s_acc_len + n - sizeof(s_acc);
        memmove(s_acc, s_acc + drop, s_acc_len - drop);
        s_acc_len -= drop;
    }
    memcpy(s_acc + s_acc_len, data, n);
    s_acc_len += n;

    size_t off = 0;
    while (s_acc_len - off >= 2) {
        const uint8_t *f = &s_acc[off];
        if (!valid_header(f[0])) {
            off++;
            continue;
        }
        const uint8_t pl = f[1];
        if (pl < 2 || pl > 62) {
            off++;
            continue;
        }
        const size_t flen = (size_t)pl + 2;
        if (s_acc_len - off < flen) {
            break;
        }
        if (v2_crsf2_crc8_d5(&f[2], (size_t)pl - 1) != f[flen - 1]) {
            s_stats.module_crc++;
            off++;
            continue;
        }
        module_handle_frame(f, flen);
        off += flen;
    }
    if (off > 0) {
        memmove(s_acc, s_acc + off, s_acc_len - off);
        s_acc_len -= off;
    }
}

static void drain_uart(void)
{
    uint8_t buf[BRIDGE_UART_CHUNK];
    for (int i = 0; i < 32; i++) {
        const int n = halfduplex_uart_read_bytes(buf, sizeof(buf));
        if (n <= 0) {
            break;
        }
        s_last_mod_rx_us = esp_timer_get_time();
        const size_t got = (n > (int)sizeof(buf)) ? sizeof(buf) : (size_t)n;
        module_feed_bytes(buf, got);
    }
}

static void radio_handle_frame(const uint8_t *frame, size_t len, int64_t done_us)
{
    s_stats.radio_rx++;

    // Forward the radio's channel frame to the module unchanged (0xEE...).
    // The module answers with its 0xC8 telemetry/status frames right after.
    // Start the forward first and parse the frame for the passive monitor
    // afterwards, so the monitor work overlaps the module UART transmission
    // instead of sitting on the radio -> module critical path.
    const int written = halfduplex_uart_send_blocking(frame, len);
    s_last_mod_tx_us = esp_timer_get_time();
    if (written == (int)len) {
        s_stats.fwd_ok++;
    } else {
        s_stats.fwd_fail++;
    }

    // Feed the passive monitor / link-stats parser (no bus I/O).
    crsf_driver_bridge_feed_frame(frame, len, true);

    // Reply-window timing from valid frame completions.
    if (s_have_last) {
        const int64_t delta = done_us - s_last_done_us;
        // Track the radio frame period across the full forwarding range so
        // FC MSP requests can find a safe gap even when the telemetry window
        // below is disabled.
        if (delta >= BRIDGE_FC_MSP_PERIOD_MIN_US &&
            delta <= BRIDGE_FC_MSP_PERIOD_MAX_US) {
            if (!s_frame_period_valid) {
                s_frame_period_us = delta;
            } else {
                s_frame_period_us = (s_frame_period_us * 7 + delta) / 8;
            }
            s_frame_period_valid = true;
        } else {
            s_frame_period_valid = false;
        }
        if (delta > 50000) {
            // Radio was quiet for a while (menu / reconnect): restart period
            // learning and discard stale replies queued for the old session.
            txq_clear();
            s_period_samples = 0;
            s_tx_enabled = false;
        } else if (delta >= 6000 && delta <= 25000) {
            if (s_period_samples == 0) {
                s_period_us = delta;
            } else {
                s_period_us = (s_period_us * 7 + delta) / 8;
            }
            s_period_samples++;
            if (s_period_samples >= 2) {
                s_tx_enabled = true;
            }
        } else {
            // Missed or corrupted frame(s): relearn before transmitting.
            s_period_samples = 0;
            s_tx_enabled = false;
        }
    }
    s_last_done_us = done_us;
    s_have_last = true;

    if (s_tx_enabled) {
        int64_t win = s_period_us - BRIDGE_WINDOW_GUARD_US;
        if (win > BRIDGE_WINDOW_MAX_US) {
            win = BRIDGE_WINDOW_MAX_US;
        }
        if (win < 0) {
            win = 0;
        }
        s_window_start_us = done_us + BRIDGE_TX_START_DELAY_US;
        s_window_end_us = done_us + win;
        s_next_tx_us = 0;
    } else {
        s_window_start_us = 0;
        s_window_end_us = 0;
    }
}

static void bridge_try_tx(void)
{
    bool sent_in_call = false;

    while (s_tx_enabled && s_tx_count > 0) {
        int64_t now = esp_timer_get_time();
        int64_t wait_until = 0;

        if (now < s_window_start_us) {
            if (s_window_start_us - now > 600) {
                return;
            }
            wait_until = s_window_start_us;
        } else {
            if (now > s_window_end_us) {
                return;
            }
            if (now < s_next_tx_us) {
                if (!sent_in_call) {
                    return;
                }
                // Back-to-back telemetry replies: wait out only the
                // inter-frame gap instead of sleeping a full bridge loop tick
                // between them.
                if (s_next_tx_us - now > 600) {
                    return;
                }
                wait_until = s_next_tx_us;
            }
        }

        const bridge_frame_t *slot = &s_txq[s_tx_head];
        const size_t len = slot->len;
        // Build the RMT symbols before waiting for the reply window, so the
        // CPU conversion is not on the critical path once the window opens.
        if (!v2_radio_link_prepare_tx(slot->data, len)) {
            s_tx_head = (uint8_t)((s_tx_head + 1) % BRIDGE_TXQ_LEN);
            s_tx_count--;
            s_stats.radio_tx_fail++;
            continue;
        }

        if (wait_until > now) {
            // Drain module UART bytes while waiting out the reply window
            // instead of spinning with the half-duplex receiver stalled.
            s_tx_hold_head = true;
            while (esp_timer_get_time() < wait_until) {
                drain_uart();
            }
            s_tx_hold_head = false;
            now = esp_timer_get_time();
            if (now > s_window_end_us) {
                return;
            }
            if (now < s_next_tx_us) {
                if (!sent_in_call) {
                    return;
                }
                if (s_next_tx_us - now > 600) {
                    return;
                }
                s_tx_hold_head = true;
                while (esp_timer_get_time() < s_next_tx_us) {
                    drain_uart();
                }
                s_tx_hold_head = false;
                now = esp_timer_get_time();
                if (now > s_window_end_us) {
                    return;
                }
            }
        }

        const int64_t dur_us = (int64_t)len * 25 + 100;
        if (now + dur_us > s_window_end_us) {
            return;
        }
        s_tx_head = (uint8_t)((s_tx_head + 1) % BRIDGE_TXQ_LEN);
        s_tx_count--;

        if (v2_radio_link_send_prepared()) {
            s_stats.radio_tx++;
        } else {
            s_stats.radio_tx_fail++;
        }
        sent_in_call = true;
        s_next_tx_us = esp_timer_get_time() + BRIDGE_TX_GAP_US;

        // Module UART RX kept filling while the RMT TX blocked us; drain it
        // before the next loop check so burst replies join this window.
        drain_uart();
    }
}

static bool bridge_query_line_ready(int64_t now, bool radio_active)
{
    // The module UART is half-duplex: only talk in the quiet gap after our
    // last transmission and after the module's reply has been drained.
    if (s_last_mod_tx_us != 0 &&
        (now - s_last_mod_tx_us) < BRIDGE_PING_IDLE_GAP_US) {
        return false;
    }
    if (s_last_mod_rx_us != 0 &&
        (now - s_last_mod_rx_us) < BRIDGE_PING_MOD_RX_QUIET_US) {
        return false;
    }
    if (radio_active) {
        if (!s_tx_enabled || s_period_us < 8000) {
            return false;
        }
        if (now + BRIDGE_PING_RADIO_SLACK_US > s_last_done_us + s_period_us) {
            return false;
        }
    }
    return true;
}

static bool bridge_fc_msp_line_ready(int64_t now, bool radio_active)
{
    // Same half-duplex UART quiet checks as the periodic module queries.
    if (s_last_mod_tx_us != 0 &&
        (now - s_last_mod_tx_us) < BRIDGE_PING_IDLE_GAP_US) {
        return false;
    }
    if (s_last_mod_rx_us != 0 &&
        (now - s_last_mod_rx_us) < BRIDGE_PING_MOD_RX_QUIET_US) {
        return false;
    }
    if (radio_active) {
        if (!s_frame_period_valid) {
            return false;
        }
        if (now + BRIDGE_FC_MSP_RADIO_SLACK_US >
            s_last_done_us + s_frame_period_us) {
            return false;
        }
    }
    return true;
}

static bool bridge_driver_line_ready(int64_t now, bool radio_active)
{
    // Half-duplex quiet checks plus enough room for a parameter/RX-model
    // frame and the module's immediate reply before the next radio frame.
    if (s_last_mod_tx_us != 0 &&
        (now - s_last_mod_tx_us) < BRIDGE_PING_IDLE_GAP_US) {
        return false;
    }
    if (s_last_mod_rx_us != 0 &&
        (now - s_last_mod_rx_us) < BRIDGE_PING_MOD_RX_QUIET_US) {
        return false;
    }
    if (radio_active) {
        if (!s_frame_period_valid) {
            return false;
        }
        if (now + BRIDGE_DRIVER_RADIO_SLACK_US >
            s_last_done_us + s_frame_period_us) {
            return false;
        }
    }
    return true;
}

static void bridge_link_tick(void)
{
    const int64_t now = esp_timer_get_time();
    const bool radio_active =
        s_have_last && (now - s_last_done_us) < BRIDGE_RADIO_QUIET_US;

    if (module_link_should_ping(&s_link, (uint64_t)now)) {
        if (bridge_query_line_ready(now, radio_active)) {
            const int burst = module_link_probe_ping_burst(&s_link);
            for (int i = 0; i < burst; i++) {
                if (!crsf_driver_bridge_send_ping()) {
                    break;
                }
            }
            s_last_mod_tx_us = esp_timer_get_time();
        }
        module_link_note_ping(&s_link, (uint64_t)now);
    }

    switch (module_link_tick(&s_link, (uint64_t)now)) {
    case MODULE_LINK_ACTION_LOCK: {
        const module_link_candidate_t *c = module_link_current(&s_link);
        if (c) {
            crsf_driver_set_transport_family(c->family);
        }
        ESP_LOGI(TAG, "link locked: baud=%lu inverted=%d family=%d",
                 (unsigned long)(c ? c->baud : 0), c ? (int)c->inverted : 0,
                 c ? (int)c->family : 0);
        break;
    }
    case MODULE_LINK_ACTION_NEXT: {
        s_acc_len = 0;
        const module_link_candidate_t *c = module_link_current(&s_link);
        if (c) {
            (void)halfduplex_uart_set_line_config(c->baud, c->inverted);
        }
        ESP_LOGI(TAG, "link probe: next candidate baud=%lu inverted=%d",
                 (unsigned long)(c ? c->baud : 0), c ? (int)c->inverted : 0);
        break;
    }
    case MODULE_LINK_ACTION_RELOCK:
        s_acc_len = 0;
        ESP_LOGW(TAG, "link lost: re-probing");
        break;
    default:
        break;
    }
}

static void bridge_try_module_queries(void)
{
    if (!s_link.locked) {
        // The probe owns the bus until two valid frames identify the link.
        return;
    }
    int64_t now = esp_timer_get_time();
    bool radio_active =
        s_have_last && (now - s_last_done_us) < BRIDGE_RADIO_QUIET_US;

    crsf_driver_bridge_fc_msp_tick();

    // Tell the module which model is active at boot, whenever the module
    // becomes alive/resets, and when the ID changes (both monitor and CONFIG
    // sessions). EdgeTX sends this before its initial device ping.
    if (crsf_driver_bridge_model_id_pending() &&
        bridge_driver_line_ready(now, radio_active)) {
        if (crsf_driver_bridge_send_model_id()) {
            s_last_mod_tx_us = esp_timer_get_time();
        }
    }

    // CONFIG session helper traffic (UID/bind MSP, writes, parameter tree
    // reads, RX Model ID lookup) is interleaved in the same gaps.
    now = esp_timer_get_time();
    radio_active =
        s_have_last && (now - s_last_done_us) < BRIDGE_RADIO_QUIET_US;
    if (bridge_driver_line_ready(now, radio_active) &&
        crsf_driver_bridge_send_pending(xTaskGetTickCount())) {
        s_last_mod_tx_us = esp_timer_get_time();
        return;
    }

    // Forward an outstanding FC MSP request during an idle gap. Fetch
    // requests yield to the radio's own forwarded traffic and are disabled
    // while a CONFIG session is active.
    now = esp_timer_get_time();
    radio_active =
        s_have_last && (now - s_last_done_us) < BRIDGE_RADIO_QUIET_US;
    if (crsf_driver_bridge_fc_msp_wants_request() &&
        bridge_fc_msp_line_ready(now, radio_active)) {
        if (crsf_driver_bridge_fc_msp_send_request()) {
            s_last_mod_tx_us = esp_timer_get_time();
        }
    }

    now = esp_timer_get_time();
    radio_active =
        s_have_last && (now - s_last_done_us) < BRIDGE_RADIO_QUIET_US;
    crsf_status_t st;
    crsf_driver_get_status_snapshot(&st);
    const bool need_info = !st.query_completed;
    if (now >= s_next_ping_us && bridge_query_line_ready(now, radio_active)) {
        s_helper_reply_until_us = now + BRIDGE_PING_REPLY_WINDOW_US;

        // ELRS autobaud only switches baud after >=300 RX edges on its boot
        // baud and parks on the right baud/inversion for just ~250 ms before
        // cycling again. When the radio is quiet (module powered up alone),
        // repeat the ping burst often enough to hit that window until the
        // module answers once. While device info is still missing on an
        // active link, poll roughly once per radio slot like EdgeTX's ping.
        const bool module_known =
            s_module_reply_us != 0 &&
            (now - s_module_reply_us) < BRIDGE_PING_KNOWN_US;
        const bool wake = !radio_active && !module_known;
        int64_t next;
        if (wake) {
            next = now + BRIDGE_PING_WAKE_RETRY_US;
        } else if (need_info) {
            next = now + BRIDGE_PING_INFO_RETRY_US;
        } else {
            next = now + BRIDGE_PING_PERIOD_US;
        }
        s_next_ping_us = next;
        const int count = wake ? BRIDGE_PING_WAKE_COUNT : 1;
        for (int i = 0; i < count; i++) {
            if (!crsf_driver_bridge_send_ping()) {
                break;
            }
        }
        s_last_mod_tx_us = esp_timer_get_time();
    }

    now = esp_timer_get_time();
    radio_active =
        s_have_last && (now - s_last_done_us) < BRIDGE_RADIO_QUIET_US;
    if (!s_settings_active && now >= s_next_status_us &&
        bridge_query_line_ready(now, radio_active)) {
        s_helper_reply_until_us = now + BRIDGE_PING_REPLY_WINDOW_US;
        s_next_status_us = now + BRIDGE_STATUS_PERIOD_US;
        if (crsf_driver_bridge_send_elrs_status_request()) {
            s_last_mod_tx_us = esp_timer_get_time();
        }
    }
}

static TaskHandle_t s_bridge_task = NULL;

static void bridge_uart_wake_task(void *arg)
{
    (void)arg;
    while (1) {
        if (!halfduplex_uart_wait_event()) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (s_bridge_task) {
            xTaskNotifyGive(s_bridge_task);
        }
    }
}

static void bridge_task(void *arg)
{
    (void)arg;
    esp_task_wdt_add(NULL);

    const esp_err_t err = v2_radio_link_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "radio link init failed: %s", esp_err_to_name(err));
        while (1) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            esp_task_wdt_reset();
        }
    }

    s_bridge_task = xTaskGetCurrentTaskHandle();
    if (xTaskCreate(bridge_uart_wake_task, "bridge_uart_wake", 2048, NULL, 7,
                    NULL) != pdPASS) {
        ESP_LOGW(TAG, "UART wake task failed; using 1 ms polling");
    }

    module_link_init(&s_link, (uint64_t)esp_timer_get_time());
    const module_link_candidate_t *c0 = module_link_current(&s_link);
    if (c0) {
        (void)halfduplex_uart_set_line_config(c0->baud, c0->inverted);
    }

    uint32_t last_log_ms = xTaskGetTickCount();
    while (1) {
        // Woken by the RMT RX done callback, by module UART events, or at
        // least every 1 ms for timers and the reply window.
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1));

        // CONFIG session ownership (physical UI or BLE). It only gates
        // helper configuration operations; RC forwarding and module telemetry
        // keep running on the same bridge task throughout.
        bool settings_req;
        bool mode_changed;
        portENTER_CRITICAL(&s_mode_lock);
        settings_req = s_settings_req || s_ble_config_req;
        mode_changed = settings_req != s_settings_active;
        if (mode_changed) {
            s_settings_active = settings_req;
        }
        portEXIT_CRITICAL(&s_mode_lock);
        if (mode_changed) {
            crsf_driver_set_bridge_settings_mode(settings_req);
            ESP_LOGI(TAG, "config session %s (RC forwarding continues)",
                     settings_req ? "ON" : "OFF");
        }

        uint8_t frame[BRIDGE_FRAME_MAX];
        for (;;) {
            size_t len = 0;
            int64_t done_us = 0;
            if (!v2_radio_link_poll_rx(frame, &len, &done_us)) {
                break;
            }
            radio_handle_frame(frame, len, done_us);
        }

        drain_uart();
        bridge_link_tick();
        bridge_try_tx();
        bridge_process_parseq();
        crsf_driver_bridge_poll();
        bridge_try_module_queries();

        const TickType_t now = xTaskGetTickCount();
        if (pdMS_TO_TICKS(now - last_log_ms) >= pdMS_TO_TICKS(3000)) {
            last_log_ms = now;
            uint32_t rx_events = 0, rx_bad = 0;
            v2_radio_link_get_rx_counters(&rx_events, &rx_bad);
            ESP_LOGI(TAG,
                     "BRG r=%lu ev=%lu bad=%lu fwd=%lu fail=%lu m=%lu crc=%lu tx=%lu tf=%lu drop=%lu per=%lld q=%u",
                     (unsigned long)s_stats.radio_rx,
                     (unsigned long)rx_events,
                     (unsigned long)rx_bad,
                     (unsigned long)s_stats.fwd_ok,
                     (unsigned long)s_stats.fwd_fail,
                     (unsigned long)s_stats.module_rx,
                     (unsigned long)s_stats.module_crc,
                     (unsigned long)s_stats.radio_tx,
                     (unsigned long)s_stats.radio_tx_fail,
                     (unsigned long)s_stats.tx_drop,
                     (long long)(s_tx_enabled ? s_period_us : 0),
                     (unsigned)s_tx_count);
        }
        esp_task_wdt_reset();
    }
}

bool v2_bridge_set_settings_mode(bool enable)
{
    bool accepted = true;
    portENTER_CRITICAL(&s_mode_lock);
    if (enable) {
        // BLE config or OTA owns the mode; refuse the local-UI request.
        if (s_ble_config_req || s_ota_req) {
            accepted = false;
        } else {
            s_settings_req = true;
        }
    } else {
        s_settings_req = false;
    }
    portEXIT_CRITICAL(&s_mode_lock);
    return accepted;
}

bool v2_bridge_ble_config_enter(void)
{
    bool accepted = false;
    portENTER_CRITICAL(&s_mode_lock);
    if (s_ble_config_req) {
        accepted = true;
    } else if (!s_settings_req && !s_settings_active && !s_ota_req) {
        s_ble_config_req = true;
        accepted = true;
    }
    portEXIT_CRITICAL(&s_mode_lock);
    return accepted;
}

void v2_bridge_ble_config_exit(void)
{
    portENTER_CRITICAL(&s_mode_lock);
    s_ble_config_req = false;
    portEXIT_CRITICAL(&s_mode_lock);
}

bool v2_bridge_ota_enter(void)
{
    bool accepted = false;
    bool entered = false;
    portENTER_CRITICAL(&s_mode_lock);
    if (s_ota_req) {
        accepted = true;
    } else if (!s_ble_config_req && !s_settings_req && !s_settings_active) {
        s_ota_req = true;
        accepted = true;
        entered = true;
    }
    portEXIT_CRITICAL(&s_mode_lock);
    if (entered) {
        crsf_driver_fc_msp_cancel(FC_MSP_ERR_CANCELLED);
    }
    return accepted;
}

void v2_bridge_ota_exit(void)
{
    portENTER_CRITICAL(&s_mode_lock);
    s_ota_req = false;
    portEXIT_CRITICAL(&s_mode_lock);
}

bool v2_bridge_ota_active(void)
{
    bool active;
    portENTER_CRITICAL(&s_mode_lock);
    active = s_ota_req;
    portEXIT_CRITICAL(&s_mode_lock);
    return active;
}

bool v2_bridge_ble_config_active(void)
{
    bool active;
    portENTER_CRITICAL(&s_mode_lock);
    active = s_ble_config_req;
    portEXIT_CRITICAL(&s_mode_lock);
    return active;
}

bool v2_bridge_settings_active(void)
{
    bool active;
    portENTER_CRITICAL(&s_mode_lock);
    active = s_settings_active;
    portEXIT_CRITICAL(&s_mode_lock);
    return active;
}

esp_err_t v2_bridge_start(void)
{
    const BaseType_t ok = xTaskCreate(bridge_task, "v2_bridge", 4096, NULL, 6, NULL);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
