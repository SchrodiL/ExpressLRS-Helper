#include "v2_crsf2_test.h"

#if V2_CRSF2_TELEMETRY_TEST

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

#include "halfduplex_uart.h"
#include "user_config.h"
#include "v2_config.h"

static const char *TAG = "crsf2_test";

// ---- PL18 Ultra CRSF2 timing (see CRSF2.md) ----
// The radio sends a 26-byte 0x16 frame (593.75 us at 8N0.5 / 416000 baud) and
// releases the bus 800 us after the start of that frame. Wait a little past
// the release before driving the reply; the next channel frame is ~15 ms
// after the previous one, so a telemetry frame (~320 us in 8N1) fits easily.
#define CRSF2_TX_START_DELAY_US 1000
// Give up on a reply that cannot start this long after its frame start: the
// next radio frame is about to begin.
#define CRSF2_TX_LATEST_US 5000
// Edges inside a frame are at most ~22 us apart (416000 baud, longest run in
// one byte incl. start/stop), while the bus idles for ~14 ms between frames.
// An edge after this much silence starts a candidate frame.
#define CRSF2_FRAME_GAP_US 200
// A lone glitch shortly before the real frame must not become the timing
// reference. If a candidate burst is still only one or two edges old and
// then goes quiet for longer than this, the next edge re-anchors the frame
// start to the real 0x16 burst.
#define CRSF2_REANCHOR_GAP_US 60
// A real 26-byte 0x16 frame produces many edges of either polarity; this
// filters out a lone glitch on the idle bus.
#define CRSF2_FRAME_MIN_EDGES 4

#define CRSF2_ADDR_RADIO      0xEA
#define CRSF2_TYPE_LINK_STATS 0x14
#define CRSF2_TYPE_BATTERY    0x08

static TaskHandle_t s_task = NULL;
static SemaphoreHandle_t s_tx_lock = NULL;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t s_tx_phase = 0;
static volatile bool s_enabled = false;  // test responder active (bypass mode)
static volatile bool s_armed = false;    // waiting for a candidate frame start
static volatile bool s_waiting = false;  // candidate seen, burst being timed
static volatile int64_t s_last_edge_us = 0;
static volatile int64_t s_frame_start_us = 0;
static volatile uint32_t s_edge_count = 0;
static volatile uint32_t s_start_edge_count = 0;
static bool s_isr_ready = false;

static uint8_t crsf2_crc8(const uint8_t *data, size_t len)
{
    uint8_t crc = 0;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0xD5)
                               : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

// 0x14 link statistics: EA 0C 14 <10 data bytes> CRC.
// Virtual values: both antennas -70 dBm (0x46), LQ 100 %, SNR 10 dB,
// antenna 0, RF mode 2, power index 2, downlink -70 dBm / 100 % / 10 dB.
// PL18 Ultra reads data offset 1 (uplink RSSI antenna 2): 0x46 -> -70 dBm;
// 0x1F is its standby sentinel and must not be used as a real value.
static size_t crsf2_build_link_stats(uint8_t out[14])
{
    static const uint8_t data[10] = {
        0x46, 0x46, 0x64, 0x0A, 0x00, 0x02, 0x02, 0x46, 0x64, 0x0A,
    };
    out[0] = CRSF2_ADDR_RADIO;
    out[1] = 12; /* data (10) + type + CRC */
    out[2] = CRSF2_TYPE_LINK_STATS;
    memcpy(&out[3], data, sizeof(data));
    out[13] = crsf2_crc8(&out[2], 11);
    return 14;
}

// 0x08 battery sensor: EA 0A 08 <8 data bytes> CRC.
// CRSF2 units: voltage 0.1 V/LSB, current 0.1 A/LSB, capacity mAh, percent.
// Virtual values from the CRSF2.md example: 12.3 V, 4.5 A, 513 mAh, 80 %.
static size_t crsf2_build_battery(uint8_t out[12])
{
    out[0] = CRSF2_ADDR_RADIO;
    out[1] = 10; /* data (8) + type + CRC */
    out[2] = CRSF2_TYPE_BATTERY;
    out[3] = 0x00;
    out[4] = 0x7B; /* 123 -> 12.3 V */
    out[5] = 0x00;
    out[6] = 0x2D; /* 45 -> 4.5 A */
    out[7] = 0x00;
    out[8] = 0x02;
    out[9] = 0x01; /* 513 mAh */
    out[10] = 0x50; /* 80 % */
    out[11] = crsf2_crc8(&out[2], 9);
    return 12;
}

