#include "ble_app.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"

#include "nvs.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_hs_mbuf.h"
#include "host/ble_att.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "ble_protocol.h"
#include "crsf_driver.h"
#include "crsf_params.h"
#include "user_config.h"
#include "v2_bridge.h"
#include "v2_theme.h"
#include "v2_ui.h"

static const char *TAG = "ble_app";

#define BLE_DEVICE_NAME_BASE "ELRS-Helper"
#define BLE_NVS_NAMESPACE_CFG "ble_cfg"
#define BLE_NVS_KEY_NAME "name"

/* Helper firmware version reported in PONG. */
#define BLE_HELPER_FW_MAJOR 1
#define BLE_HELPER_FW_MINOR 0
#define BLE_HELPER_FW_PATCH 0

#define BLE_CONFIG_INACTIVITY_MS 60000u
#define BLE_TELEMETRY_PERIOD_MS 200u
#define BLE_PARAM_LOAD_RETRY_MS 250u
#define BLE_MODEL_ID_REFRESH_DELAY_MS 250u
#define BLE_ELRS_STATUS_PERIOD_MS 1000u
#define BLE_LINK_STALE_MS 2000u
#define BLE_TELEMETRY_STALE_MS 2000u
#define BLE_ELRS_STALE_MS 3000u

#define BLE_APP_TASK_STACK 5120
#define BLE_APP_TASK_PRIO 5

#define BLE_CMD_RING_LEN 32 /* one full 512-byte frame at 16-byte chunks */
#define BLE_EVT_RING_LEN 16
#define BLE_NOTIFY_RESPONSE_WAIT_MS 500u
#define BLE_NOTIFY_TELEMETRY_WAIT_MS 20u
/* After a write, silently re-read the module's whole parameter tree so value
 * echoes, option lists and hidden/visible flags (ELRS visibility depends on
 * other fields) are refreshed; the revision bump tells the app to refetch. */
#define BLE_PARAM_REFRESH_DELAY_MS 800u

#define BLE_PAIR_TIMEOUT_MS 30000u
#define BLE_AUTH_NVS_NAMESPACE "ble_auth"
#define BLE_AUTH_NVS_KEY "peers"
#define BLE_AUTH_STORE_MAGIC 0x41555448u

/* The BLE wire enums mirror v2_ui.h's profile state/error numbering. */
_Static_assert((int)V2_PROFILE_APPLY_IDLE == (int)BLE_PROFILE_STATE_IDLE &&
               (int)V2_PROFILE_APPLY_RUNNING == (int)BLE_PROFILE_STATE_RUNNING &&
               (int)V2_PROFILE_APPLY_DONE == (int)BLE_PROFILE_STATE_DONE &&
               (int)V2_PROFILE_APPLY_FAILED == (int)BLE_PROFILE_STATE_FAILED,
               "profile apply state enums must match");
_Static_assert((int)V2_PROFILE_ERR_NONE == (int)BLE_PROFILE_ERR_NONE &&
               (int)V2_PROFILE_ERR_EMPTY == (int)BLE_PROFILE_ERR_EMPTY &&
               (int)V2_PROFILE_ERR_NOT_LOADED == (int)BLE_PROFILE_ERR_NOT_LOADED &&
               (int)V2_PROFILE_ERR_DISCONNECTED == (int)BLE_PROFILE_ERR_DISCONNECTED &&
               (int)V2_PROFILE_ERR_RELOAD_TIMEOUT == (int)BLE_PROFILE_ERR_RELOAD_TIMEOUT &&
               (int)V2_PROFILE_ERR_APPLY_ERROR == (int)BLE_PROFILE_ERR_APPLY_ERROR &&
               (int)V2_PROFILE_ERR_CANCELLED == (int)BLE_PROFILE_ERR_CANCELLED &&
               (int)V2_PROFILE_ERR_BUSY == (int)BLE_PROFILE_ERR_BUSY,
               "profile apply error enums must match");

/* ------------------------------------------------------------------------- */
/* GATT layout                                                               */
/* ------------------------------------------------------------------------- */

/* Canonical UUIDs (docs/ble-protocol.md); NimBLE stores them little-endian. */
static const ble_uuid128_t s_svc_uuid = BLE_UUID128_INIT(
    0x6f, 0x5e, 0x4d, 0x3c, 0x2b, 0x1a, 0x3e, 0x9d,
    0x7a, 0x4b, 0x2f, 0x6c, 0x01, 0x00, 0xa5, 0xe1);

static const ble_uuid128_t s_tlm_uuid = BLE_UUID128_INIT(
    0x6f, 0x5e, 0x4d, 0x3c, 0x2b, 0x1a, 0x3e, 0x9d,
    0x7a, 0x4b, 0x2f, 0x6c, 0x02, 0x00, 0xa5, 0xe1);

static const ble_uuid128_t s_cmd_uuid = BLE_UUID128_INIT(
    0x6f, 0x5e, 0x4d, 0x3c, 0x2b, 0x1a, 0x3e, 0x9d,
    0x7a, 0x4b, 0x2f, 0x6c, 0x03, 0x00, 0xa5, 0xe1);

static const ble_uuid128_t s_resp_uuid = BLE_UUID128_INIT(
    0x6f, 0x5e, 0x4d, 0x3c, 0x2b, 0x1a, 0x3e, 0x9d,
    0x7a, 0x4b, 0x2f, 0x6c, 0x04, 0x00, 0xa5, 0xe1);

static uint16_t s_cmd_val_handle;
static uint16_t s_resp_val_handle;
static uint16_t s_tlm_val_handle;

/* ------------------------------------------------------------------------- */
/* Host-callback -> BLE task queues                                          */
/* ------------------------------------------------------------------------- */

typedef struct {
    uint8_t len;
    uint8_t data[BLE_CHUNK_MAX_LEN_LARGE];
} ble_cmd_chunk_t;

typedef enum {
    BLE_EVT_CONNECT = 1,
    BLE_EVT_DISCONNECT,
    BLE_EVT_SUBSCRIBE,
    BLE_EVT_ADV_RESTART,
    BLE_EVT_RESET,
} ble_evt_type_t;

typedef struct {
    uint8_t type;
    uint16_t conn_handle;
    uint16_t attr_handle;
    uint8_t value;
} ble_evt_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static ble_cmd_chunk_t s_cmd_ring[BLE_CMD_RING_LEN];
static uint8_t s_cmd_head;
static uint8_t s_cmd_tail;
static uint8_t s_cmd_count;
static uint32_t s_cmd_drops;
static ble_evt_t s_evt_ring[BLE_EVT_RING_LEN];
static uint8_t s_evt_head;
static uint8_t s_evt_tail;
static uint8_t s_evt_count;

static TaskHandle_t s_ble_task;
static bool s_started;
/* ble_app_stop(): quiesce the app task before stopping NimBLE; the task
 * acknowledges from the top of its loop, after any in-flight operation. */
static volatile bool s_pause_req;
static volatile bool s_paused_ack;
static volatile bool s_synced;
static uint8_t s_own_addr_type;

/* ------------------------------------------------------------------------- */
/* Protocol/session state (owned by ble_app_task)                            */
/* ------------------------------------------------------------------------- */

static bool s_connected;
static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
/* Chunk data bytes used for responses/telemetry; raised from 16 to at most
 * BLE_CHUNK_DATA_MAX_LARGE when the phone negotiates it via a PING payload. */
static uint8_t s_chunk_data_max = BLE_CHUNK_DATA_MAX;
static bool s_authenticated;
static bool s_has_token;
static uint8_t s_current_token[BLE_PAIR_TOKEN_LEN];
/* Module BLE name: defaults to "ELRS-Helper-1234" (random persistent suffix)
 * and can be renamed from the app's connection-management page. */
static char s_ble_name[BLE_BLE_NAME_MAX + 1];
/* Persistent authorised-phone tokens and optional client labels, loaded at
 * boot and saved on change. */
typedef struct {
    uint32_t magic;
    uint8_t count;
    uint8_t reserved[3];
    uint8_t tokens[BLE_AUTH_MAX_PEERS][BLE_PAIR_TOKEN_LEN];
    uint8_t names[BLE_AUTH_MAX_PEERS][BLE_CLIENT_NAME_MAX];
} ble_auth_store_t;
_Static_assert(sizeof(ble_auth_store_t) ==
                   4u + 4u + BLE_AUTH_MAX_PEERS * (BLE_PAIR_TOKEN_LEN + BLE_CLIENT_NAME_MAX),
               "auth store layout must match NVS blob");
static uint8_t s_auth_tokens[BLE_AUTH_MAX_PEERS][BLE_PAIR_TOKEN_LEN];
static uint8_t s_auth_names[BLE_AUTH_MAX_PEERS][BLE_CLIENT_NAME_MAX];
static uint8_t s_auth_count;
/* Pairing / clear session state. s_pair_kind is 0 when no module prompt is
 * waiting for a decision; a completed result stays visible to PAIR_STATE
 * until the next request or disconnect. */
static uint8_t s_pair_kind;
static uint8_t s_pair_state;
static uint32_t s_pair_session;
static uint32_t s_pair_code;
static bool s_pair_app_confirmed;
static bool s_pair_module_confirmed;
static bool s_pair_token_valid;
static uint8_t s_pair_token[BLE_PAIR_TOKEN_LEN];
static uint8_t s_pair_client_name[BLE_CLIENT_NAME_MAX];
static uint8_t s_pair_client_name_len;
static TickType_t s_pair_deadline;
static bool s_config_owned;
static bool s_resp_subscribed;
static bool s_tlm_subscribed;
static TickType_t s_last_ctrl_tick;
static TickType_t s_next_telemetry_tick;
static bool s_telemetry_now;
static TickType_t s_next_load_tick;
static TickType_t s_next_status_tick;
static TickType_t s_param_refresh_due;
/* True after APPLY_PROFILE was accepted; ble_periodic watches the UI task's
 * apply state and schedules one final parameter-tree refresh on completion. */
static bool s_profile_apply_watched;
/* Command reassembler is for phone -> firmware. Response and telemetry carry
 * their own ble_msg_id_t counters (separate chunk streams); the matching RX
 * reassemblers live on the phone side. */
static ble_reassembler_t s_cmd_reasm;
static ble_msg_id_t s_resp_msg_id;
static ble_msg_id_t s_tlm_msg_id;

/* ------------------------------------------------------------------------- */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------- */

static uint32_t ble_uptime_ms(void)
{
    return (uint32_t)((uint64_t)xTaskGetTickCount() * (uint64_t)portTICK_PERIOD_MS);
}

static bool ble_tick_fresh(TickType_t now, TickType_t last, uint32_t max_age_ms)
{
    return (TickType_t)(now - last) < pdMS_TO_TICKS(max_age_ms);
}

static bool ble_tick_due(TickType_t now, TickType_t due)
{
    return (int32_t)(now - due) >= 0;
}

static void ble_copy_str(char *dst, size_t dst_cap, const char *src, size_t max_len)
{
    if (!dst || dst_cap == 0) {
        return;
    }
    size_t n = 0;
    if (src) {
        while (n < max_len && n + 1 < dst_cap && src[n] != '\0') {
            n++;
        }
        if (n > 0) {
            memcpy(dst, src, n);
        }
    }
    dst[n] = '\0';
}

static void ble_notify_task(void)
{
    TaskHandle_t task = s_ble_task;
    if (task) {
        (void)xTaskNotifyGive(task);
    }
}

/* ------------------------------------------------------------------------- */
/* Queues (short critical sections; never block in NimBLE callbacks)         */
/* ------------------------------------------------------------------------- */

static bool ble_evt_push(uint8_t type, uint16_t conn_handle,
                         uint16_t attr_handle, uint8_t value)
{
    bool pushed = false;
    portENTER_CRITICAL(&s_lock);
    if (s_evt_count < BLE_EVT_RING_LEN) {
        ble_evt_t *ev = &s_evt_ring[s_evt_tail];
        ev->type = type;
        ev->conn_handle = conn_handle;
        ev->attr_handle = attr_handle;
        ev->value = value;
        s_evt_tail = (uint8_t)((s_evt_tail + 1u) % BLE_EVT_RING_LEN);
        s_evt_count++;
        pushed = true;
    }
    portEXIT_CRITICAL(&s_lock);
    if (pushed) {
        ble_notify_task();
    }
    return pushed;
}

static bool ble_evt_pop(ble_evt_t *out)
{
    bool have = false;
    portENTER_CRITICAL(&s_lock);
    if (s_evt_count > 0) {
        *out = s_evt_ring[s_evt_head];
        s_evt_head = (uint8_t)((s_evt_head + 1u) % BLE_EVT_RING_LEN);
        s_evt_count--;
        have = true;
    }
    portEXIT_CRITICAL(&s_lock);
    return have;
}

static bool ble_cmd_pop(ble_cmd_chunk_t *out)
{
    bool have = false;
    portENTER_CRITICAL(&s_lock);
    if (s_cmd_count > 0) {
        *out = s_cmd_ring[s_cmd_head];
        s_cmd_head = (uint8_t)((s_cmd_head + 1u) % BLE_CMD_RING_LEN);
        s_cmd_count--;
        have = true;
    }
    portEXIT_CRITICAL(&s_lock);
    return have;
}

