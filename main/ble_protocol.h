#pragma once

/*
 * ELRS Helper BLE GATT protocol v1 (see docs/ble-protocol.md).
 *
 * Pure C codec: only <stdint.h>, <stdbool.h> and <stddef.h> are used here so
 * the code can be shared by firmware and host-side tests. No NimBLE/IDF types
 * leak into this module.
 *
 * Multi-byte integers are little-endian unless explicitly noted. CRSF wire
 * values inside WRITE_PARAM are the exception (big-endian) and are passed
 * through as opaque bytes.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_PROTO_VERSION             1
#define BLE_PROTO_MAX_FRAME           512
#define BLE_PROTO_HEADER_LEN          5
#define BLE_PROTO_CRC_LEN             2
#define BLE_PROTO_FRAME_OVERHEAD      (BLE_PROTO_HEADER_LEN + BLE_PROTO_CRC_LEN) /* 7 */
#define BLE_PROTO_MAX_PAYLOAD         502

#define BLE_CHUNK_MARKER              0xA5
#define BLE_CHUNK_HEADER_LEN          4
#define BLE_CHUNK_DATA_MAX            16
#define BLE_CHUNK_MAX_LEN             (BLE_CHUNK_HEADER_LEN + BLE_CHUNK_DATA_MAX) /* 20 */
/* Large chunks are opt-in per connection (PING payload with the requested
 * data size), capped at 128 data bytes; unnegotiated 16-byte chunks still work. */
#define BLE_CHUNK_DATA_MAX_LARGE      128
#define BLE_CHUNK_MAX_LEN_LARGE       (BLE_CHUNK_HEADER_LEN + BLE_CHUNK_DATA_MAX_LARGE) /* 132 */
#define BLE_CHUNK_MAX_COUNT           32 /* ceil(BLE_PROTO_MAX_FRAME / 16) */

/* ---- frame opcodes ---- */
#define BLE_OP_PING                   0x01
#define BLE_OP_GET_STATUS             0x02
#define BLE_OP_PAIR_STATE             0x04
#define BLE_OP_PAIR_REQUEST           0x05
#define BLE_OP_PAIR_CONFIRM           0x06
#define BLE_OP_PAIR_CANCEL            0x07
#define BLE_OP_PAIR_TOKEN_AUTH        0x08
#define BLE_OP_PAIR_UNPAIR            0x09
#define BLE_OP_PAIR_CLEAR             0x0A
#define BLE_OP_GET_THEME              0x0B
#define BLE_OP_GET_PAIRS              0x0C
#define BLE_OP_DELETE_PAIR            0x0D
#define BLE_OP_SET_BLE_NAME           0x0E
#define BLE_OP_ENTER_CONFIG           0x10
#define BLE_OP_EXIT_CONFIG            0x11
#define BLE_OP_GET_PARAM              0x20
#define BLE_OP_WRITE_PARAM            0x21
#define BLE_OP_RELOAD_PARAMS          0x22
#define BLE_OP_GET_UID                0x23
#define BLE_OP_SET_BIND_PHRASE        0x24
#define BLE_OP_SET_MODEL_ID           0x25
#define BLE_OP_GET_PROFILES           0x26
#define BLE_OP_SAVE_PROFILE           0x27
#define BLE_OP_APPLY_PROFILE          0x28
#define BLE_OP_PROFILE_STATUS         0x29
#define BLE_OP_FC_FETCH_START         0x30
#define BLE_OP_FC_FETCH_STATUS        0x31
#define BLE_OP_FC_GET_MODE            0x32

#define BLE_OP_PONG                   0x81
#define BLE_OP_STATUS                 0x82
#define BLE_OP_PAIR_STATE_RESP        0x84
#define BLE_OP_PAIR_REQUEST_RESP      0x85
#define BLE_OP_PAIR_CONFIRM_RESP      0x86
#define BLE_OP_PAIR_CANCEL_RESP       0x87
#define BLE_OP_PAIR_TOKEN_AUTH_RESP   0x88
#define BLE_OP_PAIR_UNPAIR_RESP       0x89
#define BLE_OP_PAIR_CLEAR_RESP        0x8A
#define BLE_OP_GET_THEME_RESP         0x8B
#define BLE_OP_GET_PAIRS_RESP         0x8C
#define BLE_OP_DELETE_PAIR_RESP       0x8D
#define BLE_OP_SET_BLE_NAME_RESP      0x8E
#define BLE_OP_CONFIG_ENTER_RESP      0x90
#define BLE_OP_CONFIG_EXIT_RESP       0x91
#define BLE_OP_PARAM_RESP             0xA0
#define BLE_OP_WRITE_RESP             0xA1
#define BLE_OP_RELOAD_RESP            0xA2
#define BLE_OP_GET_UID_RESP           0xA3
#define BLE_OP_SET_BIND_PHRASE_RESP   0xA4
#define BLE_OP_SET_MODEL_ID_RESP      0xA5
#define BLE_OP_PROFILES_RESP          0xA6
#define BLE_OP_SAVE_PROFILE_RESP      0xA7
#define BLE_OP_APPLY_PROFILE_RESP     0xA8
#define BLE_OP_PROFILE_STATUS_RESP    0xA9
#define BLE_OP_FC_FETCH_START_RESP    0xB0
#define BLE_OP_FC_FETCH_STATUS_RESP   0xB1
#define BLE_OP_FC_GET_MODE_RESP       0xB2
#define BLE_OP_TELEMETRY_EVENT        0xE0
#define BLE_OP_RESPONSE_BIT           0x80

