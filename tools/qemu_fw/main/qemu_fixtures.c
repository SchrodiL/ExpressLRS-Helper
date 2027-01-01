/*
 * QEMU-side fixtures for the real ELRS Helper UI: CRSF driver snapshots, a
 * fake module status / link / telemetry stream that evolves with the FreeRTOS
 * tick, the OTA hotspot stubs and the bridge mode switch.
 *
 * Adapted from tools/sim/host.c (the wasm simulator's fixture half) but clocked
 * by the real FreeRTOS tick of the ESP32-C3 running under QEMU. No UI logic
 * is reimplemented here.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_err.h"

#include "crsf_driver.h"
#include "crsf_params.h"
#include "ota_wifi.h"
#include "v2_bridge.h"

/* ---------------------------------------------------- CRSF fake module */

static crsf_status_t s_status;
static crsf_link_stats_t s_link;
static crsf_monitor_t s_mon;
static crsf_elrs_status_t s_elrs;
static crsf_telemetry_t s_tlm;
static uint8_t s_model_id = 12;

esp_err_t crsf_driver_init(void) { return ESP_OK; }
const crsf_status_t *crsf_driver_get_status(void) { return &s_status; }
void crsf_driver_get_status_snapshot(crsf_status_t *out) { *out = s_status; }
QueueHandle_t crsf_driver_get_event_queue(void) { return NULL; }

/* Deterministic triangle wave 0..amp so fixtures evolve with time, the same
 * way hardware link, channel and telemetry streams change on the desk. */
static int host_tri(uint32_t t, uint32_t period, int amp)
{
    if (period < 2u || amp <= 0) {
        return 0;
    }
    uint32_t ph = t % period;
    const uint32_t half = period / 2u;
    if (ph >= half) {
        ph = period - ph;
    }
    return (int)((ph * (uint32_t)amp) / half);
}

static uint32_t now_ms(void)
{
    return (uint32_t)xTaskGetTickCount();
}

void crsf_driver_get_link_stats_snapshot(crsf_link_stats_t *out)
{
    *out = s_link;
    const uint32_t t = now_ms();
    if (out->valid) {
        out->uplink_rssi1 = (uint8_t)(58 + host_tri(t, 3200u, 7));
        out->uplink_rssi2 = (uint8_t)(55 + host_tri(t + 800u, 3800u, 8));
        out->uplink_lq = (uint8_t)(94 + host_tri(t, 4200u, 6));
        out->downlink_rssi = (uint8_t)(54 + host_tri(t + 300u, 4600u, 8));
        out->downlink_lq = (uint8_t)(96 + host_tri(t + 1100u, 5600u, 4));
        out->uplink_snr = (int8_t)(6 + host_tri(t + 200u, 2600u, 5));
        out->downlink_snr = (int8_t)(5 + host_tri(t + 900u, 3000u, 6));
        out->active_antenna = (uint8_t)((t / 2500u) & 1u);
        out->last_tick = t;
    }
}

void crsf_driver_get_monitor_snapshot(crsf_monitor_t *out)
{
    *out = s_mon;
    const uint32_t t = now_ms();
    out->radio_frames = 1200u + (t * 250u) / 1000u;
    out->module_frames = 2400u + (t * 150u) / 1000u;
    out->total_frames = 1u + out->radio_frames + out->module_frames;
    out->last_radio_tick = t;
    out->last_module_tick = t;
    if (out->channels_valid) {
        for (int i = 0; i < CRSF_CHANNELS_COUNT; i++) {
            const uint32_t period = 2400u + (uint32_t)i * 260u;
            out->channels[i] = (uint16_t)(172u + host_tri(
                t + (uint32_t)i * 310u, period, 1639));
        }
        out->channels_tick = t;
    }
}

void crsf_driver_get_elrs_status_snapshot(crsf_elrs_status_t *out)
{
    *out = s_elrs;
    const uint32_t t = now_ms();
    if (out->valid) {
        out->pkts_good = (uint16_t)(94 + host_tri(t, 4800u, 6));
        out->pkts_bad = (uint8_t)host_tri(t + 1500u, 6000u, 2);
        out->last_tick = t;
    }
}

