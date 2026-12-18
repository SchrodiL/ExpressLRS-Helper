/*
 * ELRS Helper V2 UI on Espressif QEMU (ESP32-C3, real CPU + FreeRTOS).
 *
 * Boot order mirrors main/v2/v2_main.c and tools/sim/host.c: NVS, fixtures,
 * assets/theme/font, key init, then the real v2_ui_start() which calls the
 * real v2_display_init() and spawns the real v2_ui_task() FreeRTOS task.
 * The panel draw stream is redirected to QEMU's esp_rgb display by qemu_hal.c.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_err.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "v2_assets.h"
#include "v2_font.h"
#include "v2_key.h"
#include "v2_theme.h"
#include "v2_ui.h"

#include "qemu_hal.h"

static const char *TAG = "v2q";

extern void qemu_fixtures_init(void);
extern int load_params_fixture(void);
extern const uint16_t *v2_display_golden_fb(void);

static uint32_t fb_hash(void)
{
    const uint16_t *fb = v2_display_golden_fb();
    uint32_t h = 2166136261u;
    const size_t n = 240u * 135u;
    for (size_t i = 0; i < n; i++) {
        h ^= (uint32_t)(fb[i] & 0xffu);
        h *= 16777619u;
        h ^= (uint32_t)(fb[i] >> 8);
        h *= 16777619u;
    }
    return h;
}

/* Poll the real UI's slide-active flag so the log records how long a page
 * dissolve lasts; with animSpeed=100 V2_UI_SLIDE_MS (200 ms) stays 200 ms,
 * with animSpeed=200 motion_dur() halves it to 100 ms. */
static void anim_monitor_task(void *arg)
{
    (void)arg;
    bool prev = false;
    TickType_t start = 0;
    for (;;) {
        const bool slide = v2_ui_slide_active() != 0;
        if (slide != prev) {
            const TickType_t now = xTaskGetTickCount();
            if (slide) {
                start = now;
                printf("V2Q_ANIM slide=1 t=%lu speed=%u curve=%u\n",
                       (unsigned long)now, (unsigned)v2_theme_anim_speed(),
                       (unsigned)v2_theme_anim_curve());
            } else {
                printf("V2Q_ANIM slide=0 t=%lu dur_ms=%lu speed=%u curve=%u\n",
                       (unsigned long)now,
                       (unsigned long)((now - start) * portTICK_PERIOD_MS),
                       (unsigned)v2_theme_anim_speed(),
                       (unsigned)v2_theme_anim_curve());
            }
            fflush(stdout);
            prev = slide;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void app_main(void)
{
    /* Espressif QEMU 9.0.0 (esp-develop-9.0.0-20240606) can leave the first
     * SYSTIMER target0 alarm pending without delivering it to the CPU when the
     * interrupt matrix mapping is programmed after the level rose (the 2024
     * intmatrix model only re-evaluates on mapping writes in later versions).
     * Because raw_st stays set, no further 0->1 edge is generated and the
     * FreeRTOS tick sleeps forever. Clearing the pending target0 bit makes the
     * periodic alarm (1 ms, CONFIG_FREERTOS_HZ=1000) assert a fresh edge, after
     * which the real SysTickIsrHandler takes over normally. */
    *(volatile uint32_t *)0x6002306cu = 1u;

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    /* UART1 is wired to the second QEMU -serial chardev and feeds the key
     * ladder; failure here is non-fatal, the UI still runs unattended. */
    if (qemu_hal_start_key_input() != ESP_OK) {
        ESP_LOGW(TAG, "UART1 key input unavailable; running without keys");
    }

    qemu_fixtures_init();

    /* run.ps1 bakes a real ELRA theme container into the assets partition by
     * default; without that patch the real loader fails gracefully and the
     * built-in theme/font stay installed, like a production board flashed
     * without an assets container. */
    const bool assets_ok = v2_assets_init();
    if (!assets_ok) {
        ESP_LOGW(TAG, "assets partition missing or invalid; using built-in look");
    } else {
        ESP_LOGI(TAG, "assets container loaded: %lu bytes",
                 (unsigned long)v2_assets_used_bytes());
    }
    v2_theme_init();
    if (v2_theme_font_index() != 0xFF) {
        if (!v2_font_set_active(v2_theme_font_index())) {
            ESP_LOGW(TAG, "theme font %u rejected; using built-in",
                     (unsigned)v2_theme_font_index());
        }
    }

    /* v2_main.c initialises the key ADC before starting the UI. */
    ESP_ERROR_CHECK(v2_key_init());

    v2_ui_start(); /* real v2_display_init() + real v2_ui_task() FreeRTOS task */
    xTaskCreate(anim_monitor_task, "v2q_anim", 2560, NULL, 1, NULL);

    /* Same order as tools/sim/host.c sim_boot(): the UI zeroes its state in
     * v2_ui_start(), so the parameter fixture is loaded afterwards and the
     * dashboard refresh mirrors the device's parameter-loaded event. */
    int params = load_params_fixture();
    v2_ui_refresh_dashboard();

    printf("V2Q_UI_READY params=%d assets=%d theme_ready=%d font_index=%u "
           "ui_style=%u anim_speed=%u anim_curve=%u "
           "bg=0x%04x panel=0x%04x accent=0x%04x alert=0x%04x "
           "text=0x%04x text_dim=0x%04x rgb_version=0x%08lx\n",
           params, assets_ok ? 1 : 0, v2_theme_ready() ? 1 : 0,
           (unsigned)v2_theme_font_index(), (unsigned)v2_theme_ui_style(),
           (unsigned)v2_theme_anim_speed(), (unsigned)v2_theme_anim_curve(),
           (unsigned)v2_theme_color_bg(), (unsigned)v2_theme_color_panel(),
           (unsigned)v2_theme_color_accent(), (unsigned)v2_theme_color_alert(),
           (unsigned)v2_theme_color_text(), (unsigned)v2_theme_color_text_dim(),
           (unsigned long)qemu_hal_rgb_version());
    fflush(stdout);
    ESP_LOGI(TAG, "UI started: params=%d assets=%d theme_ready=%d style=%u speed=%u curve=%u",
             params, assets_ok ? 1 : 0, (int)v2_theme_ready(),
             (unsigned)v2_theme_ui_style(), (unsigned)v2_theme_anim_speed(),
             (unsigned)v2_theme_anim_curve());

    uint32_t last_hash = 0;
    uint32_t ticks = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        uint32_t h = fb_hash();
        uint32_t pushes = qemu_hal_panel_pushes();
        uint32_t rgb = qemu_hal_rgb_triggers();
        printf("V2Q_TICK t=%lu scene=%u quick=%u row=%d slide=%u monitor=%u "
               "style=%u speed=%u curve=%u "
               "pushes=%lu rgb=%lu fbhash=%08lx%s\n",
               (unsigned long)(++ticks), (unsigned)v2_ui_current_scene(),
               (unsigned)v2_ui_current_quick_page(),
               (int)v2_ui_current_quick_row(), (unsigned)v2_ui_slide_active(),
               (unsigned)v2_ui_monitor_mode(), (unsigned)v2_theme_ui_style(),
               (unsigned)v2_theme_anim_speed(), (unsigned)v2_theme_anim_curve(),
               (unsigned long)pushes, (unsigned long)rgb, (unsigned long)h,
               (last_hash != 0 && h != last_hash) ? " changed=1" : "");
        fflush(stdout);
        last_hash = h;
    }
}