/* ---- pairing / persistent authorisation (0x04..0x0A) ----
 * A phone pairs once with a random six-digit code shown on both screens.
 * The module physically confirms the code (PAIR_CONFIRM from the phone is
 * optional); the firmware then stores a random 128-bit token in NVS and
 * returns it to the phone. Reconnecting phones authenticate with that token
 * and never see the code again. Up to BLE_AUTH_MAX_PEERS phones may be
 * authorised per helper; the phone keeps one token per board address. */
#define BLE_PAIR_TOKEN_LEN            16
#define BLE_AUTH_MAX_PEERS            8
#define BLE_PAIR_CODE_MAX             999999u

enum {
    BLE_PAIR_OK = 0,
    BLE_PAIR_BAD_TOKEN = 1,
    BLE_PAIR_BUSY = 2,
    BLE_PAIR_FULL = 3,
    BLE_PAIR_BAD_ARGS = 4,
    BLE_PAIR_NO_SESSION = 5,
};

enum {
    BLE_PAIR_STATE_IDLE = 0,
    BLE_PAIR_STATE_WAIT = 1,
    BLE_PAIR_STATE_PAIRED = 2,
    BLE_PAIR_STATE_CANCELLED = 3,
    BLE_PAIR_STATE_TIMEOUT = 4,
    BLE_PAIR_STATE_CLEAR_WAIT = 5,
    BLE_PAIR_STATE_CLEAR_DONE = 6,
    BLE_PAIR_STATE_FULL = 7,
};

#define BLE_PAIR_FLAG_AUTHORIZED       (1u << 0)
#define BLE_PAIR_FLAG_APP_CONFIRMED    (1u << 1)
#define BLE_PAIR_FLAG_MODULE_CONFIRMED (1u << 2)
#define BLE_PAIR_FLAG_TOKEN_VALID      (1u << 3)

typedef struct {
    uint8_t status;            /* BLE_PAIR_* */
    uint8_t state;             /* BLE_PAIR_STATE_* */
    uint8_t flags;             /* BLE_PAIR_FLAG_* */
    uint8_t authorized_count;  /* phones stored on the helper (0..8) */
    uint32_t session;          /* pairing / clear session id */
    uint32_t code;             /* six-digit pairing code (0 for clear) */
    uint8_t token[BLE_PAIR_TOKEN_LEN]; /* valid when TOKEN_VALID is set */
} ble_pair_payload_t;

#define BLE_PAIR_PAYLOAD_LEN          28

/* ---- connection management (0x0C..0x0E) ----
 * Lists the phones remembered by the helper (with optional client labels),
 * removes one remembered phone, and renames the module's BLE device name. */
#define BLE_BLE_NAME_MAX              24
#define BLE_CLIENT_NAME_MAX           24
#define BLE_PEER_NAME_MAX             24
#define BLE_PEER_FLAG_CURRENT         (1u << 0)
#define BLE_DELETE_FLAG_LOCAL_REMOVED (1u << 0)
#define BLE_DELETE_RSP_LEN            3
#define BLE_NAME_RSP_HEADER_LEN       2

enum {
    BLE_MANAGE_OK = 0,
    BLE_MANAGE_AUTH_REQUIRED = 1,
    BLE_MANAGE_BAD_ARGS = 2,
    BLE_MANAGE_NOT_FOUND = 3,
    BLE_MANAGE_FAILED = 4,
};

typedef struct {
    uint8_t flags;             /* BLE_PEER_FLAG_* */
    uint32_t id;               /* FNV-1a fingerprint of the 16-byte token */
    uint8_t name_len;          /* 0..BLE_PEER_NAME_MAX */
    uint8_t name[BLE_PEER_NAME_MAX]; /* optional client label, not NUL padded */
} ble_peer_entry_t;