static void ble_cmd_clear(void)
{
    portENTER_CRITICAL(&s_lock);
    s_cmd_head = 0;
    s_cmd_tail = 0;
    s_cmd_count = 0;
    portEXIT_CRITICAL(&s_lock);
}

/* ------------------------------------------------------------------------- */
/* NimBLE callbacks                                                          */
/* ------------------------------------------------------------------------- */

static int ble_gatt_access_cb(uint16_t conn_handle, uint16_t attr_handle,
                              struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)arg;
    if (!ctxt || ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR ||
        attr_handle != s_cmd_val_handle) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    const uint16_t om_len = (uint16_t)OS_MBUF_PKTLEN(ctxt->om);
    if (om_len == 0 || om_len > BLE_CHUNK_MAX_LEN_LARGE) {
        /* Not a chunk-sized ATT write (4..132 bytes): ignore it. */
        return 0;
    }

    ble_cmd_chunk_t chunk;
    uint16_t copied = 0;
    const int rc = ble_hs_mbuf_to_flat(ctxt->om, chunk.data,
                                       (uint16_t)sizeof(chunk.data), &copied);
    if (rc != 0 || copied != om_len) {
        return 0;
    }
    chunk.len = (uint8_t)copied;

    bool queued = false;
    portENTER_CRITICAL(&s_lock);
    if (s_cmd_count < BLE_CMD_RING_LEN) {
        s_cmd_ring[s_cmd_tail] = chunk;
        s_cmd_tail = (uint8_t)((s_cmd_tail + 1u) % BLE_CMD_RING_LEN);
        s_cmd_count++;
        queued = true;
    } else {
        s_cmd_drops++;
    }
    portEXIT_CRITICAL(&s_lock);
    if (queued) {
        ble_notify_task();
    }
    return 0;
}

static int ble_gap_event_cb(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    if (!event) {
        return 0;
    }
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            (void)ble_evt_push(BLE_EVT_CONNECT, event->connect.conn_handle, 0, 0);
        } else {
            (void)ble_evt_push(BLE_EVT_ADV_RESTART, 0, 0, 0);
        }
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        (void)ble_evt_push(BLE_EVT_DISCONNECT, event->disconnect.conn.conn_handle, 0, 0);
        return 0;
    case BLE_GAP_EVENT_SUBSCRIBE:
        (void)ble_evt_push(BLE_EVT_SUBSCRIBE, event->subscribe.conn_handle,
                           event->subscribe.attr_handle,
                           (uint8_t)(event->subscribe.cur_notify ? 1 : 0));
        return 0;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        (void)ble_evt_push(BLE_EVT_ADV_RESTART, 0, 0, 0);
        return 0;
    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "MTU updated: %u", (unsigned)event->mtu.value);
        return 0;
    default:
        return 0;
    }
}

static void ble_on_reset(int reason)
{
    s_synced = false;
    ESP_LOGW(TAG, "NimBLE host reset: %d", reason);
    (void)ble_evt_push(BLE_EVT_RESET, 0, 0, 0);
}

static void ble_on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc != 0) {
        ESP_LOGE(TAG, "ensure_addr failed: %d", rc);
        return;
    }
    rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "infer_auto failed: %d", rc);
        return;
    }
    s_synced = true;
    (void)ble_evt_push(BLE_EVT_ADV_RESTART, 0, 0, 0);
    ESP_LOGI(TAG, "NimBLE host synced");
}

static void ble_host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

/* ------------------------------------------------------------------------- */
/* Outgoing notifications                                                    */
/* ------------------------------------------------------------------------- */

static bool ble_name_bytes_valid(const uint8_t *name, size_t len, bool allow_empty)
{
    if (!name || len > BLE_BLE_NAME_MAX || (!allow_empty && len == 0)) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (name[i] < 0x20u || name[i] == 0x7Fu) {
            return false;
        }
    }
    return true;
}

static bool ble_name_store_save(const char *name)
{
    nvs_handle_t h;
    if (nvs_open(BLE_NVS_NAMESPACE_CFG, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "ble name storage open failed");
        return false;
    }
    esp_err_t err = nvs_set_str(h, BLE_NVS_KEY_NAME, name);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ble name storage save failed: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

static void ble_name_store_load_or_init(void)
{
    memset(s_ble_name, 0, sizeof(s_ble_name));
    nvs_handle_t h;
    if (nvs_open(BLE_NVS_NAMESPACE_CFG, NVS_READONLY, &h) == ESP_OK) {
        char tmp[BLE_BLE_NAME_MAX + 1] = {0};
        size_t len = sizeof(tmp);
        const esp_err_t err = nvs_get_str(h, BLE_NVS_KEY_NAME, tmp, &len);
        nvs_close(h);
        const size_t slen = strnlen(tmp, sizeof(tmp));
        if (err == ESP_OK && slen <= BLE_BLE_NAME_MAX &&
            ble_name_bytes_valid((const uint8_t *)tmp, slen, false)) {
            memcpy(s_ble_name, tmp, slen);
            s_ble_name[slen] = '\0';
            return;
        }
    }
    const unsigned suffix = (unsigned)(esp_random() % 10000u);
    snprintf(s_ble_name, sizeof(s_ble_name), BLE_DEVICE_NAME_BASE "-%04u", suffix);
    (void)ble_name_store_save(s_ble_name);
}

static void ble_start_advertising(void)
{
    if (!s_synced || s_connected) {
        return;
    }
    struct ble_hs_adv_fields fields;
    memset(&fields, 0, sizeof(fields));
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (const uint8_t *)s_ble_name;
    fields.name_len = (uint8_t)strlen(s_ble_name);
    fields.name_is_complete = 1;

    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "adv fields failed: %d", rc);
        return;
    }
    /* Main advertisement carries the name (fits the 31-byte payload); the scan
     * response carries the 128-bit service UUID for UUID-filtered scanners. */
    struct ble_hs_adv_fields rsp;
    memset(&rsp, 0, sizeof(rsp));
    rsp.uuids128 = &s_svc_uuid;
    rsp.num_uuids128 = 1;
    rsp.uuids128_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&rsp);
    if (rc != 0) {
        ESP_LOGW(TAG, "adv scan response failed: %d", rc);
    }
    struct ble_gap_adv_params params;
    memset(&params, 0, sizeof(params));
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER,
                           &params, ble_gap_event_cb, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "adv start failed: %d", rc);
    }
}

