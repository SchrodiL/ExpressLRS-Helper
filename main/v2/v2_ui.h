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

/* ---- BLE pairing / clear-authorisation prompts (shared with BLE task) ----
 * The BLE task posts a modal confirm screen and polls for the five-way key
 * decision. Both functions are thread-safe and never touch UI state directly.
 * kind: V2_UI_BLE_PROMPT_PAIR (shows code) or V2_UI_BLE_PROMPT_CLEAR (count).
 */
#define V2_UI_BLE_PROMPT_PAIR    1
#define V2_UI_BLE_PROMPT_CLEAR   2
#define V2_UI_BLE_PROMPT_CONFIRM 1
#define V2_UI_BLE_PROMPT_CANCEL  2
bool v2_ui_ble_prompt_show(uint8_t kind, uint32_t session, uint32_t code,
                           uint8_t count);
void v2_ui_ble_prompt_close(uint32_t session);
bool v2_ui_ble_prompt_poll(uint32_t session, uint8_t *decision);

/*
 * Re-resolve the dashboard's name-matched parameters (Rate, Power, Telem, Temp,
 * Dynamic). The device reaches this through the parameter-loaded event; a host
 * that injects a parameter tree directly has no event queue, so it calls this
 * once after the cache is filled. No effect when the cache is empty.
 */
void v2_ui_refresh_dashboard(void);

/* ---- parameter profile slots (shared with the local Profiles pages) ---- */
#define V2_PROFILE_SLOTS 3
#define V2_PROFILE_DEVICE_MAX 23

typedef struct {
    bool occupied;
    uint8_t model;
    uint8_t param_count;
    char device[V2_PROFILE_DEVICE_MAX + 1]; /* NUL-terminated */
} v2_profile_meta_t;

typedef enum {
    V2_PROFILE_SAVE_OK = 0,
    V2_PROFILE_SAVE_NOT_LOADED = 1,
    V2_PROFILE_SAVE_EMPTY = 2,
    V2_PROFILE_SAVE_BAD_SLOT = 3,
    V2_PROFILE_SAVE_STORAGE_ERROR = 4,
} v2_profile_save_status_t;

typedef enum {
    V2_PROFILE_APPLY_IDLE = 0,
    V2_PROFILE_APPLY_RUNNING = 1,
    V2_PROFILE_APPLY_DONE = 2,
    V2_PROFILE_APPLY_FAILED = 3,
} v2_profile_apply_state_t;

typedef enum {
    V2_PROFILE_ERR_NONE = 0,
    V2_PROFILE_ERR_EMPTY = 1,
    V2_PROFILE_ERR_NOT_LOADED = 2,
    V2_PROFILE_ERR_DISCONNECTED = 3,
    V2_PROFILE_ERR_RELOAD_TIMEOUT = 4,
    V2_PROFILE_ERR_APPLY_ERROR = 5,
    V2_PROFILE_ERR_CANCELLED = 6,
    V2_PROFILE_ERR_BUSY = 7,
} v2_profile_apply_error_t;

typedef struct {
    uint8_t state;      /* v2_profile_apply_state_t */
    uint8_t error;      /* v2_profile_apply_error_t */
    uint8_t processed;  /* entries processed so far (0..total) */
    uint8_t total;      /* entries in the slot */
} v2_profile_apply_status_t;

/*
 * BLE-facing profile API. Safe to call from the BLE task: get_meta/save only
 * touch NVS and the thread-safe CRSF snapshots; apply_request/apply_cancel/
 * get_status communicate with the UI task through a spinlock-protected box.
 */
bool v2_ui_profile_get_meta(uint8_t slot, v2_profile_meta_t *out);
uint8_t v2_ui_profile_save(uint8_t slot);
bool v2_ui_profile_apply_request(uint8_t slot);
void v2_ui_profile_apply_cancel(void);
void v2_ui_profile_apply_get_status(v2_profile_apply_status_t *out);