typedef struct {
    uint8_t status;            /* BLE_MANAGE_* */
    uint8_t count;             /* 0..BLE_AUTH_MAX_PEERS */
    uint8_t current_index;     /* 0..count-1 or 0xFF when none */
    uint8_t name_len;          /* current BLE name length, 0..BLE_BLE_NAME_MAX */
    char name[BLE_BLE_NAME_MAX];
    ble_peer_entry_t peers[BLE_AUTH_MAX_PEERS];
} ble_pairs_payload_t;

enum {
    BLE_CONFIG_ENTER_OK = 0,
    BLE_CONFIG_ENTER_AUTH_REQUIRED = 1,
    BLE_CONFIG_ENTER_BUSY = 2,
    BLE_CONFIG_ENTER_NO_MODULE = 3,
    BLE_CONFIG_ENTER_FAILED = 4,
};

enum {
    BLE_CONFIG_EXIT_OK = 0,
    BLE_CONFIG_EXIT_AUTH_REQUIRED = 1,
    BLE_CONFIG_EXIT_NOT_OWNER = 2,
    BLE_CONFIG_EXIT_FAILED = 3,
};

enum {
    BLE_PARAM_OK = 0,
    BLE_PARAM_AUTH_REQUIRED = 1,
    BLE_PARAM_NOT_CONFIG = 2,
    BLE_PARAM_NOT_LOADED = 3,
    BLE_PARAM_NOT_FOUND = 4,
    BLE_PARAM_BAD_ARGS = 5,
};

enum {
    BLE_WRITE_QUEUED = 0,
    BLE_WRITE_AUTH_REQUIRED = 1,
    BLE_WRITE_NOT_CONFIG = 2,
    BLE_WRITE_NOT_LOADED = 3,
    BLE_WRITE_NOT_FOUND = 4,
    BLE_WRITE_BAD_VALUE = 5,
    BLE_WRITE_TX_QUEUE_FULL = 6,
    BLE_WRITE_BAD_ARGS = 7,
};

enum {
    BLE_RELOAD_OK = 0,
    BLE_RELOAD_AUTH_REQUIRED = 1,
    BLE_RELOAD_NOT_CONFIG = 2,
    BLE_RELOAD_FAILED = 3,
};

/* ---- ELRS binding / UID (0x23, 0x24; ELRS 4.1+ modules) ---- */
#define BLE_BIND_PHRASE_MAX            16

enum {
    BLE_BINDING_OK = 0,
    BLE_BINDING_AUTH_REQUIRED = 1,
    BLE_BINDING_NOT_CONFIG = 2,
    BLE_BINDING_BAD_ARGS = 3,
    BLE_BINDING_QUEUE_FULL = 4,
};

typedef struct {
    uint8_t status;      /* BLE_BINDING_* */
    uint8_t uid_valid;   /* 1 when uid holds a value read from the module */
    uint8_t uid[6];
} ble_binding_uid_t;

/* ---- model ID select (0x25; ELRS Model Match uses 0..63) ---- */
#define BLE_MODEL_ID_MAX               63u

enum {
    BLE_MODEL_ID_OK = 0,
    BLE_MODEL_ID_AUTH_REQUIRED = 1,
    BLE_MODEL_ID_NOT_CONFIG = 2,
    BLE_MODEL_ID_BAD_ARGS = 3,
    BLE_MODEL_ID_FAILED = 4,
};

/* ---- parameter profile slots (0x26..0x29) ----
 * Three slots stored on the helper in NVS and shared with the physical UI's
 * Profiles pages. Each slot holds a name/label-keyed snapshot of the module's
 * numeric and SELECT parameters. */
#define BLE_PROFILE_SLOTS              3
#define BLE_PROFILE_DEVICE_MAX         23
#define BLE_PROFILE_MAX_FIELDS         64

enum {
    BLE_PROFILE_LIST_OK = 0,
    BLE_PROFILE_LIST_AUTH_REQUIRED = 1,
    BLE_PROFILE_LIST_NOT_CONFIG = 2,
    BLE_PROFILE_LIST_BAD_ARGS = 3,
};

enum {
    BLE_PROFILE_SAVE_OK = 0,
    BLE_PROFILE_SAVE_AUTH_REQUIRED = 1,
    BLE_PROFILE_SAVE_NOT_CONFIG = 2,
    BLE_PROFILE_SAVE_BAD_ARGS = 3,
    BLE_PROFILE_SAVE_NOT_LOADED = 4,
    BLE_PROFILE_SAVE_EMPTY = 5,
    BLE_PROFILE_SAVE_STORAGE_ERROR = 6,
    BLE_PROFILE_SAVE_BUSY = 7,
};

