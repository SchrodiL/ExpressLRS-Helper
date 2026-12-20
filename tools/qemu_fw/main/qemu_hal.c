/*
 * QEMU HAL for the ELRS Helper V2 UI prototype.
 *
 * Provides the ESP-IDF symbols that the real firmware UI sources reference
 * (ST7789 panel / SPI bus / GPIO / key ADC), backed by:
 *   - QEMU's esp_rgb virtual display (VRAM at 0x20000000, MMIO at 0x21000000)
 *   - a five-way key ladder fed from ASCII bytes arriving on UART1
 *
 * The panel framebuffer logic mirrors tools/sim/panel.c: what the glass shows
 * is the stream of esp_lcd_panel_draw_bitmap() rectangles, including the
 * dissolve strips, not just the UI's internal framebuffer.
 */
#include "qemu_hal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_err.h"
#include "esp_log.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/uart.h"

#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"

#include "esp_adc/adc_oneshot.h"

static const char *TAG = "qemu_hal";

#define QLCD_W 240
#define QLCD_H 135

/* ------------------------------------------------------------------ esp_rgb
 *
 * Register map from Espressif QEMU hw/display/esp_rgb.h (version 0.2):
 *   0x00 RGB_VERSION          MAJOR[31:16] MINOR[15:0]
 *   0x04 RGB_WIN_SIZE         WIDTH[31:16] HEIGHT[15:0]
 *   0x08 RGB_UPDATE_FROM      X[31:16]     Y[15:0]
 *   0x0c RGB_UPDATE_TO        X[31:16]     Y[15:0]
 *   0x10 RGB_UPDATE_CONTENT   source address (see note below)
 *   0x14 RGB_UPDATE_STATUS    ENA bit 0
 *   0x18 RGB_BPP_VALUE        16 or 32
 *
 * hw/display/esp_rgb.c reads RGB_UPDATE_CONTENT inside the VRAM region's own
 * AddressSpace (or the DRAM root region), i.e. it is an offset from the start
 * of VRAM. Physical VRAM base is 0x20000000, so content = 0 selects 0x20000000.
 */
#define RGB_VRAM_BASE          0x20000000u
#define RGB_MMIO_BASE          0x21000000u
#define RGB_REG_VERSION        0x00u
#define RGB_REG_WIN_SIZE       0x04u
#define RGB_REG_UPDATE_FROM    0x08u
#define RGB_REG_UPDATE_TO      0x0cu
#define RGB_REG_UPDATE_CONTENT 0x10u
#define RGB_REG_UPDATE_STATUS  0x14u
#define RGB_REG_BPP_VALUE      0x18u

static inline void rgb_wr(uint32_t reg, uint32_t val)
{
    *(volatile uint32_t *)(RGB_MMIO_BASE + reg) = val;
}

static inline uint32_t rgb_rd(uint32_t reg)
{
    return *(volatile uint32_t *)(RGB_MMIO_BASE + reg);
}

/* What the virtual glass shows. Starts black, like a freshly reset ST7789. */
static uint16_t s_panel[QLCD_H][QLCD_W];
static uint32_t s_pushes;
static uint32_t s_rgb_triggers;
static uint32_t s_rgb_version;
static bool s_rgb_configured;

static void rgb_configure(void)
{
    if (s_rgb_configured) {
        return;
    }
    s_rgb_version = rgb_rd(RGB_REG_VERSION);
    rgb_wr(RGB_REG_BPP_VALUE, 16); /* RGB565 */
    rgb_wr(RGB_REG_WIN_SIZE, ((uint32_t)QLCD_W << 16) | (uint32_t)QLCD_H);
    s_rgb_configured = true;
    ESP_LOGI(TAG, "esp_rgb version=0x%08lx window=%dx%d bpp=16 vram=0x%08lx",
             (unsigned long)s_rgb_version, QLCD_W, QLCD_H,
             (unsigned long)RGB_VRAM_BASE);
}

static void rgb_push_panel(void)
{
    rgb_configure();
    /* Keep the whole panel resident in VRAM so any QEMU refresh/screendump
     * picks up the latest glass contents, including after partial strip pushes. */
    memcpy((void *)RGB_VRAM_BASE, s_panel, sizeof(s_panel));
    __sync_synchronize();
    rgb_wr(RGB_REG_UPDATE_FROM, 0);
    rgb_wr(RGB_REG_UPDATE_TO, ((uint32_t)QLCD_W << 16) | (uint32_t)QLCD_H);
    rgb_wr(RGB_REG_UPDATE_CONTENT, 0);
    rgb_wr(RGB_REG_UPDATE_STATUS, 1);
    s_rgb_triggers++;
}