void crsf_driver_get_telemetry_snapshot(crsf_telemetry_t *out)
{
    if (!out) {
        return;
    }
    *out = s_tlm;
    const uint32_t t = now_ms();
    if (out->battery.valid) {
        out->battery.voltage_dv = (int16_t)(121 + host_tri(t, 7000u, 5));
        out->battery.current_da = (int16_t)(10 + host_tri(t + 400u, 4000u, 8));
        out->battery.capacity_mah = 345u + t / 3600u;
        out->battery.remaining_pct = (uint8_t)(82 + host_tri(t, 12000u, 5));
        out->battery.last_tick = t;
    }
    if (out->cells.valid) {
        out->cells.last_tick = t;
    }
    if (out->gps.valid) {
        out->gps.latitude = 312304000 + (host_tri(t, 8000u, 200) - 100);
        out->gps.longitude = 1214735000 + (host_tri(t + 700u, 9000u, 240) - 120);
        out->gps.groundspeed = (uint16_t)(440 + host_tri(t, 3200u, 30));
        out->gps.heading = (uint16_t)(27000u + (uint32_t)host_tri(t, 9000u, 340) + 340u);
        out->gps.altitude = (uint16_t)(1110 + host_tri(t + 200u, 5000u, 20));
        out->gps.satellites = (uint8_t)(11 + host_tri(t, 6000u, 3));
        out->gps.last_tick = t;
    }
    if (out->gps_time.valid) {
        const uint32_t sec = 10u * 3600u + 30u * 60u + 15u + t / 1000u;
        out->gps_time.hour = (uint8_t)((sec / 3600u) % 24u);
        out->gps_time.minute = (uint8_t)((sec / 60u) % 60u);
        out->gps_time.second = (uint8_t)(sec % 60u);
        out->gps_time.millisecond = (uint16_t)(t % 1000u);
        out->gps_time.last_tick = t;
    }
    if (out->attitude.valid) {
        out->attitude.pitch = (int16_t)(460 + host_tri(t, 3000u, 120));
        out->attitude.roll = (int16_t)(-410 + host_tri(t + 500u, 3600u, 140));
        out->attitude.yaw = (int16_t)((12345 + (t * 60u) / 1000u) % 36000);
        out->attitude.last_tick = t;
    }
    if (out->flight_mode.valid) {
        out->flight_mode.last_tick = t;
    }
}

/* Forwarding-mode bridge link: this prototype has no RMT/UART bridge. */
bool v2_bridge_set_settings_mode(bool enable) { (void)enable; return true; }
bool v2_bridge_ble_config_enter(void) { return false; }
void v2_bridge_ble_config_exit(void) {}
bool v2_bridge_ble_config_active(void) { return false; }
static bool s_ota_claimed;
bool v2_bridge_ota_enter(void) { s_ota_claimed = true; return true; }
void v2_bridge_ota_exit(void) { s_ota_claimed = false; }
bool v2_bridge_ota_active(void) { return s_ota_claimed; }
bool v2_bridge_settings_active(void) { return false; }
esp_err_t v2_bridge_start(void) { return ESP_OK; }

/* The QEMU theme fixtures describe an ExpressLRS module; v2_ui.c reads the
 * family for the TBS-specific labels and page gating. */
crsf_module_family_t crsf_driver_get_module_family(void) { return CRSF_MODULE_FAMILY_ELRS; }
uint8_t crsf_driver_get_model_id(void) { return s_model_id; }
bool crsf_driver_send_model_id(uint8_t m) { s_model_id = m; return true; }
void crsf_driver_set_listen_only(bool e) { (void)e; }
bool crsf_driver_request_elrs_status(void) { return true; }
bool crsf_driver_request_uid(void) { return true; }
bool crsf_driver_set_bind_phrase(const char *p, size_t n) { (void)p; (void)n; return true; }
bool crsf_driver_trigger_param_load(void) { return true; }
bool crsf_driver_param_load_active(void) { return false; }

bool crsf_driver_write_param(uint8_t d, uint8_t f, const uint8_t *v, size_t n)
{
    crsf_param_field_t field;
    if (v != NULL && n > 0 && crsf_params_get_field_snapshot(d, f, &field) &&
        (field.type & 0x7F) == PARAM_FIELD_COMMAND) {
        /* Commands are carried out by the module, not applied locally. Mode
         * commands (ENABLE WIFI / BLE JOYSTICK) report "executing" (2) until
         * cancelled (5); everything else completes immediately. */
        const bool mode_cmd = strstr(field.name, "ENABLE WIFI") != NULL ||
                              strstr(field.name, "BLE JOYSTICK") != NULL;
        const uint8_t status = (mode_cmd && v[0] != 5) ? 2 : 0;
        crsf_params_apply_write(d, f, &status, 1);
    }
    return true;
}