enum {
    BLE_PROFILE_APPLY_OK = 0,
    BLE_PROFILE_APPLY_AUTH_REQUIRED = 1,
    BLE_PROFILE_APPLY_NOT_CONFIG = 2,
    BLE_PROFILE_APPLY_BAD_ARGS = 3,
    BLE_PROFILE_APPLY_NOT_LOADED = 4,
    BLE_PROFILE_APPLY_EMPTY = 5,
    BLE_PROFILE_APPLY_BUSY = 6,
    BLE_PROFILE_APPLY_FAILED = 7,
};

enum {
    BLE_PROFILE_STATE_IDLE = 0,
    BLE_PROFILE_STATE_RUNNING = 1,
    BLE_PROFILE_STATE_DONE = 2,
    BLE_PROFILE_STATE_FAILED = 3,
};

enum {
    BLE_PROFILE_ERR_NONE = 0,
    BLE_PROFILE_ERR_EMPTY = 1,
    BLE_PROFILE_ERR_NOT_LOADED = 2,
    BLE_PROFILE_ERR_DISCONNECTED = 3,
    BLE_PROFILE_ERR_RELOAD_TIMEOUT = 4,
    BLE_PROFILE_ERR_APPLY_ERROR = 5,
    BLE_PROFILE_ERR_CANCELLED = 6,
    BLE_PROFILE_ERR_BUSY = 7,
};

typedef struct {
    uint8_t status;      /* BLE_PROFILE_LIST_* */
    uint8_t slot_count;  /* BLE_PROFILE_SLOTS */
    uint8_t occupied[BLE_PROFILE_SLOTS];  /* 0 or 1 */
    uint8_t model[BLE_PROFILE_SLOTS];     /* model ID at save time */
    uint8_t count[BLE_PROFILE_SLOTS];     /* stored parameter entries */
    uint8_t device_len[BLE_PROFILE_SLOTS];
    char device[BLE_PROFILE_SLOTS][BLE_PROFILE_DEVICE_MAX + 1];
} ble_profiles_payload_t;

typedef struct {
    uint8_t status;      /* BLE_PROFILE_APPLY_* / PROFILE_STATUS reply status */
    uint8_t state;       /* BLE_PROFILE_STATE_* */
    uint8_t error;       /* BLE_PROFILE_ERR_* */
    uint8_t processed;
    uint8_t total;
} ble_profile_status_payload_t;

/* ---- flight-controller mode fetch (0x30..0x32) ---- */
enum {
    BLE_FC_OK = 0,
    BLE_FC_AUTH_REQUIRED = 1,
    BLE_FC_BAD_ARGS = 2,
    BLE_FC_NOT_MONITOR = 3,
    BLE_FC_NO_MODULE = 4,
    BLE_FC_NO_LINK = 5,
    BLE_FC_BUSY = 6,
    BLE_FC_NOT_READY = 7,
    BLE_FC_BAD_INDEX = 8,
    BLE_FC_FAILED = 9,
};

/* fetch_state values (mirror fc_msp_state_t). */
#define BLE_FC_STATE_IDLE      0
#define BLE_FC_STATE_RUNNING   1
#define BLE_FC_STATE_DONE      2
#define BLE_FC_STATE_FAILED    3

/* fetch_error values (mirror FC_MSP_ERR_*). */
#define BLE_FC_ERR_NONE          0
#define BLE_FC_ERR_TIMEOUT       1
#define BLE_FC_ERR_BAD_RESPONSE  2
#define BLE_FC_ERR_CANCELLED     3
#define BLE_FC_ERR_LINK_LOST     4

#define BLE_FC_VARIANT_MAX     8
#define BLE_FC_RX_MAP_MAX      16
#define BLE_FC_NAME_MAX        31

/* ---- PONG / capabilities ---- */
#define BLE_CAP_TELEMETRY_NOTIFY      (1u << 0)
#define BLE_CAP_PARAM_READ            (1u << 1)
#define BLE_CAP_PARAM_WRITE           (1u << 2)
#define BLE_CAP_CONFIG_MODE_REQUEST   (1u << 3)
#define BLE_CAP_RELOAD_PARAMS         (1u << 4)
#define BLE_CAP_FC_MODES              (1u << 5)
#define BLE_CAP_LARGE_CHUNKS          (1u << 6)
#define BLE_CAP_MODEL_ID_WRITE        (1u << 7)
#define BLE_CAP_PROFILES              (1u << 8)
#define BLE_CAP_PAIRING               (1u << 9)
#define BLE_CAP_MANAGE                (1u << 10)
#define BLE_CAP_ALL                   (0x07FFu)

typedef struct {
    uint8_t protocol_version;
    uint8_t fw_major;
    uint8_t fw_minor;
    uint8_t fw_patch;
    uint16_t capabilities;
    uint8_t mode;
} ble_pong_payload_t;