static bool ble_notify_chunk(uint16_t val_handle, const uint8_t *data,
                             size_t len, uint32_t wait_ms)
{
    if (!s_connected || s_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
        return false;
    }
    /*
     * GATT notifications allocate an MSYS mbuf; only
     * CONFIG_BT_NIMBLE_MSYS_1_BLOCK_COUNT of them exist and a telemetry frame
     * alone uses 9 chunks. Responses wait longer for a free buffer so a
     * telemetry burst cannot silently drop an AUTH/STATUS reply, while
     * telemetry gives up quickly and backs off when the link is congested.
     */
    const uint32_t attempts = wait_ms / 2u + 1u;
    int last_rc = 0;
    for (uint32_t attempt = 0; attempt < attempts; attempt++) {
        if (!s_connected || s_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
            return false;
        }
        struct os_mbuf *om = ble_hs_mbuf_from_flat(data, (uint16_t)len);
        if (om == NULL) {
            last_rc = BLE_HS_ENOMEM;
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }
        /* ble_gatts_notify_custom consumes the mbuf regardless of the
         * outcome, so a transient failure needs a fresh mbuf for the retry. */
        const int rc = ble_gatts_notify_custom(s_conn_handle, val_handle, om);
        if (rc == 0) {
            return true;
        }
        last_rc = rc;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    ESP_LOGW(TAG, "notify failed after %u attempts: %d",
             (unsigned)attempts, last_rc);
    return false;
}

static bool ble_send_frame_chunked(uint16_t val_handle, ble_msg_id_t *ids,
                                   const uint8_t *frame, size_t frame_len,
                                   bool subscribed, uint32_t wait_ms)
{
    if (!subscribed || !s_connected || frame_len == 0 ||
        frame_len > BLE_PROTO_MAX_FRAME) {
        return false;
    }
    const size_t chunk_max = s_chunk_data_max;
    const uint8_t count = (uint8_t)ble_chunk_count_for_frame_ex(frame_len, chunk_max);
    if (count == 0) {
        return false;
    }
    const uint8_t msg_id = ble_msg_id_next(ids);
    for (uint8_t i = 0; i < count; i++) {
        const size_t off = (size_t)i * chunk_max;
        size_t dl = frame_len - off;
        if (dl > chunk_max) {
            dl = chunk_max;
        }
        uint8_t chunk[BLE_CHUNK_MAX_LEN_LARGE];
        const size_t clen = ble_chunk_encode(msg_id, i, count, frame + off, dl,
                                             chunk, sizeof(chunk));
        if (clen == 0) {
            return false;
        }
        if (!ble_notify_chunk(val_handle, chunk, clen, wait_ms)) {
            return false; /* phone drops the partial frame on the next msg_id */
        }
    }
    return true;
}

static void ble_send_response(uint8_t opcode, uint8_t seq,
                              const uint8_t *payload, size_t payload_len)
{
    uint8_t frame[BLE_PROTO_MAX_FRAME];
    const size_t flen = ble_frame_encode(opcode, seq, payload, payload_len,
                                         frame, sizeof(frame));
    if (flen == 0) {
        return;
    }
    ble_send_frame_chunked(s_resp_val_handle, &s_resp_msg_id, frame, flen,
                           s_resp_subscribed, BLE_NOTIFY_RESPONSE_WAIT_MS);
}

static void ble_send_u8_response(uint8_t opcode, uint8_t seq, uint8_t status)
{
    const uint8_t payload[1] = { status };
    ble_send_response(opcode, seq, payload, sizeof(payload));
}

/* ------------------------------------------------------------------------- */
/* Session / config ownership                                                */
/* ------------------------------------------------------------------------- */

static void ble_exit_config(bool notify_ui)
{
    const bool was_owned = s_config_owned;
    s_config_owned = false;
    s_param_refresh_due = 0;
    if (was_owned) {
        s_telemetry_now = true;
        s_next_telemetry_tick = xTaskGetTickCount();
    }
    if (was_owned) {
        /* Abort an in-flight BLE profile apply; the UI task exits the apply
         * state machine on its next poll tick (or immediately if the local UI
         * enters settings first). */
        s_profile_apply_watched = false;
        v2_ui_profile_apply_cancel();
        v2_bridge_ble_config_exit();
        if (notify_ui) {
            v2_ui_ble_config_notify(false);
        }
        ESP_LOGI(TAG, "BLE config mode OFF");
    }
}

/* ------------------------------------------------------------------------- */
/* Pairing / authorised phone tokens                                         */
/* ------------------------------------------------------------------------- */

static void ble_auth_store_load(void)
{
    memset(s_auth_tokens, 0, sizeof(s_auth_tokens));
    memset(s_auth_names, 0, sizeof(s_auth_names));
    s_auth_count = 0;
    nvs_handle_t h;
    if (nvs_open(BLE_AUTH_NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    uint8_t raw[sizeof(ble_auth_store_t)];
    memset(raw, 0, sizeof(raw));
    size_t len = sizeof(raw);
    const esp_err_t err = nvs_get_blob(h, BLE_AUTH_NVS_KEY, raw, &len);
    nvs_close(h);
    if (err != ESP_OK) {
        return;
    }
    if (len == sizeof(ble_auth_store_t)) {
        ble_auth_store_t st;
        memcpy(&st, raw, sizeof(st));
        if (st.magic == BLE_AUTH_STORE_MAGIC && st.count <= BLE_AUTH_MAX_PEERS) {
            s_auth_count = st.count;
            memcpy(s_auth_tokens, st.tokens, sizeof(s_auth_tokens));
            memcpy(s_auth_names, st.names, sizeof(s_auth_names));
            ESP_LOGI(TAG, "loaded %u authorised phone(s)", (unsigned)s_auth_count);
        }
    }
}

static bool ble_auth_store_save(void)
{
    ble_auth_store_t st;
    memset(&st, 0, sizeof(st));
    st.magic = BLE_AUTH_STORE_MAGIC;
    st.count = s_auth_count;
    memcpy(st.tokens, s_auth_tokens, sizeof(st.tokens));
    memcpy(st.names, s_auth_names, sizeof(st.names));
    nvs_handle_t h;
    if (nvs_open(BLE_AUTH_NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "auth storage open failed");
        return false;
    }
    esp_err_t err = nvs_set_blob(h, BLE_AUTH_NVS_KEY, &st, sizeof(st));
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "auth storage save failed: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

static bool ble_token_equal(const uint8_t *a, const uint8_t *b)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < BLE_PAIR_TOKEN_LEN; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0;
}

static bool ble_auth_find_token(const uint8_t *token)
{
    for (uint8_t i = 0; i < s_auth_count; i++) {
        if (ble_token_equal(s_auth_tokens[i], token)) {
            return true;
        }
    }
    return false;
}

static void ble_auth_remove_index(uint8_t idx)
{
    if (idx >= s_auth_count) {
        return;
    }
    for (uint8_t j = (uint8_t)(idx + 1u); j < s_auth_count; j++) {
        memcpy(s_auth_tokens[j - 1u], s_auth_tokens[j],
               BLE_PAIR_TOKEN_LEN);
        memcpy(s_auth_names[j - 1u], s_auth_names[j],
               BLE_CLIENT_NAME_MAX);
    }
    s_auth_count--;
    memset(s_auth_tokens[s_auth_count], 0, BLE_PAIR_TOKEN_LEN);
    memset(s_auth_names[s_auth_count], 0, BLE_CLIENT_NAME_MAX);
    (void)ble_auth_store_save();
}

static void ble_auth_remove_token(const uint8_t *token)
{
    for (uint8_t i = 0; i < s_auth_count; i++) {
        if (ble_token_equal(s_auth_tokens[i], token)) {
            ble_auth_remove_index(i);
            return;
        }
    }
}

static uint32_t ble_pair_new_session(void)
{
    uint32_t s;
    do {
        s = esp_random();
    } while (s == 0);
    return s;
}

static void ble_pair_make_token(uint8_t out[BLE_PAIR_TOKEN_LEN])
{
    for (;;) {
        esp_fill_random(out, BLE_PAIR_TOKEN_LEN);
        uint8_t any = 0;
        for (size_t i = 0; i < BLE_PAIR_TOKEN_LEN; i++) {
            any |= out[i];
        }
        if (any != 0) {
            return;
        }
    }
}

static void ble_pair_reset_state(void)
{
    s_pair_kind = 0;
    s_pair_state = BLE_PAIR_STATE_IDLE;
    s_pair_session = 0;
    s_pair_code = 0;
    s_pair_app_confirmed = false;
    s_pair_module_confirmed = false;
    s_pair_token_valid = false;
    memset(s_pair_token, 0, sizeof(s_pair_token));
    memset(s_pair_client_name, 0, sizeof(s_pair_client_name));
    s_pair_client_name_len = 0;
    s_pair_deadline = 0;
}

static void ble_pair_abort(uint8_t state, bool close_ui)
{
    if (close_ui && s_pair_kind != 0) {
        v2_ui_ble_prompt_close(s_pair_session);
    }
    s_pair_kind = 0;
    s_pair_state = state;
    s_pair_code = 0;
    s_pair_app_confirmed = false;
    s_pair_module_confirmed = false;
    s_pair_token_valid = false;
    memset(s_pair_token, 0, sizeof(s_pair_token));
    memset(s_pair_client_name, 0, sizeof(s_pair_client_name));
    s_pair_client_name_len = 0;
    s_pair_deadline = 0;
}

static void ble_pair_fill_state(ble_pair_payload_t *p, uint8_t status)
{
    memset(p, 0, sizeof(*p));
    p->status = status;
    p->state = s_pair_state;
    p->authorized_count = s_auth_count;
    p->session = s_pair_session;
    p->code = s_pair_code;
    uint8_t flags = 0;
    if (s_authenticated) {
        flags |= BLE_PAIR_FLAG_AUTHORIZED;
    }
    if (s_pair_app_confirmed) {
        flags |= BLE_PAIR_FLAG_APP_CONFIRMED;
    }
    if (s_pair_module_confirmed) {
        flags |= BLE_PAIR_FLAG_MODULE_CONFIRMED;
    }
    if (s_pair_token_valid) {
        flags |= BLE_PAIR_FLAG_TOKEN_VALID;
        memcpy(p->token, s_pair_token, BLE_PAIR_TOKEN_LEN);
    }
    p->flags = flags;
}

static void ble_send_pair_response(uint8_t opcode, uint8_t seq, uint8_t status)
{
    ble_pair_payload_t p;
    ble_pair_fill_state(&p, status);
    uint8_t payload[BLE_PAIR_PAYLOAD_LEN];
    const size_t n = ble_build_pair_state(&p, payload, sizeof(payload));
    if (n > 0) {
        ble_send_response(opcode, seq, payload, n);
    }
}

static bool ble_pair_finalize(void)
{
    if (s_auth_count >= BLE_AUTH_MAX_PEERS) {
        s_pair_kind = 0;
        s_pair_state = BLE_PAIR_STATE_FULL;
        s_pair_app_confirmed = false;
        s_pair_module_confirmed = false;
        s_pair_token_valid = false;
        memset(s_pair_token, 0, sizeof(s_pair_token));
        memset(s_pair_client_name, 0, sizeof(s_pair_client_name));
        s_pair_client_name_len = 0;
        s_pair_deadline = 0;
        return false;
    }
    uint8_t token[BLE_PAIR_TOKEN_LEN];
    ble_pair_make_token(token);
    memcpy(s_auth_tokens[s_auth_count], token, BLE_PAIR_TOKEN_LEN);
    memset(s_auth_names[s_auth_count], 0, BLE_CLIENT_NAME_MAX);
    if (s_pair_client_name_len > 0) {
        memcpy(s_auth_names[s_auth_count], s_pair_client_name,
               s_pair_client_name_len);
    }
    s_auth_count++;
    (void)ble_auth_store_save();
    memcpy(s_current_token, token, BLE_PAIR_TOKEN_LEN);
    s_has_token = true;
    s_authenticated = true;
    memcpy(s_pair_token, token, BLE_PAIR_TOKEN_LEN);
    s_pair_token_valid = true;
    memset(s_pair_client_name, 0, sizeof(s_pair_client_name));
    s_pair_client_name_len = 0;
    s_pair_kind = 0;
    s_pair_state = BLE_PAIR_STATE_PAIRED;
    s_pair_deadline = 0;
    ESP_LOGI(TAG, "pairing complete; %u authorised phone(s)",
             (unsigned)s_auth_count);
    return true;
}

static void ble_pair_clear_all(void)
{
    memset(s_auth_tokens, 0, sizeof(s_auth_tokens));
    memset(s_auth_names, 0, sizeof(s_auth_names));
    s_auth_count = 0;
    (void)ble_auth_store_save();
    if (s_authenticated || s_has_token) {
        s_authenticated = false;
        s_has_token = false;
        memset(s_current_token, 0, sizeof(s_current_token));
        if (s_config_owned) {
            ble_exit_config(true);
        }
    }
}

static void ble_session_clear(bool notify_ui)
{
    if (s_config_owned) {
        ble_exit_config(notify_ui);
    }
    if (s_pair_kind != 0) {
        v2_ui_ble_prompt_close(s_pair_session);
    }
    ble_pair_reset_state();
    s_connected = false;
    s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
    s_param_refresh_due = 0;
    s_authenticated = false;
    s_has_token = false;
    memset(s_current_token, 0, sizeof(s_current_token));
    s_resp_subscribed = false;
    s_tlm_subscribed = false;
    s_chunk_data_max = BLE_CHUNK_DATA_MAX;
    s_telemetry_now = false;
    ble_reassembler_reset(&s_cmd_reasm);
    ble_msg_id_init(&s_resp_msg_id);
    ble_msg_id_init(&s_tlm_msg_id);
    ble_cmd_clear();
}

static void ble_send_status_response(uint8_t seq)
{
    crsf_status_t st;
    crsf_driver_get_status_snapshot(&st);
    crsf_elrs_status_t elrs;
    crsf_driver_get_elrs_status_snapshot(&elrs);

    const TickType_t now = xTaskGetTickCount();
    const bool elrs_valid =
        elrs.valid && ble_tick_fresh(now, elrs.last_tick, BLE_ELRS_STALE_MS);
    const bool loaded = crsf_params_is_loaded(BLE_STATUS_MODULE_ID);
    const uint8_t count = crsf_params_get_count(BLE_STATUS_MODULE_ID);

    ble_status_payload_t s;
    memset(&s, 0, sizeof(s));
    s.mode = s_config_owned ? 1u : 0u;
    if (st.connected) {
        s.flags |= BLE_STATUS_FLAG_MODULE_CONNECTED;
    }
    if (st.device_info_ready) {
        s.flags |= BLE_STATUS_FLAG_DEVICE_INFO_READY;
    }
    if (loaded) {
        s.flags |= BLE_STATUS_FLAG_PARAMS_LOADED;
    }
    if (elrs_valid) {
        s.flags |= BLE_STATUS_FLAG_ELRS_VALID;
        if (elrs.connected) {
            s.flags |= BLE_STATUS_FLAG_ELRS_CONNECTED;
        }
        if (elrs.armed) {
            s.flags |= BLE_STATUS_FLAG_ELRS_ARMED;
        }
        if (elrs.model_mismatch) {
            s.flags |= BLE_STATUS_FLAG_ELRS_MODEL_MISMATCH;
        }
    }
    if (s_config_owned) {
        s.flags |= BLE_STATUS_FLAG_BLE_OWNS_CONFIG;
    }
    s.param_count = count;
    s.device_id = BLE_STATUS_MODULE_ID;
    s.param_revision = crsf_params_get_revision();
    s.uptime_ms = ble_uptime_ms();
    s.fw_major = st.fw_major;
    s.fw_minor = st.fw_minor;
    s.fw_patch = st.fw_revision;
    ble_copy_str(s.module_name, sizeof(s.module_name), st.device_name,
                 BLE_STATUS_NAME_MAX);
    if (elrs_valid) {
        ble_copy_str(s.elrs_message, sizeof(s.elrs_message), elrs.message,
                     BLE_STATUS_MESSAGE_MAX);
    }

    uint8_t payload[128];
    const size_t plen = ble_build_status(&s, payload, sizeof(payload));
    if (plen > 0) {
        ble_send_response(BLE_OP_STATUS, seq, payload, plen);
    }
}

static void ble_send_pong_response(uint8_t seq)
{
    ble_pong_payload_t pong;
    memset(&pong, 0, sizeof(pong));
    pong.protocol_version = BLE_PROTO_VERSION;
    pong.fw_major = BLE_HELPER_FW_MAJOR;
    pong.fw_minor = BLE_HELPER_FW_MINOR;
    pong.fw_patch = BLE_HELPER_FW_PATCH;
    pong.capabilities = BLE_CAP_ALL;
    pong.mode = s_config_owned ? 1u : 0u;
    uint8_t payload[7];
    const size_t n = ble_build_pong(&pong, payload, sizeof(payload));
    if (n > 0) {
        ble_send_response(BLE_OP_PONG, seq, payload, n);
    }
}

static void ble_handle_pair_state(const ble_frame_t *frame)
{
    if (frame->payload_len != 0) {
        ble_send_pair_response(BLE_OP_PAIR_STATE_RESP, frame->seq,
                               BLE_PAIR_BAD_ARGS);
        return;
    }
    ble_send_pair_response(BLE_OP_PAIR_STATE_RESP, frame->seq, BLE_PAIR_OK);
}

static void ble_handle_pair_request(const ble_frame_t *frame)
{
    uint8_t status = BLE_PAIR_OK;
    uint8_t cname[BLE_CLIENT_NAME_MAX];
    uint8_t cname_len = 0;
    const bool name_ok = ble_parse_pair_request_name(
        frame->payload, frame->payload_len, cname, &cname_len);
    if (!name_ok || !ble_name_bytes_valid(cname, cname_len, false)) {
        status = BLE_PAIR_BAD_ARGS;
    } else if (s_authenticated || s_pair_kind != 0) {
        status = BLE_PAIR_BUSY;
    } else if (s_auth_count >= BLE_AUTH_MAX_PEERS) {
        s_pair_session = 0;
        s_pair_code = 0;
        s_pair_state = BLE_PAIR_STATE_FULL;
        s_pair_app_confirmed = false;
        s_pair_module_confirmed = false;
        s_pair_token_valid = false;
        memset(s_pair_token, 0, sizeof(s_pair_token));
        memset(s_pair_client_name, 0, sizeof(s_pair_client_name));
        s_pair_client_name_len = 0;
        s_pair_deadline = 0;
        status = BLE_PAIR_FULL;
    } else {
        s_pair_session = ble_pair_new_session();
        s_pair_code = esp_random() % (BLE_PAIR_CODE_MAX + 1u);
        s_pair_state = BLE_PAIR_STATE_WAIT;
        s_pair_app_confirmed = false;
        s_pair_module_confirmed = false;
        s_pair_token_valid = false;
        memset(s_pair_token, 0, sizeof(s_pair_token));
        memset(s_pair_client_name, 0, sizeof(s_pair_client_name));
        memcpy(s_pair_client_name, cname, cname_len);
        s_pair_client_name_len = cname_len;
        s_pair_deadline = xTaskGetTickCount() + pdMS_TO_TICKS(BLE_PAIR_TIMEOUT_MS);
        if (!v2_ui_ble_prompt_show(V2_UI_BLE_PROMPT_PAIR, s_pair_session,
                                   s_pair_code, s_auth_count)) {
            ble_pair_abort(BLE_PAIR_STATE_IDLE, false);
            s_pair_session = 0;
            s_pair_code = 0;
            status = BLE_PAIR_BUSY;
        } else {
            s_pair_kind = 1;
            ESP_LOGI(TAG, "pairing requested: session=%lu code=%06lu",
                     (unsigned long)s_pair_session,
                     (unsigned long)s_pair_code);
        }
    }
    ble_send_pair_response(BLE_OP_PAIR_REQUEST_RESP, frame->seq, status);
}

static void ble_handle_pair_confirm(const ble_frame_t *frame)
{
    uint32_t session = 0;
    uint8_t status = BLE_PAIR_OK;
    if (!ble_parse_pair_session_request(frame->payload, frame->payload_len,
                                        &session)) {
        status = BLE_PAIR_BAD_ARGS;
    } else if (s_pair_state == BLE_PAIR_STATE_PAIRED &&
               session == s_pair_session) {
        /* Idempotent reply for a lost PAIR_CONFIRM response. */
    } else if (s_pair_kind != 1 || session != s_pair_session) {
        status = BLE_PAIR_NO_SESSION;
    } else {
        s_pair_app_confirmed = true;
        if (s_pair_module_confirmed) {
            (void)ble_pair_finalize();
        }
    }
    ble_send_pair_response(BLE_OP_PAIR_CONFIRM_RESP, frame->seq, status);
}

static void ble_handle_pair_cancel(const ble_frame_t *frame)
{
    uint32_t session = 0;
    uint8_t status = BLE_PAIR_OK;
    if (!ble_parse_pair_session_request(frame->payload, frame->payload_len,
                                        &session)) {
        status = BLE_PAIR_BAD_ARGS;
    } else if (s_pair_kind != 0 && session == s_pair_session) {
        ble_pair_abort(BLE_PAIR_STATE_CANCELLED, true);
    } else if (session == s_pair_session &&
               (s_pair_state == BLE_PAIR_STATE_CANCELLED ||
                s_pair_state == BLE_PAIR_STATE_TIMEOUT ||
                s_pair_state == BLE_PAIR_STATE_CLEAR_DONE)) {
        /* Idempotent cancel. */
    } else {
        status = BLE_PAIR_NO_SESSION;
    }
    ble_send_pair_response(BLE_OP_PAIR_CANCEL_RESP, frame->seq, status);
}

static void ble_handle_pair_token_auth(const ble_frame_t *frame)
{
    uint8_t token[BLE_PAIR_TOKEN_LEN];
    uint8_t status = BLE_PAIR_OK;
    if (!ble_parse_pair_token_request(frame->payload, frame->payload_len,
                                      token)) {
        status = BLE_PAIR_BAD_ARGS;
    } else if (s_authenticated) {
        status = BLE_PAIR_OK;
    } else if (ble_auth_find_token(token)) {
        if (s_pair_kind != 0) {
            v2_ui_ble_prompt_close(s_pair_session);
            ble_pair_abort(BLE_PAIR_STATE_IDLE, false);
        }
        memcpy(s_current_token, token, BLE_PAIR_TOKEN_LEN);
        s_has_token = true;
        s_authenticated = true;
        s_last_ctrl_tick = xTaskGetTickCount();
        s_pair_state = BLE_PAIR_STATE_IDLE;
        s_pair_session = 0;
        s_pair_code = 0;
        s_pair_app_confirmed = false;
        s_pair_module_confirmed = false;
        s_pair_token_valid = false;
        memset(s_pair_client_name, 0, sizeof(s_pair_client_name));
        s_pair_client_name_len = 0;
        s_pair_deadline = 0;
        ESP_LOGI(TAG, "authorised phone via saved token");
    } else {
        status = BLE_PAIR_BAD_TOKEN;
    }
    ble_send_pair_response(BLE_OP_PAIR_TOKEN_AUTH_RESP, frame->seq, status);
}

static void ble_handle_pair_unpair(const ble_frame_t *frame)
{
    uint8_t status = BLE_PAIR_OK;
    if (frame->payload_len != 0) {
        status = BLE_PAIR_BAD_ARGS;
    } else {
        if (s_pair_kind != 0) {
            v2_ui_ble_prompt_close(s_pair_session);
            ble_pair_abort(BLE_PAIR_STATE_IDLE, false);
        }
        if (s_has_token) {
            ble_auth_remove_token(s_current_token);
        }
        if (s_authenticated || s_has_token) {
            s_authenticated = false;
            s_has_token = false;
            memset(s_current_token, 0, sizeof(s_current_token));
            if (s_config_owned) {
                ble_exit_config(true);
            }
        }
        s_pair_state = BLE_PAIR_STATE_IDLE;
        s_pair_session = 0;
        s_pair_code = 0;
        s_pair_app_confirmed = false;
        s_pair_module_confirmed = false;
        s_pair_token_valid = false;
        memset(s_pair_token, 0, sizeof(s_pair_token));
        s_pair_deadline = 0;
    }
    ble_send_pair_response(BLE_OP_PAIR_UNPAIR_RESP, frame->seq, status);
}

static void ble_handle_pair_clear(const ble_frame_t *frame)
{
    uint8_t status = BLE_PAIR_OK;
    if (frame->payload_len != 0) {
        status = BLE_PAIR_BAD_ARGS;
    } else if (s_pair_kind != 0) {
        status = BLE_PAIR_BUSY;
    } else if (s_auth_count == 0) {
        s_pair_session = 0;
        s_pair_code = 0;
        s_pair_state = BLE_PAIR_STATE_CLEAR_DONE;
        s_pair_app_confirmed = false;
        s_pair_module_confirmed = false;
        s_pair_token_valid = false;
        memset(s_pair_token, 0, sizeof(s_pair_token));
        s_pair_deadline = 0;
    } else {
        s_pair_session = ble_pair_new_session();
        s_pair_code = 0;
        s_pair_state = BLE_PAIR_STATE_CLEAR_WAIT;
        s_pair_app_confirmed = false;
        s_pair_module_confirmed = false;
        s_pair_token_valid = false;
        memset(s_pair_token, 0, sizeof(s_pair_token));
        s_pair_deadline = xTaskGetTickCount() + pdMS_TO_TICKS(BLE_PAIR_TIMEOUT_MS);
        if (!v2_ui_ble_prompt_show(V2_UI_BLE_PROMPT_CLEAR, s_pair_session,
                                   0, s_auth_count)) {
            ble_pair_abort(BLE_PAIR_STATE_IDLE, false);
            s_pair_session = 0;
            status = BLE_PAIR_BUSY;
        } else {
            s_pair_kind = 2;
            ESP_LOGI(TAG, "clear authorisation requested: %u device(s)",
                     (unsigned)s_auth_count);
        }
    }
    ble_send_pair_response(BLE_OP_PAIR_CLEAR_RESP, frame->seq, status);
}

static void ble_handle_get_theme(const ble_frame_t *frame)
{
    if (frame->payload_len != 0) {
        return;
    }
    ble_theme_payload_t t;
    memset(&t, 0, sizeof(t));
    t.bg = v2_theme_color_bg();
    t.panel = v2_theme_color_panel();
    t.accent = v2_theme_color_accent();
    t.alert = v2_theme_color_alert();
    t.text = v2_theme_color_text();
    t.text_dim = v2_theme_color_text_dim();
    t.ui_style = v2_theme_ui_style();
    t.anim_speed = v2_theme_anim_speed();
    t.anim_curve = v2_theme_anim_curve();
    uint8_t payload[BLE_THEME_PAYLOAD_LEN];
    const size_t n = ble_build_theme(&t, payload, sizeof(payload));
    if (n > 0) {
        ble_send_response(BLE_OP_GET_THEME_RESP, frame->seq, payload, n);
    }
}

static void ble_send_pairs_response(uint8_t seq, uint8_t status)
{
    ble_pairs_payload_t p;
    memset(&p, 0, sizeof(p));
    p.status = status;
    p.count = s_auth_count;
    p.current_index = 0xFF;
    size_t name_len = strnlen(s_ble_name, sizeof(s_ble_name));
    if (name_len > BLE_BLE_NAME_MAX) {
        name_len = BLE_BLE_NAME_MAX;
    }
    p.name_len = (uint8_t)name_len;
    memcpy(p.name, s_ble_name, name_len);
    for (uint8_t i = 0; i < s_auth_count; i++) {
        ble_peer_entry_t *e = &p.peers[i];
        const bool current = s_authenticated && s_has_token &&
                             ble_token_equal(s_auth_tokens[i], s_current_token);
        e->flags = current ? BLE_PEER_FLAG_CURRENT : 0;
        e->id = ble_token_id(s_auth_tokens[i]);
        const size_t nlen = strnlen((const char *)s_auth_names[i],
                                    BLE_CLIENT_NAME_MAX);
        e->name_len = (uint8_t)nlen;
        memcpy(e->name, s_auth_names[i], nlen);
        if (current) {
            p.current_index = i;
        }
    }
    uint8_t payload[300];
    const size_t n = ble_build_pairs_response(&p, payload, sizeof(payload));
    if (n > 0) {
        ble_send_response(BLE_OP_GET_PAIRS_RESP, seq, payload, n);
    }
}

static void ble_handle_get_pairs(const ble_frame_t *frame)
{
    ble_send_pairs_response(frame->seq,
                            frame->payload_len == 0 ? BLE_MANAGE_OK
                                                    : BLE_MANAGE_BAD_ARGS);
}

static void ble_handle_delete_pair(const ble_frame_t *frame)
{
    uint8_t status = BLE_MANAGE_OK;
    uint8_t flags = 0;
    uint32_t id = 0;
    if (!ble_parse_delete_pair_request(frame->payload, frame->payload_len, &id)) {
        status = BLE_MANAGE_BAD_ARGS;
    } else if (!s_authenticated) {
        status = BLE_MANAGE_AUTH_REQUIRED;
    } else {
        int found = -1;
        for (uint8_t i = 0; i < s_auth_count; i++) {
            if (ble_token_id(s_auth_tokens[i]) == id) {
                found = (int)i;
                break;
            }
        }
        if (found < 0) {
            status = BLE_MANAGE_NOT_FOUND;
        } else {
            const bool local = s_has_token &&
                               ble_token_equal(s_auth_tokens[found], s_current_token);
            ble_auth_remove_index((uint8_t)found);
            if (local) {
                s_authenticated = false;
                s_has_token = false;
                memset(s_current_token, 0, sizeof(s_current_token));
                flags |= BLE_DELETE_FLAG_LOCAL_REMOVED;
                if (s_config_owned) {
                    ble_exit_config(true);
                }
            }
            ESP_LOGI(TAG, "deleted paired phone; %u remain",
                     (unsigned)s_auth_count);
        }
    }
    uint8_t payload[BLE_DELETE_RSP_LEN];
    const size_t n = ble_build_delete_pair_response(status, s_auth_count, flags,
                                                    payload, sizeof(payload));
    if (n > 0) {
        ble_send_response(BLE_OP_DELETE_PAIR_RESP, frame->seq, payload, n);
    }
}

static void ble_handle_set_ble_name(const ble_frame_t *frame)
{
    uint8_t status = BLE_MANAGE_OK;
    if (!s_authenticated) {
        status = BLE_MANAGE_AUTH_REQUIRED;
    } else if (!ble_name_bytes_valid(frame->payload, frame->payload_len, false)) {
        status = BLE_MANAGE_BAD_ARGS;
    } else {
        char candidate[BLE_BLE_NAME_MAX + 1];
        memset(candidate, 0, sizeof(candidate));
        memcpy(candidate, frame->payload, frame->payload_len);
        if (!ble_name_store_save(candidate)) {
            status = BLE_MANAGE_FAILED;
        } else {
            memcpy(s_ble_name, candidate, sizeof(s_ble_name));
            const int rc = ble_svc_gap_device_name_set(s_ble_name);
            if (rc != 0) {
                ESP_LOGW(TAG, "gap device name set failed: %d", rc);
            }
            ESP_LOGI(TAG, "BLE name set to %s", s_ble_name);
        }
    }
    const size_t cur_len = strnlen(s_ble_name, sizeof(s_ble_name));
    const uint8_t name_len = (uint8_t)(cur_len > BLE_BLE_NAME_MAX
                                           ? BLE_BLE_NAME_MAX : cur_len);
    uint8_t payload[BLE_NAME_RSP_HEADER_LEN + BLE_BLE_NAME_MAX];
    const size_t n = ble_build_ble_name_response(
        status, (const uint8_t *)s_ble_name, name_len, payload, sizeof(payload));
    if (n > 0) {
        ble_send_response(BLE_OP_SET_BLE_NAME_RESP, frame->seq, payload, n);
    }
}

static void ble_pair_periodic(TickType_t now)
{
    if (s_pair_kind == 0) {
        return;
    }
    uint8_t decision = 0;
    if (v2_ui_ble_prompt_poll(s_pair_session, &decision)) {
        if (decision == V2_UI_BLE_PROMPT_CONFIRM) {
            if (s_pair_kind == 1) {
                s_pair_module_confirmed = true;
                /* The physical module confirmation is sufficient; the phone
                 * does not need a separate confirm click. */
                (void)ble_pair_finalize();
            } else if (s_pair_kind == 2) {
                ble_pair_clear_all();
                s_pair_module_confirmed = true;
                s_pair_kind = 0;
                s_pair_state = BLE_PAIR_STATE_CLEAR_DONE;
                s_pair_deadline = 0;
                s_pair_app_confirmed = false;
                s_pair_token_valid = false;
                memset(s_pair_token, 0, sizeof(s_pair_token));
                ESP_LOGI(TAG, "all authorised phones cleared");
            }
        } else {
            if (s_pair_kind == 1) {
                ble_pair_abort(BLE_PAIR_STATE_CANCELLED, false);
                s_pair_code = 0;
            } else {
                ble_pair_abort(BLE_PAIR_STATE_CANCELLED, false);
            }
            ESP_LOGI(TAG, "prompt cancelled on module");
        }
        if (s_pair_kind == 0) {
            return;
        }
    }
    if (s_pair_kind != 0 && (int32_t)(now - s_pair_deadline) >= 0) {
        const uint8_t kind = s_pair_kind;
        (void)kind;
        ble_pair_abort(BLE_PAIR_STATE_TIMEOUT, true);
        ESP_LOGW(TAG, "pairing prompt timed out");
    }
}

static void ble_handle_enter_config(const ble_frame_t *frame)
{
    uint8_t status = BLE_CONFIG_ENTER_OK;
    if (!s_authenticated) {
        status = BLE_CONFIG_ENTER_AUTH_REQUIRED;
    } else if (frame->payload_len != 0) {
        return;
    } else if (s_config_owned) {
        status = BLE_CONFIG_ENTER_OK;
    } else if (v2_ui_ota_active()) {
        status = BLE_CONFIG_ENTER_BUSY;
    } else if (!v2_ui_monitor_mode()) {
        status = BLE_CONFIG_ENTER_BUSY;
    } else {
        crsf_status_t st;
        crsf_driver_get_status_snapshot(&st);
        if (!st.connected) {
            status = BLE_CONFIG_ENTER_NO_MODULE;
        } else if (!v2_bridge_ble_config_enter()) {
            status = BLE_CONFIG_ENTER_BUSY;
        } else {
            s_config_owned = true;
            const TickType_t now = xTaskGetTickCount();
            s_last_ctrl_tick = now;
            s_next_load_tick = now;
            s_next_status_tick = now + pdMS_TO_TICKS(BLE_ELRS_STATUS_PERIOD_MS);
            v2_ui_ble_config_notify(true);
            ESP_LOGI(TAG, "BLE config mode ON");
            status = BLE_CONFIG_ENTER_OK;
        }
    }
    ble_send_u8_response(BLE_OP_CONFIG_ENTER_RESP, frame->seq, status);
}

static void ble_handle_exit_config(const ble_frame_t *frame)
{
    uint8_t status = BLE_CONFIG_EXIT_OK;
    if (!s_authenticated) {
        status = BLE_CONFIG_EXIT_AUTH_REQUIRED;
    } else if (frame->payload_len != 0) {
        return;
    } else if (!s_config_owned) {
        status = BLE_CONFIG_EXIT_NOT_OWNER;
    } else {
        ble_exit_config(true);
        status = BLE_CONFIG_EXIT_OK;
    }
    ble_send_u8_response(BLE_OP_CONFIG_EXIT_RESP, frame->seq, status);
}

static void ble_fill_param_descriptor(const crsf_param_field_t *f,
                                      uint8_t device_id, uint8_t field_id,
                                      ble_param_descriptor_t *d)
{
    memset(d, 0, sizeof(*d));
    const uint8_t type = (uint8_t)(f->type & BLE_PARAM_TYPE_MASK);
    d->status = BLE_PARAM_OK;
    d->device_id = device_id;
    d->field_id = field_id;
    d->parent = f->parent;
    d->type = (uint8_t)(type | (f->hidden ? BLE_PARAM_HIDDEN_FLAG : 0u));
    d->decimals = f->decimals;
    d->string_max_len = (type == BLE_PARAM_TYPE_STRING) ? f->string_max_len : 0u;
    d->step = f->step;
    /* COMMAND status lives in the union's command_status byte, not in value;
     * the protocol exposes it as value's low byte. */
    d->value = (type == BLE_PARAM_TYPE_COMMAND) ? (uint32_t)f->command_status
                                                : f->value;
    d->min = f->min;
    d->max = f->max;
    d->default_value = f->default_val;
    if (type == BLE_PARAM_TYPE_FLOAT) {
        d->float_value = f->float_value;
        d->float_min = f->float_min;
        d->float_max = f->float_max;
        d->float_default = f->float_default;
    }
    ble_copy_str(d->name, sizeof(d->name), f->name, BLE_PARAM_NAME_MAX);
    ble_copy_str(d->unit, sizeof(d->unit), f->unit, BLE_PARAM_UNIT_MAX);

    const char *text = "";
    switch (type) {
    case BLE_PARAM_TYPE_SELECT:
        text = f->values;
        break;
    case BLE_PARAM_TYPE_INFO:
        text = f->info_value;
        break;
    case BLE_PARAM_TYPE_COMMAND:
        text = f->command_info;
        break;
    case BLE_PARAM_TYPE_STRING:
        text = f->string_value;
        break;
    default:
        break;
    }
    ble_copy_str(d->text, sizeof(d->text), text, BLE_PARAM_TEXT_MAX);
}

static void ble_handle_get_param(const ble_frame_t *frame)
{
    if (!s_authenticated) {
        ble_send_u8_response(BLE_OP_PARAM_RESP, frame->seq, BLE_PARAM_AUTH_REQUIRED);
        return;
    }
    if (!s_config_owned) {
        ble_send_u8_response(BLE_OP_PARAM_RESP, frame->seq, BLE_PARAM_NOT_CONFIG);
        return;
    }
    uint8_t device_id = 0;
    uint8_t field_id = 0;
    if (!ble_parse_get_param_request(frame->payload, frame->payload_len,
                                     &device_id, &field_id)) {
        ble_send_u8_response(BLE_OP_PARAM_RESP, frame->seq, BLE_PARAM_BAD_ARGS);
        return;
    }
    if (device_id != BLE_STATUS_MODULE_ID) {
        ble_send_u8_response(BLE_OP_PARAM_RESP, frame->seq, BLE_PARAM_NOT_FOUND);
        return;
    }
    if (!crsf_params_is_loaded(device_id)) {
        ble_send_u8_response(BLE_OP_PARAM_RESP, frame->seq, BLE_PARAM_NOT_LOADED);
        return;
    }
    crsf_param_field_t field;
    // Field 0 is the module's unused root folder; ELRS no longer populates it
    // and the helper cache leaves it zeroed, so never expose a phantom row.
    if (field_id == 0 || field_id >= crsf_params_get_count(device_id) ||
        !crsf_params_get_field_snapshot(device_id, field_id, &field)) {
        ble_send_u8_response(BLE_OP_PARAM_RESP, frame->seq, BLE_PARAM_NOT_FOUND);
        return;
    }

    ble_param_descriptor_t desc;
    ble_fill_param_descriptor(&field, device_id, field_id, &desc);
    uint8_t payload[BLE_PROTO_MAX_FRAME];
    const size_t plen = ble_build_param_descriptor(&desc, payload, sizeof(payload));
    if (plen > 0) {
        ble_send_response(BLE_OP_PARAM_RESP, frame->seq, payload, plen);
    }
}

static uint8_t ble_check_write_length(const crsf_param_field_t *field, size_t len)
{
    const uint8_t type = (uint8_t)(field->type & BLE_PARAM_TYPE_MASK);
    switch (type) {
    case BLE_PARAM_TYPE_UINT8:
    case BLE_PARAM_TYPE_INT8:
    case BLE_PARAM_TYPE_SELECT:
    case BLE_PARAM_TYPE_COMMAND:
        return (len == 1) ? BLE_WRITE_QUEUED : BLE_WRITE_BAD_VALUE;
    case BLE_PARAM_TYPE_UINT16:
    case BLE_PARAM_TYPE_INT16:
        return (len == 2) ? BLE_WRITE_QUEUED : BLE_WRITE_BAD_VALUE;
    case BLE_PARAM_TYPE_UINT32:
    case BLE_PARAM_TYPE_INT32:
    case BLE_PARAM_TYPE_FLOAT:
        return (len == 4) ? BLE_WRITE_QUEUED : BLE_WRITE_BAD_VALUE;
    case BLE_PARAM_TYPE_UINT64:
    case BLE_PARAM_TYPE_INT64:
        return (len == 8) ? BLE_WRITE_QUEUED : BLE_WRITE_BAD_VALUE;
    case BLE_PARAM_TYPE_STRING:
        return (len >= 1 && len <= BLE_PARAM_VALUE_MAX)
                   ? BLE_WRITE_QUEUED
                   : BLE_WRITE_BAD_VALUE;
    default:
        return BLE_WRITE_BAD_VALUE;
    }
}

static void ble_handle_write_param(const ble_frame_t *frame)
{
    uint8_t status = BLE_WRITE_QUEUED;
    ble_write_param_request_t req;
    if (!s_authenticated) {
        status = BLE_WRITE_AUTH_REQUIRED;
    } else if (!s_config_owned) {
        status = BLE_WRITE_NOT_CONFIG;
    } else if (!ble_parse_write_param_request(frame->payload, frame->payload_len,
                                              &req)) {
        status = BLE_WRITE_BAD_ARGS;
    } else if (req.device_id != BLE_STATUS_MODULE_ID) {
        status = BLE_WRITE_NOT_FOUND;
    } else if (!crsf_params_is_loaded(req.device_id)) {
        status = BLE_WRITE_NOT_LOADED;
    } else {
        crsf_param_field_t field;
        if (req.field_id == 0 ||
            req.field_id >= crsf_params_get_count(req.device_id) ||
            !crsf_params_get_field_snapshot(req.device_id, req.field_id, &field)) {
            status = BLE_WRITE_NOT_FOUND;
        } else {
            status = ble_check_write_length(&field, req.value_len);
            if (status == BLE_WRITE_QUEUED) {
                if (!crsf_driver_write_param(req.device_id, req.field_id,
                                             req.value, req.value_len)) {
                    status = BLE_WRITE_TX_QUEUE_FULL;
                } else {
                    crsf_params_apply_write(req.device_id, req.field_id,
                                            req.value, req.value_len);
                    /* Debounce: reload the tree once edits settle so hidden
                     * flags and dependent option lists follow the new value. */
                    s_param_refresh_due =
                        xTaskGetTickCount() +
                        pdMS_TO_TICKS(BLE_PARAM_REFRESH_DELAY_MS);
                }
            }
        }
    }
    ble_send_u8_response(BLE_OP_WRITE_RESP, frame->seq, status);
}

static void ble_handle_reload_params(const ble_frame_t *frame)
{
    uint8_t status = BLE_RELOAD_OK;
    if (!s_authenticated) {
        status = BLE_RELOAD_AUTH_REQUIRED;
    } else if (!s_config_owned) {
        status = BLE_RELOAD_NOT_CONFIG;
    } else if (frame->payload_len != 0) {
        return;
    } else if (crsf_driver_param_load_active()) {
        /* Coalesce with the in-flight load instead of failing the request: its
         * completion bumps params_revision. Keep a pending post-write refresh
         * armed so it still runs after the active load finishes. */
        s_next_load_tick = xTaskGetTickCount() + pdMS_TO_TICKS(BLE_PARAM_LOAD_RETRY_MS);
        status = BLE_RELOAD_OK;
    } else if (!crsf_driver_trigger_param_load()) {
        status = BLE_RELOAD_FAILED;
    } else {
        /* A manual reload may refresh an already-loaded cache; poll revision. */
        s_next_load_tick = xTaskGetTickCount() + pdMS_TO_TICKS(BLE_PARAM_LOAD_RETRY_MS);
        s_param_refresh_due = 0;
        status = BLE_RELOAD_OK;
    }
    ble_send_u8_response(BLE_OP_RELOAD_RESP, frame->seq, status);
}

static void ble_handle_get_uid(const ble_frame_t *frame)
{
    ble_binding_uid_t resp;
    memset(&resp, 0, sizeof(resp));
    if (!s_authenticated) {
        resp.status = BLE_BINDING_AUTH_REQUIRED;
    } else if (!s_config_owned) {
        resp.status = BLE_BINDING_NOT_CONFIG;
    } else if (frame->payload_len != 0) {
        return;
    } else {
        resp.status = BLE_BINDING_OK;
        crsf_status_t st;
        crsf_driver_get_status_snapshot(&st);
        resp.uid_valid = st.uid_valid ? 1u : 0u;
        memcpy(resp.uid, st.uid, sizeof(resp.uid));
        if (!st.uid_valid) {
            /* Ask the module over MSP-over-CRSF; the app polls again shortly. */
            (void)crsf_driver_request_uid();
        }
    }
    uint8_t payload[1 + 1 + 6];
    payload[0] = resp.status;
    payload[1] = resp.uid_valid;
    memcpy(&payload[2], resp.uid, 6);
    ble_send_response(BLE_OP_GET_UID_RESP, frame->seq, payload, sizeof(payload));
}

static void ble_handle_set_bind_phrase(const ble_frame_t *frame)
{
    uint8_t status = BLE_BINDING_OK;
    if (!s_authenticated) {
        status = BLE_BINDING_AUTH_REQUIRED;
    } else if (!s_config_owned) {
        status = BLE_BINDING_NOT_CONFIG;
    } else if (frame->payload_len > BLE_BIND_PHRASE_MAX) {
        status = BLE_BINDING_BAD_ARGS;
    } else if (!crsf_driver_set_bind_phrase((const char *)frame->payload,
                                            frame->payload_len)) {
        status = BLE_BINDING_QUEUE_FULL;
    }
    ble_send_u8_response(BLE_OP_SET_BIND_PHRASE_RESP, frame->seq, status);
}

static void ble_handle_set_model_id(const ble_frame_t *frame)
{
    uint8_t status = BLE_MODEL_ID_OK;
    if (!s_authenticated) {
        status = BLE_MODEL_ID_AUTH_REQUIRED;
    } else if (!s_config_owned) {
        status = BLE_MODEL_ID_NOT_CONFIG;
    } else if (frame->payload_len != 1 ||
               frame->payload[0] > CRSF_MODEL_ID_MAX) {
        status = BLE_MODEL_ID_BAD_ARGS;
    } else if (!crsf_driver_send_model_id(frame->payload[0])) {
        status = BLE_MODEL_ID_FAILED;
    } else {
        /* Model Match reports "(ID: NN)" in its unit; refresh the tree once
         * the module has processed the command so the app sees the new ID. */
        s_param_refresh_due =
            xTaskGetTickCount() + pdMS_TO_TICKS(BLE_MODEL_ID_REFRESH_DELAY_MS);
        status = BLE_MODEL_ID_OK;
    }
    ble_send_u8_response(BLE_OP_SET_MODEL_ID_RESP, frame->seq, status);
}

static uint8_t ble_fc_state_to_wire(fc_msp_state_t state)
{
    switch (state) {
    case FC_MSP_STATE_RUNNING: return BLE_FC_STATE_RUNNING;
    case FC_MSP_STATE_DONE: return BLE_FC_STATE_DONE;
    case FC_MSP_STATE_FAILED: return BLE_FC_STATE_FAILED;
    case FC_MSP_STATE_IDLE:
    default: return BLE_FC_STATE_IDLE;
    }
}

static void ble_handle_fc_fetch_start(const ble_frame_t *frame)
{
    uint8_t status = BLE_FC_OK;
    if (!s_authenticated) {
        status = BLE_FC_AUTH_REQUIRED;
    } else if (frame->payload_len != 0) {
        status = BLE_FC_BAD_ARGS;
    } else if (s_config_owned || v2_bridge_ble_config_active() ||
               v2_bridge_settings_active() || v2_bridge_ota_active() ||
               v2_ui_ota_active() || !v2_ui_monitor_mode()) {
        status = BLE_FC_NOT_MONITOR;
    } else {
        fc_msp_status_t fc_status;
        crsf_driver_get_fc_msp_status_snapshot(&fc_status);
        crsf_status_t st;
        crsf_driver_get_status_snapshot(&st);
        crsf_elrs_status_t elrs;
        crsf_driver_get_elrs_status_snapshot(&elrs);
        const TickType_t now = xTaskGetTickCount();
        const bool elrs_valid =
            elrs.valid && ble_tick_fresh(now, elrs.last_tick, BLE_ELRS_STALE_MS);

        if (fc_status.state == FC_MSP_STATE_RUNNING) {
            status = BLE_FC_BUSY;
        } else if (!st.connected) {
            status = BLE_FC_NO_MODULE;
        } else if (!elrs_valid || !elrs.connected) {
            status = BLE_FC_NO_LINK;
        } else if (!crsf_driver_fc_msp_start()) {
            status = BLE_FC_FAILED;
        }
    }
    ble_send_u8_response(BLE_OP_FC_FETCH_START_RESP, frame->seq, status);
}

static void ble_handle_fc_fetch_status(const ble_frame_t *frame)
{
    if (frame->payload_len != 0) {
        return;
    }
    ble_fc_fetch_status_t s;
    memset(&s, 0, sizeof(s));
    if (!s_authenticated) {
        s.status = BLE_FC_AUTH_REQUIRED;
    } else {
        s.status = BLE_FC_OK;
        fc_msp_status_t fc;
        crsf_driver_get_fc_msp_status_snapshot(&fc);
        s.fetch_state = ble_fc_state_to_wire(fc.state);
        s.fetch_error = fc.error;
        s.progress = fc.progress;
        size_t vn = fc.variant_len;
        if (vn > BLE_FC_VARIANT_MAX) {
            vn = BLE_FC_VARIANT_MAX;
        }
        s.variant_len = (uint8_t)vn;
        if (vn > 0) {
            memcpy(s.variant, fc.variant, vn);
        }
        s.variant[vn] = '\0';
        memcpy(s.fw_version, fc.fw_version, sizeof(s.fw_version));
        memcpy(s.api_version, fc.api_version, sizeof(s.api_version));
        s.mode_count = fc.mode_count;
        size_t rn = fc.rx_map_len;
        if (rn > BLE_FC_RX_MAP_MAX) {
            rn = BLE_FC_RX_MAP_MAX;
        }
        s.rx_map_len = (uint8_t)rn;
        if (rn > 0) {
            memcpy(s.rx_map, fc.rx_map, rn);
        }
    }
    uint8_t payload[64];
    const size_t plen = ble_build_fc_fetch_status_response(&s, payload,
                                                           sizeof(payload));
    if (plen > 0) {
        ble_send_response(BLE_OP_FC_FETCH_STATUS_RESP, frame->seq, payload, plen);
    }
}

static void ble_handle_fc_get_mode(const ble_frame_t *frame)
{
    uint8_t index = 0;
    uint8_t status = BLE_FC_OK;
    ble_fc_mode_t m;
    memset(&m, 0, sizeof(m));

    if (!s_authenticated) {
        status = BLE_FC_AUTH_REQUIRED;
    } else if (!ble_parse_fc_get_mode_request(frame->payload, frame->payload_len,
                                              &index)) {
        status = BLE_FC_BAD_ARGS;
    } else {
        fc_msp_status_t fc;
        crsf_driver_get_fc_msp_status_snapshot(&fc);
        fc_msp_mode_t mode;
        if (fc.state != FC_MSP_STATE_DONE) {
            status = BLE_FC_NOT_READY;
        } else if (index >= fc.mode_count ||
                   !crsf_driver_get_fc_msp_mode_snapshot(index, &mode)) {
            status = BLE_FC_BAD_INDEX;
        } else {
            m.index = index;
            m.mode_count = fc.mode_count;
            m.permanent_id = mode.permanent_id;
            m.aux_index = mode.aux_index;
            m.start_step = mode.start_step;
            m.end_step = mode.end_step;
            ble_copy_str(m.name, sizeof(m.name), mode.name, BLE_FC_NAME_MAX);
            m.name_len = (uint8_t)strlen(m.name);
        }
    }
    m.status = status;
    uint8_t payload[64];
    const size_t plen = ble_build_fc_mode_response(&m, payload, sizeof(payload));
    if (plen > 0) {
        ble_send_response(BLE_OP_FC_GET_MODE_RESP, frame->seq, payload, plen);
    }
}

/* ---- parameter profile slots (0x26..0x29) ---- */

static void ble_handle_get_profiles(const ble_frame_t *frame)
{
    uint8_t status = BLE_PROFILE_LIST_OK;
    if (!s_authenticated) {
        status = BLE_PROFILE_LIST_AUTH_REQUIRED;
    } else if (!s_config_owned) {
        status = BLE_PROFILE_LIST_NOT_CONFIG;
    } else if (frame->payload_len != 0) {
        status = BLE_PROFILE_LIST_BAD_ARGS;
    }
    if (status != BLE_PROFILE_LIST_OK) {
        ble_send_u8_response(BLE_OP_PROFILES_RESP, frame->seq, status);
        return;
    }

    ble_profiles_payload_t p;
    memset(&p, 0, sizeof(p));
    p.status = BLE_PROFILE_LIST_OK;
    p.slot_count = BLE_PROFILE_SLOTS;
    for (uint8_t i = 0; i < BLE_PROFILE_SLOTS; i++) {
        v2_profile_meta_t meta;
        if (!v2_ui_profile_get_meta(i, &meta) || !meta.occupied) {
            continue;
        }
        p.occupied[i] = 1;
        p.model[i] = meta.model;
        p.count[i] = meta.param_count;
        size_t len = strlen(meta.device);
        if (len > BLE_PROFILE_DEVICE_MAX) {
            len = BLE_PROFILE_DEVICE_MAX;
        }
        p.device_len[i] = (uint8_t)len;
        if (len > 0) {
            memcpy(p.device[i], meta.device, len);
        }
    }
    uint8_t payload[128];
    const size_t plen = ble_build_profiles_response(&p, payload, sizeof(payload));
    if (plen > 0) {
        ble_send_response(BLE_OP_PROFILES_RESP, frame->seq, payload, plen);
    }
}

static void ble_handle_save_profile(const ble_frame_t *frame)
{
    uint8_t status = BLE_PROFILE_SAVE_OK;
    uint8_t slot = 0;
    if (!s_authenticated) {
        status = BLE_PROFILE_SAVE_AUTH_REQUIRED;
    } else if (!s_config_owned) {
        status = BLE_PROFILE_SAVE_NOT_CONFIG;
    } else if (!ble_parse_profile_slot_request(frame->payload,
                                               frame->payload_len, &slot)) {
        status = BLE_PROFILE_SAVE_BAD_ARGS;
    } else {
        v2_profile_apply_status_t ps;
        v2_ui_profile_apply_get_status(&ps);
        if (ps.state == V2_PROFILE_APPLY_RUNNING) {
            status = BLE_PROFILE_SAVE_BUSY;
        } else if (!crsf_params_is_loaded(BLE_STATUS_MODULE_ID)) {
            status = BLE_PROFILE_SAVE_NOT_LOADED;
        } else {
            switch (v2_ui_profile_save(slot)) {
            case V2_PROFILE_SAVE_OK:
                status = BLE_PROFILE_SAVE_OK;
                break;
            case V2_PROFILE_SAVE_NOT_LOADED:
                status = BLE_PROFILE_SAVE_NOT_LOADED;
                break;
            case V2_PROFILE_SAVE_EMPTY:
                status = BLE_PROFILE_SAVE_EMPTY;
                break;
            case V2_PROFILE_SAVE_BAD_SLOT:
                status = BLE_PROFILE_SAVE_BAD_ARGS;
                break;
            default:
                status = BLE_PROFILE_SAVE_STORAGE_ERROR;
                break;
            }
        }
    }
    ble_send_u8_response(BLE_OP_SAVE_PROFILE_RESP, frame->seq, status);
}

static void ble_handle_apply_profile(const ble_frame_t *frame)
{
    uint8_t status = BLE_PROFILE_APPLY_OK;
    uint8_t slot = 0;
    if (!s_authenticated) {
        status = BLE_PROFILE_APPLY_AUTH_REQUIRED;
    } else if (!s_config_owned) {
        status = BLE_PROFILE_APPLY_NOT_CONFIG;
    } else if (!ble_parse_profile_slot_request(frame->payload,
                                               frame->payload_len, &slot)) {
        status = BLE_PROFILE_APPLY_BAD_ARGS;
    } else {
        v2_profile_apply_status_t ps;
        v2_ui_profile_apply_get_status(&ps);
        v2_profile_meta_t meta;
        if (ps.state == V2_PROFILE_APPLY_RUNNING || s_profile_apply_watched) {
            status = BLE_PROFILE_APPLY_BUSY;
        } else if (!crsf_params_is_loaded(BLE_STATUS_MODULE_ID)) {
            status = BLE_PROFILE_APPLY_NOT_LOADED;
        } else if (crsf_driver_param_load_active()) {
            status = BLE_PROFILE_APPLY_BUSY;
        } else if (!v2_ui_profile_get_meta(slot, &meta) || !meta.occupied) {
            status = BLE_PROFILE_APPLY_EMPTY;
        } else if (!v2_ui_profile_apply_request(slot)) {
            status = BLE_PROFILE_APPLY_BUSY;
        } else {
            /* The apply state machine owns its own intermediate reloads; let
             * ble_periodic arm the final refresh once it reaches a terminal
             * state. Do not let a pending post-write reload race with it. */
            s_param_refresh_due = 0;
            s_profile_apply_watched = true;
        }
    }
    ble_send_u8_response(BLE_OP_APPLY_PROFILE_RESP, frame->seq, status);
}

static void ble_handle_profile_status(const ble_frame_t *frame)
{
    ble_profile_status_payload_t p;
    memset(&p, 0, sizeof(p));
    p.status = BLE_PROFILE_APPLY_OK;
    if (!s_authenticated) {
        p.status = BLE_PROFILE_APPLY_AUTH_REQUIRED;
    } else if (!s_config_owned) {
        p.status = BLE_PROFILE_APPLY_NOT_CONFIG;
    } else if (frame->payload_len != 0) {
        p.status = BLE_PROFILE_APPLY_BAD_ARGS;
    } else {
        v2_profile_apply_status_t v;
        v2_ui_profile_apply_get_status(&v);
        p.state = v.state;
        p.error = v.error;
        uint8_t total = v.total;
        uint8_t processed = v.processed;
        if (total > BLE_PROFILE_MAX_FIELDS) {
            total = BLE_PROFILE_MAX_FIELDS;
        }
        if (processed > total) {
            processed = total;
        }
        p.processed = processed;
        p.total = total;
    }
    uint8_t payload[8];
    const size_t plen = ble_build_profile_status_response(&p, payload,
                                                           sizeof(payload));
    if (plen > 0) {
        ble_send_response(BLE_OP_PROFILE_STATUS_RESP, frame->seq, payload, plen);
    }
}

static bool ble_is_request_opcode(uint8_t opcode)
{
    switch (opcode) {
    case BLE_OP_PING:
    case BLE_OP_GET_STATUS:
    case BLE_OP_PAIR_STATE:
    case BLE_OP_PAIR_REQUEST:
    case BLE_OP_PAIR_CONFIRM:
    case BLE_OP_PAIR_CANCEL:
    case BLE_OP_PAIR_TOKEN_AUTH:
    case BLE_OP_PAIR_UNPAIR:
    case BLE_OP_PAIR_CLEAR:
    case BLE_OP_GET_THEME:
    case BLE_OP_GET_PAIRS:
    case BLE_OP_DELETE_PAIR:
    case BLE_OP_SET_BLE_NAME:
    case BLE_OP_ENTER_CONFIG:
    case BLE_OP_EXIT_CONFIG:
    case BLE_OP_GET_PARAM:
    case BLE_OP_WRITE_PARAM:
    case BLE_OP_RELOAD_PARAMS:
    case BLE_OP_GET_UID:
    case BLE_OP_SET_BIND_PHRASE:
    case BLE_OP_SET_MODEL_ID:
    case BLE_OP_GET_PROFILES:
    case BLE_OP_SAVE_PROFILE:
    case BLE_OP_APPLY_PROFILE:
    case BLE_OP_PROFILE_STATUS:
    case BLE_OP_FC_FETCH_START:
    case BLE_OP_FC_FETCH_STATUS:
    case BLE_OP_FC_GET_MODE:
        return true;
    default:
        return false;
    }
}

static void ble_handle_frame(const ble_frame_t *frame)
{
    if (s_authenticated && ble_is_request_opcode(frame->opcode)) {
        s_last_ctrl_tick = xTaskGetTickCount();
    }
    switch (frame->opcode) {
    case BLE_OP_PING:
        if (frame->payload_len == 0) {
            ble_send_pong_response(frame->seq);
        } else if (frame->payload_len == 1) {
            /* Optional large-chunk negotiation: the phone sends the chunk
             * data size it supports after seeing BLE_CAP_LARGE_CHUNKS. Only
             * accept sizes that fit the negotiated ATT MTU (4-byte chunk
             * header + 3-byte ATT overhead = 7 bytes). */
            const uint16_t requested = frame->payload[0];
            const uint16_t mtu = ble_att_mtu(s_conn_handle);
            const uint16_t mtu_limit = (mtu > 7u) ? (uint16_t)(mtu - 7u) : 0u;
            if (requested >= BLE_CHUNK_DATA_MAX &&
                requested <= BLE_CHUNK_DATA_MAX_LARGE &&
                requested <= mtu_limit) {
                s_chunk_data_max = (uint8_t)requested;
                ESP_LOGI(TAG, "large chunks: %u data bytes (MTU %u)",
                         (unsigned)s_chunk_data_max, (unsigned)mtu);
                ble_send_pong_response(frame->seq);
            }
        }
        break;
    case BLE_OP_GET_STATUS:
        if (frame->payload_len == 0) {
            ble_send_status_response(frame->seq);
        }
        break;
    case BLE_OP_PAIR_STATE:
        ble_handle_pair_state(frame);
        break;
    case BLE_OP_PAIR_REQUEST:
        ble_handle_pair_request(frame);
        break;
    case BLE_OP_PAIR_CONFIRM:
        ble_handle_pair_confirm(frame);
        break;
    case BLE_OP_PAIR_CANCEL:
        ble_handle_pair_cancel(frame);
        break;
    case BLE_OP_PAIR_TOKEN_AUTH:
        ble_handle_pair_token_auth(frame);
        break;
    case BLE_OP_PAIR_UNPAIR:
        ble_handle_pair_unpair(frame);
        break;
    case BLE_OP_PAIR_CLEAR:
        ble_handle_pair_clear(frame);
        break;
    case BLE_OP_GET_THEME:
        ble_handle_get_theme(frame);
        break;
    case BLE_OP_GET_PAIRS:
        ble_handle_get_pairs(frame);
        break;
    case BLE_OP_DELETE_PAIR:
        ble_handle_delete_pair(frame);
        break;
    case BLE_OP_SET_BLE_NAME:
        ble_handle_set_ble_name(frame);
        break;
    case BLE_OP_ENTER_CONFIG:
        ble_handle_enter_config(frame);
        break;
    case BLE_OP_EXIT_CONFIG:
        ble_handle_exit_config(frame);
        break;
    case BLE_OP_GET_PARAM:
        ble_handle_get_param(frame);
        break;
    case BLE_OP_WRITE_PARAM:
        ble_handle_write_param(frame);
        break;
    case BLE_OP_RELOAD_PARAMS:
        ble_handle_reload_params(frame);
        break;
    case BLE_OP_GET_UID:
        ble_handle_get_uid(frame);
        break;
    case BLE_OP_SET_BIND_PHRASE:
        ble_handle_set_bind_phrase(frame);
        break;
    case BLE_OP_SET_MODEL_ID:
        ble_handle_set_model_id(frame);
        break;
    case BLE_OP_GET_PROFILES:
        ble_handle_get_profiles(frame);
        break;
    case BLE_OP_SAVE_PROFILE:
        ble_handle_save_profile(frame);
        break;
    case BLE_OP_APPLY_PROFILE:
        ble_handle_apply_profile(frame);
        break;
    case BLE_OP_PROFILE_STATUS:
        ble_handle_profile_status(frame);
        break;
    case BLE_OP_FC_FETCH_START:
        ble_handle_fc_fetch_start(frame);
        break;
    case BLE_OP_FC_FETCH_STATUS:
        ble_handle_fc_fetch_status(frame);
        break;
    case BLE_OP_FC_GET_MODE:
        ble_handle_fc_get_mode(frame);
        break;
    default:
        /* Unknown opcode: discard without a response. */
        break;
    }
}

static void ble_process_cmd_chunk(const ble_cmd_chunk_t *chunk)
{
    if (!s_connected) {
        return;
    }
    const ble_reasm_result_t res =
        ble_reassembler_feed(&s_cmd_reasm, chunk->data, chunk->len);
    if (res != BLE_REASM_COMPLETE) {
        return;
    }
    ble_frame_t frame;
    if (!ble_frame_decode(s_cmd_reasm.buf, s_cmd_reasm.len, &frame)) {
        /* Bad version / length / CRC: discard, no response. */
        return;
    }
    ble_handle_frame(&frame);
}

/* ------------------------------------------------------------------------- */
/* Telemetry event 0xE0                                                      */
/* ------------------------------------------------------------------------- */

static bool ble_send_telemetry(void)
{
    if (!s_tlm_subscribed || !s_connected) {
        return true;
    }
    crsf_status_t st;
    crsf_driver_get_status_snapshot(&st);
    crsf_link_stats_t link;
    crsf_driver_get_link_stats_snapshot(&link);
    crsf_monitor_t mon;
    crsf_driver_get_monitor_snapshot(&mon);
    crsf_elrs_status_t elrs;
    crsf_driver_get_elrs_status_snapshot(&elrs);
    crsf_telemetry_t tlm;
    crsf_driver_get_telemetry_snapshot(&tlm);

    const TickType_t now = xTaskGetTickCount();
    const bool link_valid =
        link.valid && ble_tick_fresh(now, link.last_tick, BLE_LINK_STALE_MS);
    const bool elrs_valid =
        elrs.valid && ble_tick_fresh(now, elrs.last_tick, BLE_ELRS_STALE_MS);
    const bool battery_valid =
        tlm.battery.valid && ble_tick_fresh(now, tlm.battery.last_tick,
                                            BLE_TELEMETRY_STALE_MS);
    const bool gps_valid =
        tlm.gps.valid && ble_tick_fresh(now, tlm.gps.last_tick,
                                        BLE_TELEMETRY_STALE_MS);
    const bool att_valid =
        tlm.attitude.valid && ble_tick_fresh(now, tlm.attitude.last_tick,
                                             BLE_TELEMETRY_STALE_MS);
    const bool fm_valid =
        tlm.flight_mode.valid && ble_tick_fresh(now, tlm.flight_mode.last_tick,
                                                BLE_TELEMETRY_STALE_MS);
    const bool ch_valid =
        mon.channels_valid && ble_tick_fresh(now, mon.channels_tick,
                                             BLE_TELEMETRY_STALE_MS);
    const bool cells_valid =
        tlm.cells.valid && ble_tick_fresh(now, tlm.cells.last_tick,
                                          BLE_TELEMETRY_STALE_MS);

    ble_telemetry_payload_t t;
    memset(&t, 0, sizeof(t));
    if (link_valid) {
        t.flags |= BLE_TLM_FLAG_LINK_VALID;
    }
    if (elrs_valid) {
        t.flags |= BLE_TLM_FLAG_ELRS_VALID;
    }
    if (battery_valid) {
        t.flags |= BLE_TLM_FLAG_BATTERY_VALID;
    }
    if (gps_valid) {
        t.flags |= BLE_TLM_FLAG_GPS_VALID;
    }
    if (att_valid) {
        t.flags |= BLE_TLM_FLAG_ATTITUDE_VALID;
    }
    if (fm_valid) {
        t.flags |= BLE_TLM_FLAG_FLIGHT_MODE_VALID;
    }
    if (ch_valid) {
        t.flags |= BLE_TLM_FLAG_CHANNELS_VALID;
    }
    if (st.connected) {
        t.flags |= BLE_TLM_FLAG_MODULE_CONNECTED;
    }
    t.mode = s_config_owned ? 1u : 0u;
    if (elrs_valid) {
        if (elrs.connected) {
            t.elrs_flags |= BLE_ELRS_FLAG_CONNECTED;
        }
        if (elrs.armed) {
            t.elrs_flags |= BLE_ELRS_FLAG_ARMED;
        }
        if (elrs.model_mismatch) {
            t.elrs_flags |= BLE_ELRS_FLAG_MODEL_MISMATCH;
        }
    }
    t.uptime_ms = ble_uptime_ms();
    t.uplink_rssi1 = link.uplink_rssi1;
    t.uplink_rssi2 = link.uplink_rssi2;
    t.uplink_lq = link.uplink_lq;
    t.uplink_snr = link.uplink_snr;
    t.active_antenna = link.active_antenna;
    t.rf_mode = link.rf_mode;
    t.tx_power = link.tx_power;
    t.downlink_rssi = link.downlink_rssi;
    t.downlink_lq = link.downlink_lq;
    t.downlink_snr = link.downlink_snr;
    t.pkts_good = elrs.pkts_good;
    t.pkts_bad = elrs.pkts_bad;
    ble_copy_str(t.elrs_message, sizeof(t.elrs_message), elrs.message,
                 BLE_TELEMETRY_ELRS_MSG_LEN - 1);
    t.battery_voltage_dv = tlm.battery.voltage_dv;
    t.battery_current_da = tlm.battery.current_da;
    t.battery_capacity_mah = tlm.battery.capacity_mah;
    t.battery_remaining_pct = tlm.battery.remaining_pct;
    t.battery_cell_count = cells_valid ? tlm.cells.cell_count : 0u;
    t.gps_latitude = tlm.gps.latitude;
    t.gps_longitude = tlm.gps.longitude;
    t.gps_groundspeed = tlm.gps.groundspeed;
    t.gps_heading = tlm.gps.heading;
    t.gps_altitude = tlm.gps.altitude;
    t.gps_satellites = tlm.gps.satellites;
    t.attitude_pitch = tlm.attitude.pitch;
    t.attitude_roll = tlm.attitude.roll;
    t.attitude_yaw = tlm.attitude.yaw;
    ble_copy_str(t.flight_mode, sizeof(t.flight_mode), tlm.flight_mode.mode,
                 BLE_TELEMETRY_FLIGHT_MODE_LEN - 1);
    for (size_t i = 0; i < BLE_TELEMETRY_CHANNELS; i++) {
        t.channels[i] = mon.channels[i];
    }
    t.rx_model_id = st.rx_model_id_valid ? st.rx_model_id
                                          : BLE_TELEMETRY_RX_MODEL_ID_UNKNOWN;

    uint8_t payload[BLE_TELEMETRY_PAYLOAD_LEN];
    const size_t plen = ble_build_telemetry(&t, payload, sizeof(payload));
    if (plen != BLE_TELEMETRY_PAYLOAD_LEN) {
        return false;
    }
    uint8_t frame[BLE_PROTO_MAX_FRAME];
    const size_t flen = ble_frame_encode(BLE_OP_TELEMETRY_EVENT, 0, payload,
                                         plen, frame, sizeof(frame));
    if (flen == 0) {
        return false;
    }
    return ble_send_frame_chunked(s_tlm_val_handle, &s_tlm_msg_id, frame, flen,
                                  s_tlm_subscribed,
                                  BLE_NOTIFY_TELEMETRY_WAIT_MS);
}

/* ------------------------------------------------------------------------- */
/* BLE application task                                                      */
/* ------------------------------------------------------------------------- */

static void ble_handle_event(const ble_evt_t *ev, TickType_t now)
{
    switch (ev->type) {
    case BLE_EVT_CONNECT:
        ble_session_clear(true);
        s_connected = true;
        s_conn_handle = ev->conn_handle;
        s_last_ctrl_tick = now;
        ESP_LOGI(TAG, "connected handle=%u", (unsigned)s_conn_handle);
        break;
    case BLE_EVT_DISCONNECT:
        ESP_LOGI(TAG, "disconnected handle=%u", (unsigned)ev->conn_handle);
        ble_session_clear(true);
        ble_start_advertising();
        break;
    case BLE_EVT_SUBSCRIBE:
        if (!s_connected || ev->conn_handle != s_conn_handle) {
            break;
        }
        if (ev->attr_handle == s_resp_val_handle) {
            s_resp_subscribed = ev->value != 0;
        } else if (ev->attr_handle == s_tlm_val_handle) {
            const bool was = s_tlm_subscribed;
            s_tlm_subscribed = ev->value != 0;
            if (s_tlm_subscribed && !was) {
                s_telemetry_now = true;
                s_next_telemetry_tick = now;
            }
        }
        break;
    case BLE_EVT_ADV_RESTART:
        ble_start_advertising();
        break;
    case BLE_EVT_RESET:
        ble_session_clear(true);
        break;
    default:
        break;
    }
}

static void ble_periodic(TickType_t now)
{
    if (!s_config_owned) {
        return;
    }
    if ((TickType_t)(now - s_last_ctrl_tick) >=
        pdMS_TO_TICKS(BLE_CONFIG_INACTIVITY_MS)) {
        ESP_LOGW(TAG, "config inactivity timeout; exiting BLE config mode");
        ble_exit_config(true);
        return;
    }
    if (!s_connected || !v2_bridge_ble_config_active()) {
        return;
    }

    crsf_status_t st;
    crsf_driver_get_status_snapshot(&st);
    const bool loaded = crsf_params_is_loaded(BLE_STATUS_MODULE_ID);
    const bool settings_active = v2_bridge_settings_active();

    /* A BLE-started profile apply is driven by the UI task (which stays in
     * monitor mode while BLE owns CONFIG). Once it finishes, refresh the
     * parameter tree so the app sees the applied values/option lists. */
    v2_profile_apply_status_t profile_status;
    v2_ui_profile_apply_get_status(&profile_status);
    const bool profile_running =
        s_profile_apply_watched &&
        profile_status.state == V2_PROFILE_APPLY_RUNNING;
    if (s_profile_apply_watched && !profile_running) {
        s_profile_apply_watched = false;
        s_param_refresh_due = now + pdMS_TO_TICKS(BLE_PARAM_REFRESH_DELAY_MS);
        ESP_LOGI(TAG, "profile apply finished state=%u error=%u",
                 (unsigned)profile_status.state,
                 (unsigned)profile_status.error);
    }

    if (st.connected && st.device_info_ready && !loaded && settings_active &&
        !profile_running && ble_tick_due(now, s_next_load_tick)) {
        if (crsf_driver_trigger_param_load()) {
            s_next_load_tick = now + pdMS_TO_TICKS(BLE_PARAM_LOAD_RETRY_MS);
            ESP_LOGI(TAG, "triggered CRSF param load");
        } else {
            s_next_load_tick = now + pdMS_TO_TICKS(100);
        }
    }

    /* Refresh the whole parameter tree once writes settle. The revision bump
     * at load completion makes the app refetch visibility/options. */
    if (s_param_refresh_due != 0 && !profile_running &&
        ble_tick_due(now, s_param_refresh_due)) {
        if (st.connected && st.device_info_ready && loaded && settings_active) {
            if (crsf_driver_trigger_param_load()) {
                ESP_LOGI(TAG, "refreshing CRSF params after write");
                s_param_refresh_due = 0;
                s_next_load_tick =
                    now + pdMS_TO_TICKS(BLE_PARAM_LOAD_RETRY_MS);
            } else {
                s_param_refresh_due = now + pdMS_TO_TICKS(150);
            }
        } else {
            s_param_refresh_due = 0;
        }
    }

    /* Ask the module for ELRS status once parsing is done; a pending write
     * would otherwise take a slot from the parameter tree loader. */
    if (st.connected && st.device_info_ready && loaded && settings_active &&
        !profile_running && ble_tick_due(now, s_next_status_tick)) {
        s_next_status_tick = now + pdMS_TO_TICKS(BLE_ELRS_STATUS_PERIOD_MS);
        (void)crsf_driver_request_elrs_status();
    }
}

static void ble_app_task(void *arg)
{
    (void)arg;
    while (1) {
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10));
        if (s_pause_req) {
            /* Acknowledge only when the task is idle, so ble_app_stop() can
             * delete it without a NimBLE call or protocol step in flight. */
            s_paused_ack = true;
            continue;
        }
        TickType_t now = xTaskGetTickCount();

        ble_evt_t ev;
        while (ble_evt_pop(&ev)) {
            ble_handle_event(&ev, now);
            now = xTaskGetTickCount();
        }

        ble_cmd_chunk_t chunk;
        while (ble_cmd_pop(&chunk)) {
            ble_process_cmd_chunk(&chunk);
        }

        now = xTaskGetTickCount();
        ble_pair_periodic(now);
        ble_periodic(now);

        if (s_connected && s_tlm_subscribed && !s_config_owned) {
            if (s_telemetry_now || ble_tick_due(now, s_next_telemetry_tick)) {
                s_telemetry_now = false;
                const bool ok = ble_send_telemetry();
                /* Back off when the link is congested so telemetry does not
                 * starve the MSYS mbufs needed for command responses. */
                const uint32_t period_ms =
                    ok ? BLE_TELEMETRY_PERIOD_MS : BLE_TELEMETRY_PERIOD_MS * 2u;
                s_next_telemetry_tick =
                    xTaskGetTickCount() + pdMS_TO_TICKS(period_ms);
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Initialization                                                            */
/* ------------------------------------------------------------------------- */

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_svc_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &s_cmd_uuid.u,
                .access_cb = ble_gatt_access_cb,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
                .val_handle = &s_cmd_val_handle,
            },
            {
                .uuid = &s_resp_uuid.u,
                .access_cb = ble_gatt_access_cb,
                .flags = BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &s_resp_val_handle,
            },
            {
                .uuid = &s_tlm_uuid.u,
                .access_cb = ble_gatt_access_cb,
                .flags = BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &s_tlm_val_handle,
            },
            { 0 },
        },
    },
    { 0 },
};

void ble_store_config_init(void);

static void ble_reset_session_state(void)
{
    memset(s_cmd_ring, 0, sizeof(s_cmd_ring));
    memset(s_evt_ring, 0, sizeof(s_evt_ring));
    s_cmd_head = s_cmd_tail = s_cmd_count = 0;
    s_evt_head = s_evt_tail = s_evt_count = 0;
    s_cmd_drops = 0;
    s_connected = false;
    s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
    ble_pair_reset_state();
    s_authenticated = false;
    s_has_token = false;
    memset(s_current_token, 0, sizeof(s_current_token));
    s_config_owned = false;
    s_resp_subscribed = false;
    s_tlm_subscribed = false;
    s_chunk_data_max = BLE_CHUNK_DATA_MAX;
    s_telemetry_now = false;
    s_last_ctrl_tick = 0;
    s_next_telemetry_tick = 0;
    s_next_load_tick = 0;
    s_next_status_tick = 0;
    s_param_refresh_due = 0;
    s_profile_apply_watched = false;
    s_cmd_val_handle = 0;
    s_resp_val_handle = 0;
    s_tlm_val_handle = 0;
    ble_reassembler_init(&s_cmd_reasm);
    ble_msg_id_init(&s_resp_msg_id);
    ble_msg_id_init(&s_tlm_msg_id);
}

esp_err_t ble_app_start(void)
{
    if (s_started) {
        return ESP_OK;
    }

    s_pause_req = false;
    s_paused_ack = false;
    s_synced = false;
    ble_reset_session_state();
    ble_auth_store_load();
    ble_name_store_load_or_init();

    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %s", esp_err_to_name(err));
        return err;
    }

    ble_hs_cfg.reset_cb = ble_on_reset;
    ble_hs_cfg.sync_cb = ble_on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;

    ble_svc_gap_init();
    ble_svc_gatt_init();

    int rc = ble_gatts_count_cfg(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "gatts_count_cfg failed: %d", rc);
        (void)nimble_port_deinit();
        return ESP_FAIL;
    }
    rc = ble_gatts_add_svcs(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "gatts_add_svcs failed: %d", rc);
        (void)nimble_port_deinit();
        return ESP_FAIL;
    }
    rc = ble_svc_gap_device_name_set(s_ble_name);
    if (rc != 0) {
        ESP_LOGW(TAG, "gap device name set failed: %d", rc);
    }

    ble_store_config_init();

    const BaseType_t ok =
        xTaskCreate(ble_app_task, "ble_app", BLE_APP_TASK_STACK, NULL,
                    BLE_APP_TASK_PRIO, &s_ble_task);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "BLE app task create failed");
        s_ble_task = NULL;
        (void)nimble_port_deinit();
        return ESP_ERR_NO_MEM;
    }

    nimble_port_freertos_init(ble_host_task);
    s_started = true;
    ESP_LOGI(TAG, "BLE GATT server started (%s), heap %lu", s_ble_name,
             (unsigned long)esp_get_free_heap_size());
    return ESP_OK;
}