uint32_t qemu_hal_panel_pushes(void) { return s_pushes; }
uint32_t qemu_hal_rgb_triggers(void) { return s_rgb_triggers; }
uint32_t qemu_hal_rgb_version(void) { return s_rgb_version; }

/* ------------------------------------------------------------- panel shims */

esp_err_t spi_bus_initialize(spi_host_device_t host_id,
                             const spi_bus_config_t *bus_config,
                             spi_dma_chan_t dma_chan)
{
    (void)host_id;
    (void)bus_config;
    (void)dma_chan;
    return ESP_OK;
}

esp_err_t esp_lcd_new_panel_io_spi(esp_lcd_spi_bus_handle_t bus,
                                   const esp_lcd_panel_io_spi_config_t *io_config,
                                   esp_lcd_panel_io_handle_t *ret_io)
{
    (void)bus;
    (void)io_config;
    if (ret_io != NULL) {
        *ret_io = (esp_lcd_panel_io_handle_t)1;
    }
    return ESP_OK;
}

esp_err_t esp_lcd_new_panel_st7789(const esp_lcd_panel_io_handle_t io,
                                   const esp_lcd_panel_dev_config_t *panel_dev_config,
                                   esp_lcd_panel_handle_t *ret_panel)
{
    (void)io;
    (void)panel_dev_config;
    if (ret_panel != NULL) {
        *ret_panel = (esp_lcd_panel_handle_t)1;
    }
    return ESP_OK;
}

esp_err_t esp_lcd_panel_io_tx_param(esp_lcd_panel_io_handle_t io, int lcd_cmd,
                                    const void *param, size_t param_size)
{
    (void)io;
    (void)lcd_cmd;
    (void)param;
    (void)param_size;
    return ESP_OK;
}

esp_err_t esp_lcd_panel_io_tx_color(esp_lcd_panel_io_handle_t io, int lcd_cmd,
                                    const void *color, size_t color_size)
{
    (void)io;
    (void)lcd_cmd;
    (void)color;
    (void)color_size;
    return ESP_OK;
}

esp_err_t esp_lcd_panel_reset(esp_lcd_panel_handle_t panel) { (void)panel; return ESP_OK; }
esp_err_t esp_lcd_panel_init(esp_lcd_panel_handle_t panel) { (void)panel; return ESP_OK; }

esp_err_t esp_lcd_panel_invert_color(esp_lcd_panel_handle_t panel, bool invert_color_data)
{
    (void)panel;
    (void)invert_color_data;
    return ESP_OK;
}

esp_err_t esp_lcd_panel_swap_xy(esp_lcd_panel_handle_t panel, bool swap_axes)
{
    (void)panel;
    (void)swap_axes;
    return ESP_OK;
}

esp_err_t esp_lcd_panel_mirror(esp_lcd_panel_handle_t panel, bool mirror_x, bool mirror_y)
{
    (void)panel;
    (void)mirror_x;
    (void)mirror_y;
    return ESP_OK;
}

esp_err_t esp_lcd_panel_set_gap(esp_lcd_panel_handle_t panel, int x_gap, int y_gap)
{
    (void)panel;
    (void)x_gap;
    (void)y_gap;
    return ESP_OK;
}

esp_err_t esp_lcd_panel_disp_on_off(esp_lcd_panel_handle_t panel, bool on_off)
{
    (void)panel;
    (void)on_off;
    return ESP_OK;
}

esp_err_t esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t panel, int x_start,
                                    int y_start, int x_end, int y_end,
                                    const void *color_data)
{
    (void)panel;
    const uint16_t *src = (const uint16_t *)color_data;
    if (src == NULL || x_end <= x_start || y_end <= y_start) {
        return ESP_OK;
    }
    const int w = x_end - x_start;
    for (int y = y_start; y < y_end; y++) {
        if (y < 0 || y >= QLCD_H) {
            continue;
        }
        for (int x = x_start; x < x_end; x++) {
            if (x < 0 || x >= QLCD_W) {
                continue;
            }
            s_panel[y][x] = src[(y - y_start) * w + (x - x_start)];
        }
    }
    s_pushes++;
    rgb_push_panel();
    return ESP_OK;
}