/* ---- active theme (0x0B) ---- */
#define BLE_THEME_PAYLOAD_LEN         16

typedef struct {
    uint16_t bg;
    uint16_t panel;
    uint16_t accent;
    uint16_t alert;
    uint16_t text;
    uint16_t text_dim;
    uint8_t ui_style;     /* 0 classic, 1 ELRS */
    uint8_t anim_speed;   /* percent, 25..250 */
    uint8_t anim_curve;   /* 0..4 */
    uint8_t reserved;
} ble_theme_payload_t;

/* ---- STATUS / flags ---- */
#define BLE_STATUS_MODULE_ID               0xEEu
#define BLE_STATUS_NAME_MAX                31
#define BLE_STATUS_MESSAGE_MAX             23

#define BLE_STATUS_FLAG_MODULE_CONNECTED   (1u << 0)
#define BLE_STATUS_FLAG_DEVICE_INFO_READY  (1u << 1)
#define BLE_STATUS_FLAG_PARAMS_LOADED      (1u << 2)
#define BLE_STATUS_FLAG_ELRS_VALID         (1u << 3)
#define BLE_STATUS_FLAG_ELRS_CONNECTED     (1u << 4)
#define BLE_STATUS_FLAG_ELRS_ARMED         (1u << 5)
#define BLE_STATUS_FLAG_ELRS_MODEL_MISMATCH (1u << 6)
#define BLE_STATUS_FLAG_BLE_OWNS_CONFIG    (1u << 7)

typedef struct {
    uint8_t mode;
    uint8_t flags;
    uint8_t param_count;
    uint8_t device_id;
    uint32_t param_revision;
    uint32_t uptime_ms;
    uint8_t fw_major;
    uint8_t fw_minor;
    uint8_t fw_patch;
    uint8_t module_name_len;
    char module_name[BLE_STATUS_NAME_MAX + 1];
    uint8_t elrs_message_len;
    char elrs_message[BLE_STATUS_MESSAGE_MAX + 1];
} ble_status_payload_t;

/* ---- parameter descriptor ---- */
#define BLE_PARAM_TYPE_MASK            0x7Fu
#define BLE_PARAM_HIDDEN_FLAG          0x80u
#define BLE_PARAM_NAME_MAX             31
#define BLE_PARAM_UNIT_MAX             16
#define BLE_PARAM_TEXT_MAX             320
#define BLE_PARAM_VALUE_MAX            57

/* CRSF field type values embedded in the descriptor type byte. */
enum {
    BLE_PARAM_TYPE_UINT8 = 0,
    BLE_PARAM_TYPE_INT8 = 1,
    BLE_PARAM_TYPE_UINT16 = 2,
    BLE_PARAM_TYPE_INT16 = 3,
    BLE_PARAM_TYPE_UINT32 = 4,
    BLE_PARAM_TYPE_INT32 = 5,
    BLE_PARAM_TYPE_UINT64 = 6,
    BLE_PARAM_TYPE_INT64 = 7,
    BLE_PARAM_TYPE_FLOAT = 8,
    BLE_PARAM_TYPE_SELECT = 9,
    BLE_PARAM_TYPE_STRING = 10,
    BLE_PARAM_TYPE_FOLDER = 11,
    BLE_PARAM_TYPE_INFO = 12,
    BLE_PARAM_TYPE_COMMAND = 13,
    BLE_PARAM_TYPE_BACK = 14,
    BLE_PARAM_TYPE_DEVICE = 15,
    BLE_PARAM_TYPE_DEVICE_FOLDER = 16,
};

typedef struct {
    uint8_t status;            /* 0 on success; parsed from payload[0] */
    uint8_t device_id;
    uint8_t field_id;
    uint8_t parent;
    uint8_t type;              /* CRSF type byte: bits 0..6 type, bit7 hidden */
    uint8_t decimals;
    uint8_t string_max_len;
    int32_t step;
    uint32_t value;            /* raw union value */
    int32_t min;
    int32_t max;
    int32_t default_value;
    float float_value;
    float float_min;
    float float_max;
    float float_default;
    uint8_t name_len;
    char name[BLE_PARAM_NAME_MAX + 1];
    uint8_t unit_len;
    char unit[BLE_PARAM_UNIT_MAX + 1];
    uint16_t text_len;
    char text[BLE_PARAM_TEXT_MAX + 1];
} ble_param_descriptor_t;

typedef struct {
    uint8_t device_id;
    uint8_t field_id;
    uint16_t value_len;
    uint8_t value[BLE_PARAM_VALUE_MAX];
} ble_write_param_request_t;