esp_err_t ble_app_stop(void)
{
    if (!s_started) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "stopping BLE, heap %lu",
             (unsigned long)esp_get_free_heap_size());

    /* Quiesce the application task first: it may be inside a notify wait or
     * protocol handler that still calls into NimBLE. */
    if (s_ble_task != NULL) {
        s_paused_ack = false;
        s_pause_req = true;
        (void)xTaskNotifyGive(s_ble_task);
        bool acked = false;
        for (int i = 0; i < 200; i++) {
            if (s_paused_ack) {
                acked = true;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (!acked) {
            s_pause_req = false;
            ESP_LOGE(TAG, "BLE stop: app task did not pause");
            return ESP_ERR_TIMEOUT;
        }
    }

    /* Stop advertising before the host goes away; a phone connected during
     * the stop window would race the controller teardown. EALREADY/EDISABLED
     * simply mean we were connected or not synced yet. */
    int adv_rc = ble_gap_adv_stop();
    if (adv_rc != 0 && adv_rc != BLE_HS_EALREADY &&
        adv_rc != BLE_HS_EDISABLED) {
        ESP_LOGW(TAG, "adv stop failed: %d", adv_rc);
    }

    int rc = nimble_port_stop();
    if (rc != 0) {
        ESP_LOGE(TAG, "nimble_port_stop failed: %d", rc);
        s_pause_req = false;
        s_paused_ack = false;
        if (adv_rc == 0) {
            /* Resume advertising through the app task if we stopped it. */
            (void)ble_evt_push(BLE_EVT_ADV_RESTART, 0, 0, 0);
        }
        return ESP_FAIL;
    }

    /* The host task returns from nimble_port_run() once it services the stop
     * event, then deletes itself in nimble_port_freertos_deinit(). Give it a
     * moment before freeing the host structures it was using. */
    vTaskDelay(pdMS_TO_TICKS(20));
    esp_err_t err = nimble_port_deinit();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_deinit failed: %s", esp_err_to_name(err));
    }

    if (s_ble_task != NULL) {
        vTaskDelete(s_ble_task);
        s_ble_task = NULL;
    }
    s_pause_req = false;
    s_paused_ack = false;
    s_synced = false;
    ble_session_clear(false);
    ble_reset_session_state();
    s_started = false;

    ESP_LOGI(TAG, "BLE stopped, heap %lu",
             (unsigned long)esp_get_free_heap_size());
    return err;
}