static void IRAM_ATTR crsf2_line_isr(void *arg)
{
    (void)arg;
    const int64_t now = esp_timer_get_time();
    BaseType_t woken = pdFALSE;

    portENTER_CRITICAL_ISR(&s_lock);
    s_edge_count++;
    if (s_enabled) {
        if (s_armed && (now - s_last_edge_us) > CRSF2_FRAME_GAP_US) {
            // First edge after bus idle: candidate 0x16 frame start.
            s_armed = false;
            s_waiting = true;
            s_frame_start_us = now;
            s_start_edge_count = s_edge_count;
            vTaskNotifyGiveFromISR(s_task, &woken);
        } else if (s_waiting &&
                   (s_edge_count - s_start_edge_count) <= 2U &&
                   (now - s_last_edge_us) > CRSF2_REANCHOR_GAP_US) {
            // The candidate was an isolated glitch; re-anchor to the first
            // edge of the real burst that follows.
            s_frame_start_us = now;
            s_start_edge_count = s_edge_count;
            vTaskNotifyGiveFromISR(s_task, &woken);
        }
    }
    s_last_edge_us = now;
    portEXIT_CRITICAL_ISR(&s_lock);

    if (woken) {
        portYIELD_FROM_ISR(woken);
    }
}

static void crsf2_test_task(void *arg)
{
    (void)arg;
    int64_t handled_start = 0;

    for (;;) {
        if (ulTaskNotifyTake(pdTRUE, portMAX_DELAY) == 0) {
            continue;
        }

        int64_t start;
        bool active;
        portENTER_CRITICAL(&s_lock);
        active = s_enabled;
        start = s_frame_start_us;
        portEXIT_CRITICAL(&s_lock);
        if (!active || start <= handled_start) {
            continue;
        }
        handled_start = start;

        // Wait past the PL18's TX release (800 us) without a 1 ms tick.
        // Re-read s_frame_start_us around the wait so a re-anchored glitch
        // moves the reply to 1000 us after the real frame start.
        bool ready = false;
        for (;;) {
            portENTER_CRITICAL(&s_lock);
            active = s_enabled;
            start = s_frame_start_us;
            portEXIT_CRITICAL(&s_lock);
            if (!active) {
                break;
            }
            if (start > handled_start) {
                handled_start = start;
            }
            const int64_t now = esp_timer_get_time();
            if (now - start > CRSF2_TX_LATEST_US) {
                break; // stale notification; reply window is gone
            }
            const int64_t target = start + CRSF2_TX_START_DELAY_US;
            if (now >= target) {
                ready = true;
                break;
            }
            while (esp_timer_get_time() < target) {
            }
        }
        if (!active) {
            continue;
        }

        uint32_t edges;
        portENTER_CRITICAL(&s_lock);
        edges = s_edge_count - s_start_edge_count;
        active = s_enabled;
        portEXIT_CRITICAL(&s_lock);

        if (ready && active && edges >= CRSF2_FRAME_MIN_EDGES) {
            // One telemetry frame per radio window, alternating 0x14 and
            // 0x08 (~33 Hz each). Keeping one frame per window also works
            // if the PL18 only consumes a single reply per cycle.
            uint8_t buf[14];
            size_t n = 0;
            xSemaphoreTake(s_tx_lock, portMAX_DELAY);
            // Re-check under the TX lock: set_enabled(false) flips s_enabled
            // first and then waits for this lock before changing polarity.
            portENTER_CRITICAL(&s_lock);
            active = s_enabled;
            s_waiting = false;
            portEXIT_CRITICAL(&s_lock);
            if (active) {
                if ((s_tx_phase++ & 1U) == 0) {
                    n = crsf2_build_link_stats(buf);
                } else {
                    n = crsf2_build_battery(buf);
                }
                (void)halfduplex_uart_send_blocking(buf, n);
            }
            xSemaphoreGive(s_tx_lock);
        }

        // Re-arm once the bus is back in RX. The next radio frame is ~13 ms
        // away, far above the idle-gap threshold.
        portENTER_CRITICAL(&s_lock);
        s_waiting = false;
        if (s_enabled) {
            s_last_edge_us = esp_timer_get_time();
            s_armed = true;
        }
        portEXIT_CRITICAL(&s_lock);
    }
}