/* ---- telemetry event 0xE0 (128 bytes) ---- */
#define BLE_TELEMETRY_PAYLOAD_LEN      128
#define BLE_TELEMETRY_CHANNELS         16
#define BLE_TELEMETRY_ELRS_MSG_LEN     24 /* field size, NUL padded; max 23 chars */
#define BLE_TELEMETRY_FLIGHT_MODE_LEN  16 /* field size, NUL padded; max 15 chars */

#define BLE_TLM_FLAG_LINK_VALID        (1u << 0)
#define BLE_TLM_FLAG_ELRS_VALID        (1u << 1)
#define BLE_TLM_FLAG_BATTERY_VALID     (1u << 2)
#define BLE_TLM_FLAG_GPS_VALID         (1u << 3)
#define BLE_TLM_FLAG_ATTITUDE_VALID    (1u << 4)
#define BLE_TLM_FLAG_FLIGHT_MODE_VALID (1u << 5)
#define BLE_TLM_FLAG_CHANNELS_VALID    (1u << 6)
#define BLE_TLM_FLAG_MODULE_CONNECTED  (1u << 7)

#define BLE_ELRS_FLAG_CONNECTED        (1u << 0)
#define BLE_ELRS_FLAG_ARMED            (1u << 1)
#define BLE_ELRS_FLAG_MODEL_MISMATCH   (1u << 2)

/* Byte 126 of the telemetry payload: receiver Model ID read from the RX
 * CRSF parameter "Model Id" (0..254, 0xFE = Off, 0xFF = unknown). */
#define BLE_TELEMETRY_RX_MODEL_ID_UNKNOWN 0xFFu
#define BLE_TELEMETRY_RX_MODEL_ID_OFF     0xFEu

typedef struct {
    uint8_t flags;
    uint8_t mode;
    uint8_t elrs_flags;
    uint32_t uptime_ms;
    uint8_t uplink_rssi1;
    uint8_t uplink_rssi2;
    uint8_t uplink_lq;
    int8_t uplink_snr;
    uint8_t active_antenna;
    uint8_t rf_mode;
    uint8_t tx_power;
    uint8_t downlink_rssi;
    uint8_t downlink_lq;
    int8_t downlink_snr;
    uint16_t pkts_good;
    uint8_t pkts_bad;
    char elrs_message[BLE_TELEMETRY_ELRS_MSG_LEN];
    int16_t battery_voltage_dv;
    int16_t battery_current_da;
    uint32_t battery_capacity_mah;
    uint8_t battery_remaining_pct;
    uint8_t battery_cell_count;
    int32_t gps_latitude;
    int32_t gps_longitude;
    uint16_t gps_groundspeed;
    uint16_t gps_heading;
    uint16_t gps_altitude;
    uint8_t gps_satellites;
    int16_t attitude_pitch;
    int16_t attitude_roll;
    int16_t attitude_yaw;
    char flight_mode[BLE_TELEMETRY_FLIGHT_MODE_LEN];
    uint16_t channels[BLE_TELEMETRY_CHANNELS];
    uint8_t rx_model_id;
} ble_telemetry_payload_t;

/* ---- FC fetch status/mode payloads ---- */
typedef struct {
    uint8_t status;            /* BLE_FC_* */
    uint8_t fetch_state;       /* BLE_FC_STATE_* */
    uint8_t fetch_error;       /* BLE_FC_ERR_* */
    uint8_t progress;          /* 0..100 */
    uint8_t variant_len;
    char variant[BLE_FC_VARIANT_MAX + 1];
    uint8_t fw_version[3];     /* BF/INAV: major, minor, patch */
    uint8_t api_version[2];    /* API major, minor */
    uint8_t mode_count;
    uint8_t rx_map_len;
    uint8_t rx_map[BLE_FC_RX_MAP_MAX];
} ble_fc_fetch_status_t;

typedef struct {
    uint8_t status;            /* BLE_FC_* */
    uint8_t index;
    uint8_t mode_count;
    uint8_t permanent_id;
    uint8_t aux_index;         /* 0 = AUX1 = CRSF CH5 */
    uint8_t start_step;
    uint8_t end_step;
    uint8_t name_len;
    char name[BLE_FC_NAME_MAX + 1];
} ble_fc_mode_t;

/* ---- CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, xorout 0 ---- */
uint16_t ble_crc16_ccitt_false(const uint8_t *data, size_t len);

/* ---- logical frame ---- */
typedef struct {
    uint8_t version;
    uint8_t opcode;
    uint8_t seq;
    uint16_t payload_len;
    const uint8_t *payload; /* points into the decoded buffer */
} ble_frame_t;

/* Returns total frame length (7 + payload_len), or 0 on error. */
size_t ble_frame_encode(uint8_t opcode, uint8_t seq, const uint8_t *payload,
                        size_t payload_len, uint8_t *out, size_t out_cap);
