#include "log_gate.h"

#include <fcntl.h>
#include <stdbool.h>
#include <strings.h>
#include <unistd.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "sdkconfig.h"
#include "driver/usb_serial_jtag.h"
#include "esp_log.h"

static const char *TAG = "log_gate";

// Primary USB-Serial-JTAG console registers /dev/usbserjtag; when it was
// only the secondary console the device showed up as /dev/secondary.
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#define LOG_GATE_PORT      "/dev/usbserjtag"
#else
#define LOG_GATE_PORT      "/dev/secondary"
#endif
#define LOG_GATE_POLL_MS   20
#define LOG_GATE_LINE_LEN  16

static void log_gate_apply(bool on)
{
    if (on) {
        // Everything compiled in (maximum level INFO) starts printing.
        esp_log_level_set("*", ESP_LOG_INFO);
        ESP_LOGI(TAG, "serial log enabled");
    } else {
        esp_log_level_set("*", ESP_LOG_NONE);
    }
}

// Reads line-oriented ASCII commands from the USB-Serial-JTAG console:
//   read  -> open the gate (logs start printing)
//   stop  -> close the gate again
static void log_gate_task(void *arg)
{
    (void)arg;
    int fd = -1;
    char line[LOG_GATE_LINE_LEN];
    size_t len = 0;
    bool gate_on = false;

    while (1) {
        if (fd < 0) {
            // No USJ driver is installed, so the VFS read path returns one
            // byte per call and only when the handle is NOT O_NONBLOCK (in
            // non-blocking mode it never looks at the hardware RX FIFO).
            // Without the driver the read still returns immediately when the
            // FIFO is empty, so it does not block the task.
            fd = open(LOG_GATE_PORT, O_RDONLY);
        }
        if (fd < 0) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }

        if (!usb_serial_jtag_is_connected()) {
            // Host unplugged: close the gate, so the next PC connection has
            // to send "read" again.
            if (gate_on) {
                gate_on = false;
                log_gate_apply(false);
            }
            len = 0;
        } else {
            char ch;
            while (read(fd, &ch, 1) == 1) {
                if (ch == '\r' || ch == '\n') {
                    line[len] = '\0';
                    if (len > 0) {
                        if (strcasecmp(line, "read") == 0) {
                            if (!gate_on) {
                                gate_on = true;
                                log_gate_apply(true);
                            }
                        } else if (strcasecmp(line, "stop") == 0) {
                            if (gate_on) {
                                ESP_LOGI(TAG, "serial log disabled");
                                gate_on = false;
                                log_gate_apply(false);
                            }
                        }
                    }
                    len = 0;
                } else if (ch == '\b' || ch == 0x7F) {
                    if (len > 0) {
                        len--;
                    }
                } else if (ch >= 0x20 && ch < 0x7F && len + 1 < sizeof(line)) {
                    line[len++] = ch;
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(LOG_GATE_POLL_MS));
    }
}

void log_gate_start(void)
{
    // The sdkconfig default level is NONE, so nothing prints during boot.
    // Keep the runtime level explicit in case the default ever changes.
    esp_log_level_set("*", ESP_LOG_NONE);
    xTaskCreate(log_gate_task, "log_gate", 3072, NULL, 1, NULL);
}