/* ---------------------------------------------------------------- key shim
 *
 * Raw ADC ladder levels from main/v2/v2_key.c. KEY_NONE is the idle level the
 * 10k pull-up produces; the real v2_key_poll() debounce, repeat and long-press
 * logic sees these values exactly as it would see the physical switch.
 */
#define KEY_UP     2330
#define KEY_LEFT   2540
#define KEY_RIGHT  3325
#define KEY_DOWN   3820
#define KEY_CENTER 1615
#define KEY_NONE   4095

static int s_adc_unit_storage;
static volatile int s_key_adc = KEY_NONE;
static volatile TickType_t s_key_until;
static volatile bool s_key_active;

void qemu_hal_key_inject(int key_adc, uint32_t hold_ms)
{
    if (key_adc < 0 || key_adc > 4095) {
        key_adc = KEY_NONE;
    }
    if (hold_ms == 0) {
        s_key_adc = KEY_NONE;
        s_key_active = false;
        return;
    }
    s_key_adc = key_adc;
    s_key_until = xTaskGetTickCount() + pdMS_TO_TICKS(hold_ms);
    s_key_active = true;
}

esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *init_config,
                               adc_oneshot_unit_handle_t *ret_unit)
{
    (void)init_config;
    if (ret_unit != NULL) {
        *ret_unit = (adc_oneshot_unit_handle_t)(void *)&s_adc_unit_storage;
    }
    return ESP_OK;
}

esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t handle,
                                     adc_channel_t channel,
                                     const adc_oneshot_chan_cfg_t *config)
{
    (void)handle;
    (void)channel;
    (void)config;
    return ESP_OK;
}

esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t handle, adc_channel_t chan,
                           int *out_raw)
{
    (void)handle;
    (void)chan;
    if (s_key_active &&
        (int32_t)(xTaskGetTickCount() - s_key_until) >= 0) {
        s_key_active = false;
        s_key_adc = KEY_NONE;
    }
    if (out_raw != NULL) {
        *out_raw = s_key_adc;
    }
    return ESP_OK;
}

/* ------------------------------------------------------------ UART1 keys */

static void key_byte(uint8_t c)
{
    int adc = KEY_NONE;
    uint32_t hold_ms = 140;
    switch (c) {
    case 'u': adc = KEY_UP; hold_ms = 140; break;
    case 'd': adc = KEY_DOWN; hold_ms = 140; break;
    case 'l': adc = KEY_LEFT; hold_ms = 140; break;
    case 'r': adc = KEY_RIGHT; hold_ms = 140; break;
    case 'c':
    case ' ':
        adc = KEY_CENTER; hold_ms = 140; break;
    case 'U': adc = KEY_UP; hold_ms = 1100; break;
    case 'D': adc = KEY_DOWN; hold_ms = 1100; break;
    case 'L': adc = KEY_LEFT; hold_ms = 1100; break;
    case 'R': adc = KEY_RIGHT; hold_ms = 1100; break;
    case 'C': adc = KEY_CENTER; hold_ms = 1100; break;
    default:
        return;
    }
    ESP_LOGI(TAG, "key byte '%c' -> adc=%d hold=%lums", (char)c, adc,
             (unsigned long)hold_ms);
    qemu_hal_key_inject(adc, hold_ms);
}

static void key_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "UART1 key input task ready (u/d/l/r/c tap, U/D/L/R/C hold)");
    for (;;) {
        uint8_t c = 0;
        int n = uart_read_bytes(UART_NUM_1, &c, 1, portMAX_DELAY);
        if (n == 1) {
            key_byte(c);
        }
    }
}

esp_err_t qemu_hal_start_key_input(void)
{
    const uart_config_t cfg = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = uart_driver_install(UART_NUM_1, 512, 0, 0, NULL, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "UART1 driver install failed: %d", (int)err);
        return err;
    }
    err = uart_param_config(UART_NUM_1, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "UART1 param config failed: %d", (int)err);
        return err;
    }
    BaseType_t ok = xTaskCreate(key_task, "qemu_key", 3072, NULL, 3, NULL);
    return ok == pdPASS ? ESP_OK : ESP_FAIL;
}