bool ble_frame_decode(const uint8_t *buf, size_t len, ble_frame_t *out);

/* ---- chunk transport ---- */
typedef struct {
    uint8_t msg_id;   /* 1..255 */
    uint8_t index;    /* 0..count-1 */
    uint8_t count;    /* 1..255 */
    uint8_t data_len; /* <= 128 (16 unless large chunks were negotiated) */
    const uint8_t *data;
} ble_chunk_t;

size_t ble_chunk_count_for_frame(size_t frame_len);
/* Chunk count with an explicit data payload size (1..128), or 0 if invalid. */
size_t ble_chunk_count_for_frame_ex(size_t frame_len, size_t data_max);
size_t ble_chunk_encode(uint8_t msg_id, uint8_t index, uint8_t count,
                        const uint8_t *data, size_t data_len,
                        uint8_t *out, size_t out_cap);
bool ble_chunk_decode(const uint8_t *chunk, size_t len, ble_chunk_t *out);

/*
 * One reassembler instance belongs to exactly one direction/characteristic:
 * command RX, response RX or telemetry RX each need their own state object.
 */
typedef struct {
    bool active;
    uint8_t msg_id;
    uint8_t count;
    uint32_t received_mask;
    uint8_t chunk_len[BLE_CHUNK_MAX_COUNT];
    uint16_t chunk_off[BLE_CHUNK_MAX_COUNT];
    uint16_t staged_len;
    uint16_t len;
    uint8_t staging[BLE_PROTO_MAX_FRAME];
    uint8_t buf[BLE_PROTO_MAX_FRAME];
} ble_reassembler_t;

typedef enum {
    BLE_REASM_IGNORED = 0,  /* invalid/duplicate chunk, nothing changed */
    BLE_REASM_PROGRESS,     /* chunk stored, frame incomplete */
    BLE_REASM_COMPLETE,     /* frame ready in r->buf, length r->len */
} ble_reasm_result_t;

void ble_reassembler_init(ble_reassembler_t *r);
void ble_reassembler_reset(ble_reassembler_t *r);
ble_reasm_result_t ble_reassembler_feed(ble_reassembler_t *r,
                                        const uint8_t *chunk, size_t chunk_len);

/* Separate outgoing message-id counters (response and telemetry). */
typedef struct {
    uint8_t next_msg_id;
} ble_msg_id_t;

void ble_msg_id_init(ble_msg_id_t *id);
uint8_t ble_msg_id_next(ble_msg_id_t *id); /* returns 1..255, wraps 255 -> 1 */

/* ---- payload builders / parsers ---- */
size_t ble_build_pong(const ble_pong_payload_t *p, uint8_t *out, size_t cap);
bool ble_parse_pong(const uint8_t *payload, size_t len, ble_pong_payload_t *out);

size_t ble_build_status(const ble_status_payload_t *s, uint8_t *out, size_t cap);
bool ble_parse_status(const uint8_t *payload, size_t len, ble_status_payload_t *out);

size_t ble_build_pair_state(const ble_pair_payload_t *p, uint8_t *out, size_t cap);
bool ble_parse_pair_state(const uint8_t *payload, size_t len, ble_pair_payload_t *out);
uint32_t ble_token_id(const uint8_t token[BLE_PAIR_TOKEN_LEN]);
size_t ble_build_pair_request_name(const uint8_t *name, uint8_t name_len,
                                   uint8_t *out, size_t cap);
bool ble_parse_pair_request_name(const uint8_t *payload, size_t len,
                                 uint8_t *name_out, uint8_t *name_len_out);
size_t ble_build_delete_pair_request(uint32_t id, uint8_t *out, size_t cap);
bool ble_parse_delete_pair_request(const uint8_t *payload, size_t len,
                                   uint32_t *id_out);
size_t ble_build_pairs_response(const ble_pairs_payload_t *p, uint8_t *out, size_t cap);
bool ble_parse_pairs_response(const uint8_t *payload, size_t len,
                              ble_pairs_payload_t *out);
size_t ble_build_delete_pair_response(uint8_t status, uint8_t count, uint8_t flags,
                                      uint8_t *out, size_t cap);
bool ble_parse_delete_pair_response(const uint8_t *payload, size_t len,
                                    uint8_t *status_out, uint8_t *count_out,
                                    uint8_t *flags_out);
size_t ble_build_ble_name_response(uint8_t status, const uint8_t *name,
                                   uint8_t name_len, uint8_t *out, size_t cap);
bool ble_parse_ble_name_response(const uint8_t *payload, size_t len,
                                 uint8_t *status_out, uint8_t *name_out,
                                 uint8_t *name_len_out);