uint32_t crsf_driver_get_current_baudrate(void) { return 3750000; }
uint32_t crsf_driver_get_current_period_ms(void) { return 4; }

/* ------------------------------------------------------- OTA hotspot stub */

static bool s_ota_running;
static int s_ota_pct = -1; /* -1 idle, 0..100 uploading */
static bool s_ota_done;

bool ota_wifi_start(void)
{
    s_ota_running = true;
    s_ota_pct = -1;
    s_ota_done = false;
    return true;
}

void ota_wifi_stop(void)
{
    s_ota_running = false;
    s_ota_pct = -1;
    s_ota_done = false;
}

bool ota_wifi_running(void) { return s_ota_running; }
bool ota_wifi_busy(void) { return s_ota_running && s_ota_pct >= 0; }
bool ota_wifi_done(void) { return s_ota_running && s_ota_done; }
bool ota_wifi_take_failed(void) { return false; }
int ota_wifi_percent(void) { return s_ota_running && s_ota_pct >= 0 ? s_ota_pct : -1; }

/* ------------------------------------------------------------ boot fixture */

void qemu_fixtures_init(void)
{
    memset(&s_status, 0, sizeof(s_status));
    memset(&s_link, 0, sizeof(s_link));
    memset(&s_mon, 0, sizeof(s_mon));
    memset(&s_elrs, 0, sizeof(s_elrs));
    memset(&s_tlm, 0, sizeof(s_tlm));

    s_status.connected = true;
    s_status.device_info_ready = true;
    strcpy(s_status.device_name, "ELRS 2.4GHz TX");
    s_status.fw_major = 3;
    s_status.fw_minor = 5;
    s_status.fw_revision = 0;

    s_link.valid = true;
    s_link.uplink_lq = 100;
    s_link.uplink_rssi1 = 62;
    s_link.uplink_rssi2 = 60;
    s_link.downlink_lq = 100;
    s_link.downlink_rssi = 58;
    s_link.uplink_snr = 9;
    s_link.downlink_snr = 8;
    s_link.active_antenna = 0;
    s_link.rf_mode = 7;
    s_link.tx_power = 4;
    s_link.last_tick = 0;

    s_mon.radio_frames = 1200;
    s_mon.module_frames = 2400;
    s_mon.total_frames = 1;
    s_mon.channels_valid = true;
    for (int i = 0; i < CRSF_CHANNELS_COUNT; i++) {
        s_mon.channels[i] = (uint16_t)(172 + ((i * 277 + 300) % 1640));
    }

    s_elrs.valid = true;
    s_elrs.connected = true;
    s_elrs.pkts_good = 100;

    /* A plausible telemetry stream so the monitor pages show real values. */
    s_tlm.battery.valid = true;
    s_tlm.battery.voltage_dv = 123;
    s_tlm.battery.current_da = 12;
    s_tlm.battery.capacity_mah = 345;
    s_tlm.battery.remaining_pct = 85;
    s_tlm.cells.valid = true;
    s_tlm.cells.cell_count = 4;
    s_tlm.gps.valid = true;
    s_tlm.gps.latitude = 31230400 * 10;   /* 31.23040 deg */
    s_tlm.gps.longitude = 121473500 * 10; /* 121.47350 deg */
    s_tlm.gps.satellites = 12;
    s_tlm.gps.altitude = 1000 + 123;
    s_tlm.gps.groundspeed = 456;
    s_tlm.gps.heading = 27450;
    s_tlm.gps_time.valid = true;
    s_tlm.gps_time.year = 2026;
    s_tlm.gps_time.month = 12;
    s_tlm.gps_time.day = 18;
    s_tlm.gps_time.hour = 10;
    s_tlm.gps_time.minute = 30;
    s_tlm.gps_time.second = 15;
    s_tlm.attitude.valid = true;
    s_tlm.attitude.pitch = 520;
    s_tlm.attitude.roll = -340;
    s_tlm.attitude.yaw = 12345;
    s_tlm.flight_mode.valid = true;
    strcpy(s_tlm.flight_mode.mode, "ANGLE");

    s_ota_running = false;
    s_ota_pct = -1;
    s_ota_done = false;
    s_model_id = 12;
}
