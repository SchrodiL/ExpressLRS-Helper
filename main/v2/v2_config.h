#pragma once

// New board (ELRS helper V2): ST7789V 240x135 SPI, 3.3V 5-way key ladder,
// SW3 bypass/master switch.
#include "../user_config.h"

#include "driver/gpio.h"
#include "hal/spi_types.h"
#include "esp_adc/adc_oneshot.h"

// ---- Display: ST7789V 240x135 over 4-wire SPI ----
#define LCD_SPI_HOST          SPI2_HOST
#define LCD_PIN_SCLK          GPIO_NUM_6
#define LCD_PIN_MOSI          GPIO_NUM_5
#define LCD_PIN_CS            GPIO_NUM_10
#define LCD_PIN_DC            GPIO_NUM_4
#define LCD_PIN_RST           GPIO_NUM_1
#define LCD_PIN_BL            GPIO_NUM_3
#define LCD_H_RES             240
#define LCD_V_RES             135
#define LCD_PIXEL_CLOCK_HZ    (40 * 1000 * 1000)
#define LCD_BL_ACTIVE_HIGH    1
// 1.14" 135x240 glass on a 240x320 controller: native offsets are 52/40.
// With swap_xy the draw axes are exchanged, so the gaps swap as well.
#define LCD_SWAP_XY           1
#define LCD_X_GAP             40
#define LCD_Y_GAP             52
#define LCD_MIRROR_X          0
#define LCD_MIRROR_Y          1   // 240x135 landscape: MADCTL = MV|MY (rotation 3)
#define LCD_INVERT_COLOR      1
#define LCD_USE_LITTLE_ENDIAN 1

// ---- Five-way key (SW2) ----
#define V2_KEY_GPIO          GPIO_NUM_2
#define V2_KEY_ADC_CHANNEL   ADC_CHANNEL_2  // GPIO2 / ADC1_CH2
#define V2_KEY_ADC_UNIT      ADC_UNIT_1
// Raw ADC above this is treated as "no key" (idle ~4095). Between the
// centres everything is mapped to the nearest one, no dead zones.
#define V2_KEY_IDLE_ABOVE   3300
#define V2_KEY_DEBOUNCE     3
// 1 = stream the raw ADC on the console at 10 Hz (calibration aid).
#define V2_KEY_LOG_ADC      1
// 1 = start-up wiring probe (drives the pin); hardware debugging only.
#define V2_KEY_PROBE        0
#define V2_KEY_LONG_MS      800
#define V2_KEY_REPEAT_MS    140
#define V2_KEY_REPEAT_DELAY_MS 500

// ---- Device page RF band / antenna overrides ----
// 0 = infer from the module. RF band: 1=2.4G, 2=915M, 3=868M, 4=Dualband.
#define V2_RF_BAND_OVERRIDE   0
// 0 = infer. 1=Single, 2=Ant Div, 3=True Div, 4=Gemini, 5=GemX.
#define V2_ANT_MODE_OVERRIDE  0
// How often to ask the module for its ELRS status (0x2E) in master mode.
#define V2_RX_STATUS_INTERVAL_MS 1000

// ---- Bypass / master switch (SW3, first pole) ----
#define V2_MODE_GPIO         GPIO_NUM_7
#define V2_MODE_BYPASS_LEVEL 0
// PL18 Ultra drives its bay at 416000 baud; bypass mode taps that stream.
#define V2_LISTEN_BAUDRATE   416000

// ---- UI timing ----
#define V2_UI_TICK_MS        5
#define V2_UI_FRAME_MS       33
#define V2_UI_ANIM_FRAME_MS  12   // faster redraw while a transition runs
#define V2_UI_FLOW_FRAME_MS  5    // hatch flow: redraw on every loop tick
#define V2_UI_FLOW_SYNC_MS   500  // full-frame resync while the flow runs
#define V2_UI_HATCH_STEP_MS  32   // one stripe pixel per 32 ms (31 px/s)
#define V2_UI_ANT_STEP_MS    350  // antenna: one arc lit per 350 ms
#define V2_UI_PAD_FLOW_MS    10   // gamepad stick icon push interval
#define V2_UI_SLIDE_MS       200
#define V2_UI_DISSOLVE_STEPS 20
#define V2_UI_SEL_MS         100
#define V2_UI_VAL_MS         120   // option chip slide-in
#define V2_UI_SPLASH_MS      1200
#define V2_UI_HISTORY_LEN    120
#define V2_UI_HISTORY_MS     250
#define V2_UI_STALE_MS       2000

// 1 = dump the whole CRSF parameter tree on every load (debug).
#define V2_UI_DUMP_PARAMS    0

// Helper OTA hotspot: open after this long without an RF module and
// without any key input; the QR page is locked while an upload runs.
#define V2_OTA_IDLE_MS       60000
#define V2_OTA_PROGRESS_MS   250   // full redraw while an upload is running
#define V2_OTA_RESTART_MS    1200  // show "UPDATE OK" before the reboot
