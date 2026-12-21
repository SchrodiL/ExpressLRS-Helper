#pragma once

#include <stdbool.h>
#include <stdint.h>

// Start the UI task (ST7789 240x135, five-way key).
void v2_ui_start(void);

/*
 * Run the UI loop body. Exposed for the wasm simulator in tools/sim, which
 * steps it against a virtual clock: it aborts a step by throwing out of
 * vTaskDelay, then calls this again to resume. Safe to re-enter because the
 * loop state is file-scope in v2_ui.c; the one-time boot setup is guarded.
 * On the device this is the task entry point and is called exactly once.
 */
void v2_ui_task(void *arg);

/* The scene_t ordinal currently on screen (0 = device, 2 = quick).
 * Lets a host mirror the device's page after a key press. */
uint8_t v2_ui_current_scene(void);

/* The quick page id showing right now (0 RF Link .. 5 Backpack). Only
 * meaningful while v2_ui_current_scene() is the quick scene. */
uint8_t v2_ui_current_quick_page(void);

/* The quick page's selected row. Exposed for the simulator's input tests. */
int8_t v2_ui_current_quick_row(void);

/* 1 while a page transition is still revealing the new scene. Exposed so a
 * host can tell a finished dissolve from a running one while the pages animate. */
uint8_t v2_ui_slide_active(void);

/* 1 while the UI is in forwarding/monitor mode, 0 in settings mode. */
uint8_t v2_ui_monitor_mode(void);

/* 1 while the OTA Wi-Fi page is open or its hotspot is still running. */
uint8_t v2_ui_ota_active(void);

/*
 * Free the heap-backed scene background frame (240x135 palette indices,
 * 32.4 KB) until a later paint needs it again. Called by the OTA Wi-Fi module
 * before starting the hotspot, where that memory is needed for WiFi/HTTP.
 * Must be called from the UI task (or while the UI task is blocked).
 */
void v2_ui_release_background(void);

/*
 * Called from the BLE task when BLE enters/exits its own config mode. Safe to
 * call from another task: it only records a pending toast that the UI task
 * shows on its next loop ("BLE CONFIG ON" / "BLE CONFIG OFF").
 */
void v2_ui_ble_config_notify(bool active);

/*
 * Re-resolve the dashboard's name-matched parameters (Rate, Power, Telem, Temp,
 * Dynamic). The device reaches this through the parameter-loaded event; a host
 * that injects a parameter tree directly has no event queue, so it calls this
 * once after the cache is filled. No effect when the cache is empty.
 */
void v2_ui_refresh_dashboard(void);
