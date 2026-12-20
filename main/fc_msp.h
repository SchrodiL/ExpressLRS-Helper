#pragma once

/*
 * MSP-over-CRSF flight-controller mode reader.
 *
 * Pure C state machine with no FreeRTOS/ESP-IDF dependencies so it can be
 * exercised by the host tests. The bridge/driver integration is responsible
 * for:
 *   - starting a fetch (fc_msp_begin),
 *   - calling fc_msp_tick periodically,
 *   - taking each request frame when the module UART is idle
 *     (fc_msp_build_request + fc_msp_mark_request_sent),
 *   - feeding every valid CRSF MSP response frame (0x7B) to
 *     fc_msp_handle_response_frame.
 *
 * Requests are CRSF extended frames: [0xC8][len][0x7A][dest 0xC8][origin 0xEA]
 * [0x30][msp_size][cmd][payload...][CRC8-DVB-S2]. Responses arrive as 0x7B
 * frames with origin 0xC8 and destination 0xEA, containing MSP v1 chunks that
 * this module reassembles (including jumbo responses and BF box paging).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FC_MSP_MAX_MODES       40
#define FC_MSP_MAX_BOXES       128
#define FC_MSP_NAME_MAX        31
#define FC_MSP_VARIANT_MAX     8
#define FC_MSP_RX_MAP_MAX      16
#define FC_MSP_RESPONSE_MAX    1024
#define FC_MSP_REQUEST_MAX     64

/* MSP command IDs. */
#define FC_MSP_CMD_API_VERSION 1
#define FC_MSP_CMD_FC_VARIANT  2
#define FC_MSP_CMD_FC_VERSION  3
#define FC_MSP_CMD_MODE_RANGES 34
#define FC_MSP_CMD_RX_MAP      64
#define FC_MSP_CMD_BOXNAMES    116
#define FC_MSP_CMD_BOXIDS      119

typedef enum {
    FC_MSP_STATE_IDLE = 0,
    FC_MSP_STATE_RUNNING = 1,
    FC_MSP_STATE_DONE = 2,
    FC_MSP_STATE_FAILED = 3,
} fc_msp_state_t;

/* Values used for fc_msp_status_t.error and BLE FC fetch status reporting. */
enum {
    FC_MSP_ERR_NONE = 0,
    FC_MSP_ERR_TIMEOUT = 1,
    FC_MSP_ERR_BAD_RESPONSE = 2,
    FC_MSP_ERR_CANCELLED = 3,
    FC_MSP_ERR_LINK_LOST = 4,
};

typedef struct {
    fc_msp_state_t state;
    uint8_t error;
    uint8_t progress;          /* 0..100 */
    char variant[FC_MSP_VARIANT_MAX + 1]; /* "BTFL" / "INAV" */
    uint8_t variant_len;
    uint8_t fw_version[3];     /* major, minor, patch */
    uint8_t api_version[2];    /* major, minor */
    uint8_t rx_map_len;
    uint8_t rx_map[FC_MSP_RX_MAP_MAX];
    uint8_t mode_count;
} fc_msp_status_t;

typedef struct {
    uint8_t permanent_id;
    uint8_t aux_index;         /* 0 = AUX1 = CRSF CH5 */
    uint8_t start_step;        /* 25 us steps, 900 us base */
    uint8_t end_step;
    char name[FC_MSP_NAME_MAX + 1];
} fc_msp_mode_t;

/* Reset to IDLE. */
void fc_msp_reset(void);

/* Start a fresh fetch. Returns false if a fetch is already running. */
bool fc_msp_begin(uint32_t now_ms);

/* Cancel only an in-progress fetch (done/failed results are preserved). */
void fc_msp_cancel(uint8_t error);

/* Advance timeout/retry state. Call frequently (e.g. every bridge loop). */
void fc_msp_tick(uint32_t now_ms);

/* True when a request frame should be transmitted as soon as the bus is idle. */
bool fc_msp_wants_request(void);

/* Build the pending request CRSF frame. Does not change state. */
bool fc_msp_build_request(uint8_t *out, size_t cap, size_t *len_out);

/* Call right after the request frame was handed to the UART. */
void fc_msp_mark_request_sent(uint32_t now_ms);

/* Feed a complete, CRC-validated CRSF frame captured from the module bus
 * (sync byte normalized to 0xEA). Non-FC-MSP frames are ignored. */
void fc_msp_handle_response_frame(const uint8_t *frame, size_t len,
                                  uint32_t now_ms);

void fc_msp_get_status(fc_msp_status_t *out);
bool fc_msp_get_mode(uint8_t index, fc_msp_mode_t *out);

#ifdef __cplusplus
}
#endif