size_t ble_build_pair_token_request(const uint8_t token[BLE_PAIR_TOKEN_LEN],
                                    uint8_t *out, size_t cap);
bool ble_parse_pair_token_request(const uint8_t *payload, size_t len,
                                  uint8_t token_out[BLE_PAIR_TOKEN_LEN]);
size_t ble_build_pair_session_request(uint32_t session, uint8_t *out, size_t cap);
bool ble_parse_pair_session_request(const uint8_t *payload, size_t len,
                                    uint32_t *session_out);
size_t ble_build_theme(const ble_theme_payload_t *t, uint8_t *out, size_t cap);
bool ble_parse_theme(const uint8_t *payload, size_t len, ble_theme_payload_t *out);

size_t ble_build_config_enter_response(uint8_t status, uint8_t *out, size_t cap);
bool ble_parse_config_enter_response(const uint8_t *payload, size_t len, uint8_t *status_out);
size_t ble_build_config_exit_response(uint8_t status, uint8_t *out, size_t cap);
bool ble_parse_config_exit_response(const uint8_t *payload, size_t len, uint8_t *status_out);

size_t ble_build_get_param_request(uint8_t device_id, uint8_t field_id,
                                   uint8_t *out, size_t cap);
bool ble_parse_get_param_request(const uint8_t *payload, size_t len,
                                 uint8_t *device_id_out, uint8_t *field_id_out);

size_t ble_build_param_descriptor(const ble_param_descriptor_t *d,
                                  uint8_t *out, size_t cap);
size_t ble_build_param_response_status(uint8_t status, uint8_t *out, size_t cap);
bool ble_parse_param_response(const uint8_t *payload, size_t len,
                              ble_param_descriptor_t *out);

size_t ble_build_write_param_request(uint8_t device_id, uint8_t field_id,
                                     const uint8_t *value, size_t value_len,
                                     uint8_t *out, size_t cap);
bool ble_parse_write_param_request(const uint8_t *payload, size_t len,
                                   ble_write_param_request_t *out);
size_t ble_build_write_response(uint8_t status, uint8_t *out, size_t cap);
bool ble_parse_write_response(const uint8_t *payload, size_t len, uint8_t *status_out);

size_t ble_build_reload_response(uint8_t status, uint8_t *out, size_t cap);
bool ble_parse_reload_response(const uint8_t *payload, size_t len, uint8_t *status_out);

size_t ble_build_telemetry(const ble_telemetry_payload_t *t, uint8_t *out, size_t cap);
bool ble_parse_telemetry(const uint8_t *payload, size_t len,
                         ble_telemetry_payload_t *out);

size_t ble_build_profile_slot_request(uint8_t slot, uint8_t *out, size_t cap);
bool ble_parse_profile_slot_request(const uint8_t *payload, size_t len,
                                    uint8_t *slot_out);
size_t ble_build_profiles_response(const ble_profiles_payload_t *p,
                                   uint8_t *out, size_t cap);
bool ble_parse_profiles_response(const uint8_t *payload, size_t len,
                                 ble_profiles_payload_t *out);
size_t ble_build_profile_save_response(uint8_t status, uint8_t *out, size_t cap);
bool ble_parse_profile_save_response(const uint8_t *payload, size_t len,
                                     uint8_t *status_out);
size_t ble_build_profile_apply_response(uint8_t status, uint8_t *out, size_t cap);
bool ble_parse_profile_apply_response(const uint8_t *payload, size_t len,
                                      uint8_t *status_out);
size_t ble_build_profile_status_response(const ble_profile_status_payload_t *s,
                                         uint8_t *out, size_t cap);
bool ble_parse_profile_status_response(const uint8_t *payload, size_t len,
                                       ble_profile_status_payload_t *out);

size_t ble_build_fc_fetch_start_response(uint8_t status, uint8_t *out, size_t cap);
bool ble_parse_fc_fetch_start_response(const uint8_t *payload, size_t len,
                                       uint8_t *status_out);
size_t ble_build_fc_fetch_status_response(const ble_fc_fetch_status_t *s,
                                          uint8_t *out, size_t cap);
bool ble_parse_fc_fetch_status_response(const uint8_t *payload, size_t len,
                                        ble_fc_fetch_status_t *out);
size_t ble_build_fc_get_mode_request(uint8_t index, uint8_t *out, size_t cap);
bool ble_parse_fc_get_mode_request(const uint8_t *payload, size_t len,
                                   uint8_t *index_out);
size_t ble_build_fc_mode_response(const ble_fc_mode_t *m, uint8_t *out, size_t cap);
bool ble_parse_fc_mode_response(const uint8_t *payload, size_t len,
                                ble_fc_mode_t *out);

#ifdef __cplusplus
}
#endif