static bool sample_line_high(int samples)
{
    int high = 0;
    for (int i = 0; i < samples; i++) {
        if (gpio_get_level(CRSF_GPIO_TXRX)) {
            high++;
        }
        esp_rom_delay_us(10);
    }
    return high * 2 > samples;
}

// CRSF2 idles high (non-inverted); S.Port-style CRSF idles low (inverted).
// While the radio is connected it drives the bus during its channel frames
// and otherwise holds the idle level. Pull the bus up and see whether the
// external driver still holds it low; if the line is floating we assume the
// documented CRSF2 normal polarity.
static bool detect_line_inverted(void)
{
    gpio_pullup_en(CRSF_GPIO_TXRX);
    gpio_pulldown_dis(CRSF_GPIO_TXRX);
    return !sample_line_high(300);
}

static void crsf2_test_init_once(void)
{
    if (s_isr_ready) {
        return;
    }

    esp_err_t err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "gpio isr service: %s", esp_err_to_name(err));
        return;
    }

    gpio_set_intr_type(CRSF_GPIO_TXRX, GPIO_INTR_NEGEDGE);
    err = gpio_isr_handler_add(CRSF_GPIO_TXRX, crsf2_line_isr, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio isr add: %s", esp_err_to_name(err));
        return;
    }
    // gpio_isr_handler_add enables the interrupt; keep it off until
    // v2_crsf2_test_set_enabled(true) configures the line polarity.
    gpio_intr_disable(CRSF_GPIO_TXRX);

    s_tx_lock = xSemaphoreCreateMutex();
    if (s_tx_lock == NULL) {
        ESP_LOGE(TAG, "mutex create failed");
        gpio_isr_handler_remove(CRSF_GPIO_TXRX);
        return;
    }

    // The handler is added disarmed (s_armed == false) so it cannot notify
    // before the task handle exists.
    if (xTaskCreate(crsf2_test_task, "crsf2_test", 4096, NULL, 6, &s_task) != pdPASS) {
        ESP_LOGE(TAG, "task create failed");
        vSemaphoreDelete(s_tx_lock);
        s_tx_lock = NULL;
        gpio_isr_handler_remove(CRSF_GPIO_TXRX);
        return;
    }
    s_isr_ready = true;
}

void v2_crsf2_test_set_enabled(bool enabled)
{
    if (enabled) {
        if (s_enabled) {
            return;
        }
        crsf2_test_init_once();
        if (!s_isr_ready) {
            return;
        }

        // CRSF2 physical layer: 416000 baud, 8N0.5 on the radio. The ESP32
        // UART has no 0.5-stop option; transmitting 8N1 (one stop bit) is
        // accepted by the PL18 because its stop sample still sees a high
        // line at the 0.5-stop position.
        xSemaphoreTake(s_tx_lock, portMAX_DELAY);
        (void)halfduplex_uart_set_baudrate(V2_LISTEN_BAUDRATE);
        const bool inverted = detect_line_inverted();
        halfduplex_uart_set_inverted(inverted);
        gpio_set_intr_type(CRSF_GPIO_TXRX,
                           inverted ? GPIO_INTR_POSEDGE : GPIO_INTR_NEGEDGE);

        portENTER_CRITICAL(&s_lock);
        s_enabled = true;
        s_waiting = false;
        s_armed = true;
        s_last_edge_us = esp_timer_get_time() - CRSF2_FRAME_GAP_US - 1;
        portEXIT_CRITICAL(&s_lock);
        gpio_intr_enable(CRSF_GPIO_TXRX);
        xSemaphoreGive(s_tx_lock);

        ESP_LOGI(TAG, "CRSF2 telemetry test on: %lu baud, line %s",
                 (unsigned long)V2_LISTEN_BAUDRATE,
                 inverted ? "inverted" : "normal");
    } else {
        if (!s_enabled) {
            return;
        }
        // Stop the edge ISR first so it does not fire on master-mode traffic.
        gpio_intr_disable(CRSF_GPIO_TXRX);
        portENTER_CRITICAL(&s_lock);
        s_enabled = false;
        s_armed = false;
        s_waiting = false;
        portEXIT_CRITICAL(&s_lock);
        // Wait for any in-flight telemetry frame before touching the bus.
        xSemaphoreTake(s_tx_lock, portMAX_DELAY);
        halfduplex_uart_set_inverted(CRSF_TXRX_INVERTED != 0);
        xSemaphoreGive(s_tx_lock);
        ESP_LOGI(TAG, "CRSF2 telemetry test off");
    }
}

#endif /* V2_CRSF2_TELEMETRY_TEST */
