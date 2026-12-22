#include "ble_protocol.h"

#include <string.h>

/* ------------------------------------------------------------------------- */
/* Little-endian and string helpers                                          */
/* ------------------------------------------------------------------------- */

static uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t float_to_u32(float f)
{
    uint32_t bits = 0;
    memcpy(&bits, &f, sizeof(bits));
    return bits;
}

static float u32_to_float(uint32_t bits)
{
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

static size_t bounded_strlen(const char *s, size_t max_len)
{
    if (!s) {
        return 0;
    }
    size_t n = 0;
    while (n < max_len && s[n] != '\0') {
        n++;
    }
    return n;
}

static void copy_fixed_string(char *dst, size_t dst_size,
                              const uint8_t *src, size_t field_len)
{
    if (!dst || dst_size == 0) {
        return;
    }
    size_t max_chars = dst_size - 1;
    if (max_chars > field_len) {
        max_chars = field_len;
    }
    size_t n = 0;
    if (src) {
        while (n < max_chars && src[n] != 0) {
            n++;
        }
        if (n > 0) {
            memcpy(dst, src, n);
        }
    }
    dst[n] = '\0';
}

static void copy_padded_bytes(uint8_t *dst, size_t field_len,
                              const char *src, size_t max_chars)
{
    memset(dst, 0, field_len);
    if (!src) {
        return;
    }
    size_t n = bounded_strlen(src, max_chars);
    if (n > field_len) {
        n = field_len;
    }
    if (n > 0) {
        memcpy(dst, src, n);
    }
}

static size_t build_u8(uint8_t value, uint8_t *out, size_t cap)
{
    if (!out || cap < 1) {
        return 0;
    }
    out[0] = value;
    return 1;
}

static bool parse_u8(const uint8_t *payload, size_t len, uint8_t *out)
{
    if (!payload || !out || len != 1) {
        return false;
    }
    *out = payload[0];
    return true;
}

/* ------------------------------------------------------------------------- */
/* CRC-16/CCITT-FALSE                                                        */
/* ------------------------------------------------------------------------- */

uint16_t ble_crc16_ccitt_false(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFFu;
    if (!data) {
        return crc;
    }
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (int bit = 0; bit < 8; bit++) {
            if (crc & 0x8000u) {
                crc = (uint16_t)((crc << 1) ^ 0x1021u);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
    }
    return crc;
}

/* ------------------------------------------------------------------------- */
/* Frame encoding / decoding                                                 */
/* ------------------------------------------------------------------------- */

size_t ble_frame_encode(uint8_t opcode, uint8_t seq, const uint8_t *payload,
                        size_t payload_len, uint8_t *out, size_t out_cap)
{
    if (!out || (payload_len > 0 && !payload)) {
        return 0;
    }
    if (payload_len > BLE_PROTO_MAX_PAYLOAD) {
        return 0;
    }
    const size_t total = BLE_PROTO_FRAME_OVERHEAD + payload_len;
    if (total > BLE_PROTO_MAX_FRAME || out_cap < total) {
        return 0;
    }
    out[0] = BLE_PROTO_VERSION;
    out[1] = opcode;
    out[2] = seq;
    wr_u16(&out[3], (uint16_t)payload_len);
    if (payload_len > 0) {
        memcpy(&out[5], payload, payload_len);
    }
    const uint16_t crc = ble_crc16_ccitt_false(out, BLE_PROTO_HEADER_LEN + payload_len);
    wr_u16(&out[BLE_PROTO_HEADER_LEN + payload_len], crc);
    return total;
}

bool ble_frame_decode(const uint8_t *buf, size_t len, ble_frame_t *out)
{
    if (!buf || !out || len < BLE_PROTO_FRAME_OVERHEAD || len > BLE_PROTO_MAX_FRAME) {
        return false;
    }
    if (buf[0] != BLE_PROTO_VERSION) {
        return false;
    }
    const uint16_t payload_len = rd_u16(&buf[3]);
    if (payload_len > BLE_PROTO_MAX_PAYLOAD) {
        return false;
    }
    if ((size_t)payload_len + BLE_PROTO_FRAME_OVERHEAD != len) {
        return false;
    }
    const uint16_t crc_calc =
        ble_crc16_ccitt_false(buf, BLE_PROTO_HEADER_LEN + (size_t)payload_len);
    const uint16_t crc_wire = rd_u16(&buf[BLE_PROTO_HEADER_LEN + payload_len]);
    if (crc_calc != crc_wire) {
        return false;
    }
    out->version = buf[0];
    out->opcode = buf[1];
    out->seq = buf[2];
    out->payload_len = payload_len;
    out->payload = &buf[BLE_PROTO_HEADER_LEN];
    return true;
}

/* ------------------------------------------------------------------------- */
/* Chunk transport                                                           */
/* ------------------------------------------------------------------------- */

size_t ble_chunk_count_for_frame_ex(size_t frame_len, size_t data_max)
{
    if (frame_len == 0 || frame_len > BLE_PROTO_MAX_FRAME ||
        data_max == 0 || data_max > BLE_CHUNK_DATA_MAX_LARGE) {
        return 0;
    }
    const size_t count = (frame_len + data_max - 1) / data_max;
    return count > BLE_CHUNK_MAX_COUNT ? 0 : count;
}

size_t ble_chunk_count_for_frame(size_t frame_len)
{
    return ble_chunk_count_for_frame_ex(frame_len, BLE_CHUNK_DATA_MAX);
}

size_t ble_chunk_encode(uint8_t msg_id, uint8_t index, uint8_t count,
                        const uint8_t *data, size_t data_len,
                        uint8_t *out, size_t out_cap)
{
    if (!out || msg_id == 0 || count == 0 || count > BLE_CHUNK_MAX_COUNT ||
        index >= count || data_len > BLE_CHUNK_DATA_MAX_LARGE ||
        (data_len > 0 && !data)) {
        return 0;
    }
    const size_t total = BLE_CHUNK_HEADER_LEN + data_len;
    if (out_cap < total) {
        return 0;
    }
    out[0] = BLE_CHUNK_MARKER;
    out[1] = msg_id;
    out[2] = index;
    out[3] = count;
    if (data_len > 0) {
        memcpy(&out[BLE_CHUNK_HEADER_LEN], data, data_len);
    }
    return total;
}

bool ble_chunk_decode(const uint8_t *chunk, size_t len, ble_chunk_t *out)
{
    if (!chunk || !out || len < BLE_CHUNK_HEADER_LEN || len > BLE_CHUNK_MAX_LEN_LARGE) {
        return false;
    }
    if (chunk[0] != BLE_CHUNK_MARKER) {
        return false;
    }
    const uint8_t msg_id = chunk[1];
    const uint8_t index = chunk[2];
    const uint8_t count = chunk[3];
    if (msg_id == 0 || count == 0 || index >= count) {
        return false;
    }
    out->msg_id = msg_id;
    out->index = index;
    out->count = count;
    out->data_len = (uint8_t)(len - BLE_CHUNK_HEADER_LEN);
    out->data = &chunk[BLE_CHUNK_HEADER_LEN];
    return true;
}

void ble_reassembler_init(ble_reassembler_t *r)
{
    if (!r) {
        return;
    }
    memset(r, 0, sizeof(*r));
}

void ble_reassembler_reset(ble_reassembler_t *r)
{
    if (!r) {
        return;
    }
    r->active = false;
    r->msg_id = 0;
    r->count = 0;
    r->received_mask = 0;
    r->staged_len = 0;
    r->len = 0;
}

ble_reasm_result_t ble_reassembler_feed(ble_reassembler_t *r,
                                        const uint8_t *chunk, size_t chunk_len)
{
    ble_chunk_t c;
    if (!r || !chunk || !ble_chunk_decode(chunk, chunk_len, &c)) {
        return BLE_REASM_IGNORED;
    }
    if (c.count > BLE_CHUNK_MAX_COUNT ||
        c.data_len > BLE_CHUNK_DATA_MAX_LARGE) {
        return BLE_REASM_IGNORED;
    }

    if (!r->active || r->msg_id != c.msg_id || r->count != c.count) {
        /* New frame (or a mismatched header): drop any old partial frame and
         * restart reassembly at this chunk, as required by the protocol. */
        r->active = true;
        r->msg_id = c.msg_id;
        r->count = c.count;
        r->received_mask = 0;
        r->staged_len = 0;
        r->len = 0;
    }

    const uint32_t bit = (uint32_t)1u << c.index;
    if (r->received_mask & bit) {
        return BLE_REASM_IGNORED; /* duplicate chunk index */
    }
    if ((size_t)r->staged_len + c.data_len > BLE_PROTO_MAX_FRAME) {
        return BLE_REASM_IGNORED; /* total payload exceeds the frame limit */
    }

    r->chunk_off[c.index] = r->staged_len;
    r->chunk_len[c.index] = c.data_len;
    if (c.data_len > 0) {
        memcpy(&r->staging[r->staged_len], c.data, c.data_len);
    }
    r->staged_len = (uint16_t)(r->staged_len + c.data_len);
    r->received_mask |= bit;

    const uint32_t needed =
        (c.count == 32u) ? 0xFFFFFFFFu : (((uint32_t)1u << c.count) - 1u);
    if (r->received_mask != needed) {
        return BLE_REASM_PROGRESS;
    }

    /* Chunks may arrive out of order and the last chunk of a frame may be
     * shorter, so concatenate them by chunk index on completion. */
    size_t pos = 0;
    for (uint8_t i = 0; i < c.count; i++) {
        const size_t clen = r->chunk_len[i];
        if (pos + clen > BLE_PROTO_MAX_FRAME) {
            r->active = false;
            r->len = 0;
            return BLE_REASM_IGNORED;
        }
        if (clen > 0) {
            memcpy(&r->buf[pos], &r->staging[r->chunk_off[i]], clen);
            pos += clen;
        }
    }
    /* Leave the completed frame in r->buf/r->len for the caller, but become
     * idle so the next frame can start even if it reuses msg_id/count. */
    r->len = (uint16_t)pos;
    r->active = false;
    r->received_mask = 0;
    r->staged_len = 0;
    return BLE_REASM_COMPLETE;
}

void ble_msg_id_init(ble_msg_id_t *id)
{
    if (id) {
        id->next_msg_id = 1;
    }
}

uint8_t ble_msg_id_next(ble_msg_id_t *id)
{
    if (!id) {
        return 1;
    }
    uint8_t value = id->next_msg_id;
    if (value == 0) {
        value = 1;
    }
    id->next_msg_id = (value == 255) ? 1 : (uint8_t)(value + 1);
    return value;
}

/* ------------------------------------------------------------------------- */
/* Payload builders / parsers                                                */
/* ------------------------------------------------------------------------- */

size_t ble_build_pong(const ble_pong_payload_t *p, uint8_t *out, size_t cap)
{
    if (!p || !out || cap < 7) {
        return 0;
    }
    out[0] = p->protocol_version;
    out[1] = p->fw_major;
    out[2] = p->fw_minor;
    out[3] = p->fw_patch;
    wr_u16(&out[4], p->capabilities);
    out[6] = p->mode;
    return 7;
}

bool ble_parse_pong(const uint8_t *payload, size_t len, ble_pong_payload_t *out)
{
    if (!payload || !out || len != 7) {
        return false;
    }
    out->protocol_version = payload[0];
    out->fw_major = payload[1];
    out->fw_minor = payload[2];
    out->fw_patch = payload[3];
    out->capabilities = rd_u16(&payload[4]);
    out->mode = payload[6];
    return true;
}

size_t ble_build_status(const ble_status_payload_t *s, uint8_t *out, size_t cap)
{
    if (!s || !out) {
        return 0;
    }
    const size_t ln = bounded_strlen(s->module_name, BLE_STATUS_NAME_MAX);
    const size_t lm = bounded_strlen(s->elrs_message, BLE_STATUS_MESSAGE_MAX);
    const size_t total = 17 + ln + lm;
    if (cap < total) {
        return 0;
    }
    out[0] = s->mode;
    out[1] = s->flags;
    out[2] = s->param_count;
    out[3] = s->device_id;
    wr_u32(&out[4], s->param_revision);
    wr_u32(&out[8], s->uptime_ms);
    out[12] = s->fw_major;
    out[13] = s->fw_minor;
    out[14] = s->fw_patch;
    out[15] = (uint8_t)ln;
    if (ln > 0) {
        memcpy(&out[16], s->module_name, ln);
    }
    out[16 + ln] = (uint8_t)lm;
    if (lm > 0) {
        memcpy(&out[17 + ln], s->elrs_message, lm);
    }
    return total;
}

bool ble_parse_status(const uint8_t *payload, size_t len, ble_status_payload_t *out)
{
    if (!payload || !out || len < 17) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    const uint8_t l1 = payload[15];
    if (l1 > BLE_STATUS_NAME_MAX) {
        return false;
    }
    const size_t l2_off = 16u + l1;
    if (l2_off >= len) {
        return false;
    }
    const uint8_t l2 = payload[l2_off];
    if (l2 > BLE_STATUS_MESSAGE_MAX) {
        return false;
    }
    if (l2_off + 1u + l2 != len) {
        return false;
    }
    out->mode = payload[0];
    out->flags = payload[1];
    out->param_count = payload[2];
    out->device_id = payload[3];
    out->param_revision = rd_u32(&payload[4]);
    out->uptime_ms = rd_u32(&payload[8]);
    out->fw_major = payload[12];
    out->fw_minor = payload[13];
    out->fw_patch = payload[14];
    out->module_name_len = l1;
    copy_fixed_string(out->module_name, sizeof(out->module_name), &payload[16], l1);
    out->elrs_message_len = l2;
    copy_fixed_string(out->elrs_message, sizeof(out->elrs_message), &payload[l2_off + 1], l2);
    return true;
}

/* ------------------------------------------------------------------------- */
/* Pairing / authorisation (0x04..0x0A) and theme (0x0B)                     */
/* ------------------------------------------------------------------------- */

size_t ble_build_pair_state(const ble_pair_payload_t *p, uint8_t *out, size_t cap)
{
    if (!p || !out || cap < BLE_PAIR_PAYLOAD_LEN) {
        return 0;
    }
    if (p->status > BLE_PAIR_NO_SESSION ||
        p->state > BLE_PAIR_STATE_FULL ||
        p->authorized_count > BLE_AUTH_MAX_PEERS ||
        p->code > BLE_PAIR_CODE_MAX) {
        return 0;
    }
    out[0] = p->status;
    out[1] = p->state;
    out[2] = p->flags;
    out[3] = p->authorized_count;
    wr_u32(&out[4], p->session);
    wr_u32(&out[8], p->code);
    memcpy(&out[12], p->token, BLE_PAIR_TOKEN_LEN);
    return BLE_PAIR_PAYLOAD_LEN;
}

bool ble_parse_pair_state(const uint8_t *payload, size_t len, ble_pair_payload_t *out)
{
    if (!payload || !out || len != BLE_PAIR_PAYLOAD_LEN) {
        return false;
    }
    if (payload[0] > BLE_PAIR_NO_SESSION ||
        payload[1] > BLE_PAIR_STATE_FULL ||
        payload[3] > BLE_AUTH_MAX_PEERS) {
        return false;
    }
    const uint32_t code = rd_u32(&payload[8]);
    if (code > BLE_PAIR_CODE_MAX) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->status = payload[0];
    out->state = payload[1];
    out->flags = payload[2];
    out->authorized_count = payload[3];
    out->session = rd_u32(&payload[4]);
    out->code = code;
    memcpy(out->token, &payload[12], BLE_PAIR_TOKEN_LEN);
    return true;
}

size_t ble_build_pair_token_request(const uint8_t token[BLE_PAIR_TOKEN_LEN],
                                    uint8_t *out, size_t cap)
{
    if (!token || !out || cap < BLE_PAIR_TOKEN_LEN) {
        return 0;
    }
    memcpy(out, token, BLE_PAIR_TOKEN_LEN);
    return BLE_PAIR_TOKEN_LEN;
}

bool ble_parse_pair_token_request(const uint8_t *payload, size_t len,
                                  uint8_t token_out[BLE_PAIR_TOKEN_LEN])
{
    if (!payload || !token_out || len != BLE_PAIR_TOKEN_LEN) {
        return false;
    }
    memcpy(token_out, payload, BLE_PAIR_TOKEN_LEN);
    return true;
}

size_t ble_build_pair_session_request(uint32_t session, uint8_t *out, size_t cap)
{
    if (!out || cap < 4) {
        return 0;
    }
    wr_u32(out, session);
    return 4;
}

bool ble_parse_pair_session_request(const uint8_t *payload, size_t len,
                                    uint32_t *session_out)
{
    if (!payload || !session_out || len != 4) {
        return false;
    }
    *session_out = rd_u32(payload);
    return true;
}

uint32_t ble_token_id(const uint8_t token[BLE_PAIR_TOKEN_LEN])
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < BLE_PAIR_TOKEN_LEN; i++) {
        h ^= token[i];
        h *= 16777619u;
    }
    return h;
}

size_t ble_build_pair_request_name(const uint8_t *name, uint8_t name_len,
                                   uint8_t *out, size_t cap)
{
    if (!name || !out || name_len == 0 || name_len > BLE_CLIENT_NAME_MAX ||
        cap < (size_t)name_len + 1u) {
        return 0;
    }
    out[0] = name_len;
    memcpy(&out[1], name, name_len);
    return (size_t)name_len + 1u;
}

bool ble_parse_pair_request_name(const uint8_t *payload, size_t len,
                                 uint8_t *name_out, uint8_t *name_len_out)
{
    if (!name_out || !name_len_out) {
        return false;
    }
    if (!payload || len == 0 || len > (size_t)BLE_CLIENT_NAME_MAX + 1u) {
        return false;
    }
    const uint8_t name_len = payload[0];
    if (name_len == 0 || name_len > BLE_CLIENT_NAME_MAX ||
        len != (size_t)name_len + 1u) {
        return false;
    }
    memcpy(name_out, &payload[1], name_len);
    *name_len_out = name_len;
    return true;
}

static bool pairs_payload_valid(const ble_pairs_payload_t *p)
{
    if (!p || p->status > BLE_MANAGE_FAILED ||
        p->count > BLE_AUTH_MAX_PEERS ||
        p->name_len > BLE_BLE_NAME_MAX) {
        return false;
    }
    if (p->count == 0) {
        if (p->current_index != 0xFF) {
            return false;
        }
    } else if (p->current_index != 0xFF && p->current_index >= p->count) {
        return false;
    }
    int marked = -1;
    for (uint8_t i = 0; i < p->count; i++) {
        const ble_peer_entry_t *e = &p->peers[i];
        if (e->name_len > BLE_PEER_NAME_MAX ||
            (e->flags & (uint8_t)~BLE_PEER_FLAG_CURRENT) != 0) {
            return false;
        }
        if ((e->flags & BLE_PEER_FLAG_CURRENT) != 0) {
            if (marked >= 0) {
                return false;
            }
            marked = (int)i;
        }
    }
    if (p->current_index == 0xFF) {
        return marked < 0;
    }
    return marked == (int)p->current_index;
}

size_t ble_build_delete_pair_request(uint32_t id, uint8_t *out, size_t cap)
{
    if (!out || cap < 4u) {
        return 0;
    }
    wr_u32(out, id);
    return 4u;
}

bool ble_parse_delete_pair_request(const uint8_t *payload, size_t len,
                                   uint32_t *id_out)
{
    if (!payload || !id_out || len != 4u) {
        return false;
    }
    *id_out = rd_u32(payload);
    return true;
}

size_t ble_build_pairs_response(const ble_pairs_payload_t *p, uint8_t *out, size_t cap)
{
    if (!out || !pairs_payload_valid(p)) {
        return 0;
    }
    size_t need = 4u + p->name_len;
    for (uint8_t i = 0; i < p->count; i++) {
        need += 6u + p->peers[i].name_len;
    }
    if (cap < need) {
        return 0;
    }
    size_t off = 0;
    out[off++] = p->status;
    out[off++] = p->count;
    out[off++] = p->current_index;
    out[off++] = p->name_len;
    if (p->name_len > 0) {
        memcpy(&out[off], p->name, p->name_len);
        off += p->name_len;
    }
    for (uint8_t i = 0; i < p->count; i++) {
        const ble_peer_entry_t *e = &p->peers[i];
        out[off++] = e->flags;
        wr_u32(&out[off], e->id);
        off += 4;
        out[off++] = e->name_len;
        if (e->name_len > 0) {
            memcpy(&out[off], e->name, e->name_len);
            off += e->name_len;
        }
    }
    return off;
}

bool ble_parse_pairs_response(const uint8_t *payload, size_t len,
                              ble_pairs_payload_t *out)
{
    if (!payload || !out || len < 4u) {
        return false;
    }
    ble_pairs_payload_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.status = payload[0];
    tmp.count = payload[1];
    tmp.current_index = payload[2];
    tmp.name_len = payload[3];
    if (tmp.count > BLE_AUTH_MAX_PEERS || tmp.name_len > BLE_BLE_NAME_MAX) {
        return false;
    }
    size_t off = 4u;
    if (len < off + tmp.name_len) {
        return false;
    }
    memcpy(tmp.name, &payload[off], tmp.name_len);
    off += tmp.name_len;
    for (uint8_t i = 0; i < tmp.count; i++) {
        if (len < off + 6u) {
            return false;
        }
        ble_peer_entry_t *e = &tmp.peers[i];
        e->flags = payload[off];
        e->id = rd_u32(&payload[off + 1]);
        e->name_len = payload[off + 5];
        off += 6u;
        if (e->name_len > BLE_PEER_NAME_MAX || len < off + e->name_len) {
            return false;
        }
        memcpy(e->name, &payload[off], e->name_len);
        off += e->name_len;
    }
    if (off != len || !pairs_payload_valid(&tmp)) {
        return false;
    }
    *out = tmp;
    return true;
}

size_t ble_build_delete_pair_response(uint8_t status, uint8_t count, uint8_t flags,
                                      uint8_t *out, size_t cap)
{
    if (!out || cap < BLE_DELETE_RSP_LEN || status > BLE_MANAGE_FAILED ||
        count > BLE_AUTH_MAX_PEERS ||
        (flags & (uint8_t)~BLE_DELETE_FLAG_LOCAL_REMOVED) != 0) {
        return 0;
    }
    out[0] = status;
    out[1] = count;
    out[2] = flags;
    return BLE_DELETE_RSP_LEN;
}

bool ble_parse_delete_pair_response(const uint8_t *payload, size_t len,
                                    uint8_t *status_out, uint8_t *count_out,
                                    uint8_t *flags_out)
{
    if (!payload || !status_out || !count_out || !flags_out ||
        len != BLE_DELETE_RSP_LEN) {
        return false;
    }
    if (payload[0] > BLE_MANAGE_FAILED || payload[1] > BLE_AUTH_MAX_PEERS ||
        (payload[2] & (uint8_t)~BLE_DELETE_FLAG_LOCAL_REMOVED) != 0) {
        return false;
    }
    *status_out = payload[0];
    *count_out = payload[1];
    *flags_out = payload[2];
    return true;
}

size_t ble_build_ble_name_response(uint8_t status, const uint8_t *name,
                                   uint8_t name_len, uint8_t *out, size_t cap)
{
    if (!out || status > BLE_MANAGE_FAILED || name_len > BLE_BLE_NAME_MAX ||
        cap < (size_t)BLE_NAME_RSP_HEADER_LEN + name_len ||
        (name_len > 0 && !name)) {
        return 0;
    }
    out[0] = status;
    out[1] = name_len;
    if (name_len > 0) {
        memcpy(&out[2], name, name_len);
    }
    return (size_t)BLE_NAME_RSP_HEADER_LEN + name_len;
}

bool ble_parse_ble_name_response(const uint8_t *payload, size_t len,
                                 uint8_t *status_out, uint8_t *name_out,
                                 uint8_t *name_len_out)
{
    if (!payload || !status_out || !name_out || !name_len_out ||
        len < BLE_NAME_RSP_HEADER_LEN) {
        return false;
    }
    const uint8_t status = payload[0];
    const uint8_t name_len = payload[1];
    if (status > BLE_MANAGE_FAILED || name_len > BLE_BLE_NAME_MAX ||
        len != (size_t)BLE_NAME_RSP_HEADER_LEN + name_len) {
        return false;
    }
    *status_out = status;
    *name_len_out = name_len;
    if (name_len > 0) {
        memcpy(name_out, &payload[2], name_len);
    }
    return true;
}

size_t ble_build_theme(const ble_theme_payload_t *t, uint8_t *out, size_t cap)
{
    if (!t || !out || cap < BLE_THEME_PAYLOAD_LEN) {
        return 0;
    }
    wr_u16(&out[0], t->bg);
    wr_u16(&out[2], t->panel);
    wr_u16(&out[4], t->accent);
    wr_u16(&out[6], t->alert);
    wr_u16(&out[8], t->text);
    wr_u16(&out[10], t->text_dim);
    out[12] = t->ui_style;
    out[13] = t->anim_speed;
    out[14] = t->anim_curve;
    out[15] = 0;
    return BLE_THEME_PAYLOAD_LEN;
}

bool ble_parse_theme(const uint8_t *payload, size_t len, ble_theme_payload_t *out)
{
    if (!payload || !out || len != BLE_THEME_PAYLOAD_LEN) {
        return false;
    }
    if (payload[12] > 1u || payload[13] < 25u || payload[13] > 250u ||
        payload[14] > 4u) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->bg = rd_u16(&payload[0]);
    out->panel = rd_u16(&payload[2]);
    out->accent = rd_u16(&payload[4]);
    out->alert = rd_u16(&payload[6]);
    out->text = rd_u16(&payload[8]);
    out->text_dim = rd_u16(&payload[10]);
    out->ui_style = payload[12];
    out->anim_speed = payload[13];
    out->anim_curve = payload[14];
    return true;
}

size_t ble_build_config_enter_response(uint8_t status, uint8_t *out, size_t cap)
{
    return build_u8(status, out, cap);
}

bool ble_parse_config_enter_response(const uint8_t *payload, size_t len, uint8_t *status_out)
{
    return parse_u8(payload, len, status_out);
}

size_t ble_build_config_exit_response(uint8_t status, uint8_t *out, size_t cap)
{
    return build_u8(status, out, cap);
}

bool ble_parse_config_exit_response(const uint8_t *payload, size_t len, uint8_t *status_out)
{
    return parse_u8(payload, len, status_out);
}

size_t ble_build_get_param_request(uint8_t device_id, uint8_t field_id,
                                   uint8_t *out, size_t cap)
{
    if (!out || cap < 2) {
        return 0;
    }
    out[0] = device_id;
    out[1] = field_id;
    return 2;
}

bool ble_parse_get_param_request(const uint8_t *payload, size_t len,
                                 uint8_t *device_id_out, uint8_t *field_id_out)
{
    if (!payload || !device_id_out || !field_id_out || len != 2) {
        return false;
    }
    *device_id_out = payload[0];
    *field_id_out = payload[1];
    return true;
}

size_t ble_build_param_descriptor(const ble_param_descriptor_t *d,
                                  uint8_t *out, size_t cap)
{
    if (!d || !out) {
        return 0;
    }
    const size_t ln = bounded_strlen(d->name, BLE_PARAM_NAME_MAX);
    const size_t lu = bounded_strlen(d->unit, BLE_PARAM_UNIT_MAX);
    const size_t lt = bounded_strlen(d->text, BLE_PARAM_TEXT_MAX);
    const size_t total = 49 + ln + lu + lt;
    if (cap < total) {
        return 0;
    }

    out[0] = BLE_PARAM_OK;
    out[1] = d->device_id;
    out[2] = d->field_id;
    out[3] = d->parent;
    out[4] = d->type;
    out[5] = d->decimals;
    out[6] = d->string_max_len;
    out[7] = 0;
    out[8] = 0;
    wr_u32(&out[9], (uint32_t)d->step);
    wr_u32(&out[13], d->value);
    wr_u32(&out[17], (uint32_t)d->min);
    wr_u32(&out[21], (uint32_t)d->max);
    wr_u32(&out[25], (uint32_t)d->default_value);
    wr_u32(&out[29], float_to_u32(d->float_value));
    wr_u32(&out[33], float_to_u32(d->float_min));
    wr_u32(&out[37], float_to_u32(d->float_max));
    wr_u32(&out[41], float_to_u32(d->float_default));
    out[45] = (uint8_t)ln;
    if (ln > 0) {
        memcpy(&out[46], d->name, ln);
    }
    out[46 + ln] = (uint8_t)lu;
    if (lu > 0) {
        memcpy(&out[47 + ln], d->unit, lu);
    }
    wr_u16(&out[47 + ln + lu], (uint16_t)lt);
    if (lt > 0) {
        memcpy(&out[49 + ln + lu], d->text, lt);
    }
    return total;
}

size_t ble_build_param_response_status(uint8_t status, uint8_t *out, size_t cap)
{
    return build_u8(status, out, cap);
}

bool ble_parse_param_response(const uint8_t *payload, size_t len,
                              ble_param_descriptor_t *out)
{
    if (!payload || !out || len < 1) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->status = payload[0];
    if (out->status != BLE_PARAM_OK) {
        return len == 1;
    }
    if (len < 49) {
        return false;
    }
    const uint8_t ln = payload[45];
    if (ln > BLE_PARAM_NAME_MAX) {
        return false;
    }
    if (46u + ln >= len) {
        return false;
    }
    const uint8_t lu = payload[46 + ln];
    if (lu > BLE_PARAM_UNIT_MAX) {
        return false;
    }
    const size_t lt_off = 47u + ln + lu;
    if (lt_off + 2u > len) {
        return false;
    }
    const uint16_t lt = rd_u16(&payload[lt_off]);
    if (lt > BLE_PARAM_TEXT_MAX) {
        return false;
    }
    if (lt_off + 2u + lt != len) {
        return false;
    }

    out->device_id = payload[1];
    out->field_id = payload[2];
    out->parent = payload[3];
    out->type = payload[4];
    out->decimals = payload[5];
    out->string_max_len = payload[6];
    out->step = (int32_t)rd_u32(&payload[9]);
    out->value = rd_u32(&payload[13]);
    out->min = (int32_t)rd_u32(&payload[17]);
    out->max = (int32_t)rd_u32(&payload[21]);
    out->default_value = (int32_t)rd_u32(&payload[25]);
    out->float_value = u32_to_float(rd_u32(&payload[29]));
    out->float_min = u32_to_float(rd_u32(&payload[33]));
    out->float_max = u32_to_float(rd_u32(&payload[37]));
    out->float_default = u32_to_float(rd_u32(&payload[41]));
    out->name_len = ln;
    copy_fixed_string(out->name, sizeof(out->name), &payload[46], ln);
    out->unit_len = lu;
    copy_fixed_string(out->unit, sizeof(out->unit), &payload[47 + ln], lu);
    out->text_len = lt;
    copy_fixed_string(out->text, sizeof(out->text), &payload[lt_off + 2], lt);
    return true;
}

size_t ble_build_write_param_request(uint8_t device_id, uint8_t field_id,
                                     const uint8_t *value, size_t value_len,
                                     uint8_t *out, size_t cap)
{
    if (!value || !out || value_len < 1 || value_len > BLE_PARAM_VALUE_MAX) {
        return 0;
    }
    const size_t total = 4 + value_len;
    if (cap < total) {
        return 0;
    }
    out[0] = device_id;
    out[1] = field_id;
    wr_u16(&out[2], (uint16_t)value_len);
    memcpy(&out[4], value, value_len);
    return total;
}

bool ble_parse_write_param_request(const uint8_t *payload, size_t len,
                                   ble_write_param_request_t *out)
{
    if (!payload || !out || len < 4) {
        return false;
    }
    const uint16_t vl = rd_u16(&payload[2]);
    if (vl < 1 || vl > BLE_PARAM_VALUE_MAX) {
        return false;
    }
    if ((size_t)vl + 4u != len) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->device_id = payload[0];
    out->field_id = payload[1];
    out->value_len = vl;
    memcpy(out->value, &payload[4], vl);
    return true;
}

size_t ble_build_write_response(uint8_t status, uint8_t *out, size_t cap)
{
    return build_u8(status, out, cap);
}

bool ble_parse_write_response(const uint8_t *payload, size_t len, uint8_t *status_out)
{
    return parse_u8(payload, len, status_out);
}

size_t ble_build_reload_response(uint8_t status, uint8_t *out, size_t cap)
{
    return build_u8(status, out, cap);
}

bool ble_parse_reload_response(const uint8_t *payload, size_t len, uint8_t *status_out)
{
    return parse_u8(payload, len, status_out);
}

size_t ble_build_telemetry(const ble_telemetry_payload_t *t, uint8_t *out, size_t cap)
{
    if (!t || !out || cap < BLE_TELEMETRY_PAYLOAD_LEN) {
        return 0;
    }
    memset(out, 0, BLE_TELEMETRY_PAYLOAD_LEN);
    out[0] = t->flags;
    out[1] = t->mode;
    out[2] = t->elrs_flags;
    /* out[3] reserved */
    wr_u32(&out[4], t->uptime_ms);
    out[8] = t->uplink_rssi1;
    out[9] = t->uplink_rssi2;
    out[10] = t->uplink_lq;
    out[11] = (uint8_t)t->uplink_snr;
    out[12] = t->active_antenna;
    out[13] = t->rf_mode;
    out[14] = t->tx_power;
    out[15] = t->downlink_rssi;
    out[16] = t->downlink_lq;
    out[17] = (uint8_t)t->downlink_snr;
    wr_u16(&out[18], t->pkts_good);
    out[20] = t->pkts_bad;
    /* out[21] reserved */
    copy_padded_bytes(&out[22], BLE_TELEMETRY_ELRS_MSG_LEN, t->elrs_message,
                      BLE_TELEMETRY_ELRS_MSG_LEN - 1);
    wr_u16(&out[46], (uint16_t)t->battery_voltage_dv);
    wr_u16(&out[48], (uint16_t)t->battery_current_da);
    wr_u32(&out[50], t->battery_capacity_mah);
    out[54] = t->battery_remaining_pct;
    out[55] = t->battery_cell_count;
    wr_u32(&out[56], (uint32_t)t->gps_latitude);
    wr_u32(&out[60], (uint32_t)t->gps_longitude);
    wr_u16(&out[64], t->gps_groundspeed);
    wr_u16(&out[66], t->gps_heading);
    wr_u16(&out[68], t->gps_altitude);
    out[70] = t->gps_satellites;
    /* out[71] reserved */
    wr_u16(&out[72], (uint16_t)t->attitude_pitch);
    wr_u16(&out[74], (uint16_t)t->attitude_roll);
    wr_u16(&out[76], (uint16_t)t->attitude_yaw);
    copy_padded_bytes(&out[78], BLE_TELEMETRY_FLIGHT_MODE_LEN, t->flight_mode,
                      BLE_TELEMETRY_FLIGHT_MODE_LEN - 1);
    for (size_t i = 0; i < BLE_TELEMETRY_CHANNELS; i++) {
        wr_u16(&out[94 + i * 2], t->channels[i]);
    }
    out[126] = t->rx_model_id;
    /* out[127] reserved */
    return BLE_TELEMETRY_PAYLOAD_LEN;
}

bool ble_parse_telemetry(const uint8_t *payload, size_t len,
                         ble_telemetry_payload_t *out)
{
    if (!payload || !out || len != BLE_TELEMETRY_PAYLOAD_LEN) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->flags = payload[0];
    out->mode = payload[1];
    out->elrs_flags = payload[2];
    out->uptime_ms = rd_u32(&payload[4]);
    out->uplink_rssi1 = payload[8];
    out->uplink_rssi2 = payload[9];
    out->uplink_lq = payload[10];
    out->uplink_snr = (int8_t)payload[11];
    out->active_antenna = payload[12];
    out->rf_mode = payload[13];
    out->tx_power = payload[14];
    out->downlink_rssi = payload[15];
    out->downlink_lq = payload[16];
    out->downlink_snr = (int8_t)payload[17];
    out->pkts_good = rd_u16(&payload[18]);
    out->pkts_bad = payload[20];
    copy_fixed_string(out->elrs_message, sizeof(out->elrs_message),
                      &payload[22], BLE_TELEMETRY_ELRS_MSG_LEN);
    out->battery_voltage_dv = (int16_t)rd_u16(&payload[46]);
    out->battery_current_da = (int16_t)rd_u16(&payload[48]);
    out->battery_capacity_mah = rd_u32(&payload[50]);
    out->battery_remaining_pct = payload[54];
    out->battery_cell_count = payload[55];
    out->gps_latitude = (int32_t)rd_u32(&payload[56]);
    out->gps_longitude = (int32_t)rd_u32(&payload[60]);
    out->gps_groundspeed = rd_u16(&payload[64]);
    out->gps_heading = rd_u16(&payload[66]);
    out->gps_altitude = rd_u16(&payload[68]);
    out->gps_satellites = payload[70];
    out->attitude_pitch = (int16_t)rd_u16(&payload[72]);
    out->attitude_roll = (int16_t)rd_u16(&payload[74]);
    out->attitude_yaw = (int16_t)rd_u16(&payload[76]);
    copy_fixed_string(out->flight_mode, sizeof(out->flight_mode),
                      &payload[78], BLE_TELEMETRY_FLIGHT_MODE_LEN);
    for (size_t i = 0; i < BLE_TELEMETRY_CHANNELS; i++) {
        out->channels[i] = rd_u16(&payload[94 + i * 2]);
    }
    out->rx_model_id = payload[126];
    return true;
}


/* ------------------------------------------------------------------------- */
/* Flight-controller mode fetch                                              */
/* ------------------------------------------------------------------------- */

size_t ble_build_fc_fetch_start_response(uint8_t status, uint8_t *out, size_t cap)
{
    return build_u8(status, out, cap);
}

bool ble_parse_fc_fetch_start_response(const uint8_t *payload, size_t len,
                                       uint8_t *status_out)
{
    return parse_u8(payload, len, status_out);
}

size_t ble_build_fc_fetch_status_response(const ble_fc_fetch_status_t *s,
                                          uint8_t *out, size_t cap)
{
    if (!s || !out) {
        return 0;
    }
    if (s->status != BLE_FC_OK) {
        return build_u8(s->status, out, cap);
    }
    if (s->variant_len > BLE_FC_VARIANT_MAX ||
        s->rx_map_len > BLE_FC_RX_MAP_MAX) {
        return 0;
    }
    const size_t total = 5u + s->variant_len + 3u + 2u + 1u + 1u + s->rx_map_len;
    if (cap < total) {
        return 0;
    }
    out[0] = s->status;
    out[1] = s->fetch_state;
    out[2] = s->fetch_error;
    out[3] = s->progress;
    out[4] = s->variant_len;
    if (s->variant_len > 0) {
        memcpy(&out[5], s->variant, s->variant_len);
    }
    size_t off = 5u + s->variant_len;
    out[off++] = s->fw_version[0];
    out[off++] = s->fw_version[1];
    out[off++] = s->fw_version[2];
    out[off++] = s->api_version[0];
    out[off++] = s->api_version[1];
    out[off++] = s->mode_count;
    out[off++] = s->rx_map_len;
    if (s->rx_map_len > 0) {
        memcpy(&out[off], s->rx_map, s->rx_map_len);
        off += s->rx_map_len;
    }
    return off;
}

bool ble_parse_fc_fetch_status_response(const uint8_t *payload, size_t len,
                                        ble_fc_fetch_status_t *out)
{
    if (!payload || !out || len < 1) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->status = payload[0];
    if (out->status != BLE_FC_OK) {
        return len == 1;
    }
    if (len < 5) {
        return false;
    }
    const uint8_t vl = payload[4];
    if (vl > BLE_FC_VARIANT_MAX) {
        return false;
    }
    const size_t fixed = 5u + vl;
    if (len < fixed + 3u + 2u + 1u + 1u) {
        return false;
    }
    const uint8_t rl = payload[fixed + 6u];
    if (rl > BLE_FC_RX_MAP_MAX) {
        return false;
    }
    if (fixed + 7u + rl != len) {
        return false;
    }
    out->fetch_state = payload[1];
    out->fetch_error = payload[2];
    out->progress = payload[3];
    out->variant_len = vl;
    if (vl > 0) {
        copy_fixed_string(out->variant, sizeof(out->variant), &payload[5], vl);
    }
    size_t off = fixed;
    out->fw_version[0] = payload[off++];
    out->fw_version[1] = payload[off++];
    out->fw_version[2] = payload[off++];
    out->api_version[0] = payload[off++];
    out->api_version[1] = payload[off++];
    out->mode_count = payload[off++];
    out->rx_map_len = rl;
    off++; /* rx_map_len byte */
    if (rl > 0) {
        memcpy(out->rx_map, &payload[off], rl);
    }
    return true;
}

size_t ble_build_fc_get_mode_request(uint8_t index, uint8_t *out, size_t cap)
{
    return build_u8(index, out, cap);
}

bool ble_parse_fc_get_mode_request(const uint8_t *payload, size_t len,
                                   uint8_t *index_out)
{
    return parse_u8(payload, len, index_out);
}

size_t ble_build_fc_mode_response(const ble_fc_mode_t *m, uint8_t *out, size_t cap)
{
    if (!m || !out) {
        return 0;
    }
    if (m->status != BLE_FC_OK) {
        return build_u8(m->status, out, cap);
    }
    const size_t nl = bounded_strlen(m->name, BLE_FC_NAME_MAX);
    const size_t total = 8u + nl;
    if (cap < total) {
        return 0;
    }
    out[0] = m->status;
    out[1] = m->index;
    out[2] = m->mode_count;
    out[3] = m->permanent_id;
    out[4] = m->aux_index;
    out[5] = m->start_step;
    out[6] = m->end_step;
    out[7] = (uint8_t)nl;
    if (nl > 0) {
        memcpy(&out[8], m->name, nl);
    }
    return total;
}

bool ble_parse_fc_mode_response(const uint8_t *payload, size_t len,
                                ble_fc_mode_t *out)
{
    if (!payload || !out || len < 1) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->status = payload[0];
    if (out->status != BLE_FC_OK) {
        return len == 1;
    }
    if (len < 8) {
        return false;
    }
    const uint8_t nl = payload[7];
    if (nl > BLE_FC_NAME_MAX || (size_t)nl + 8u != len) {
        return false;
    }
    out->index = payload[1];
    out->mode_count = payload[2];
    out->permanent_id = payload[3];
    out->aux_index = payload[4];
    out->start_step = payload[5];
    out->end_step = payload[6];
    out->name_len = nl;
    if (nl > 0) {
        copy_fixed_string(out->name, sizeof(out->name), &payload[8], nl);
    }
    return true;
}

/* ------------------------------------------------------------------------- */
/* Parameter profile slots (0x26..0x29)                                      */
/* ------------------------------------------------------------------------- */

size_t ble_build_profile_slot_request(uint8_t slot, uint8_t *out, size_t cap)
{
    if (slot >= BLE_PROFILE_SLOTS) {
        return 0;
    }
    return build_u8(slot, out, cap);
}

bool ble_parse_profile_slot_request(const uint8_t *payload, size_t len,
                                    uint8_t *slot_out)
{
    if (!payload || !slot_out || len != 1 || payload[0] >= BLE_PROFILE_SLOTS) {
        return false;
    }
    *slot_out = payload[0];
    return true;
}

size_t ble_build_profiles_response(const ble_profiles_payload_t *p,
                                   uint8_t *out, size_t cap)
{
    if (!p || !out) {
        return 0;
    }
    if (p->status != BLE_PROFILE_LIST_OK) {
        return build_u8(p->status, out, cap);
    }
    if (p->slot_count != BLE_PROFILE_SLOTS) {
        return 0;
    }
    size_t total = 2u;
    for (size_t i = 0; i < BLE_PROFILE_SLOTS; i++) {
        if (p->occupied[i] > 1u || p->device_len[i] > BLE_PROFILE_DEVICE_MAX) {
            return 0;
        }
        total += 4u + p->device_len[i];
    }
    if (cap < total) {
        return 0;
    }
    size_t off = 0;
    out[off++] = p->status;
    out[off++] = p->slot_count;
    for (size_t i = 0; i < BLE_PROFILE_SLOTS; i++) {
        out[off++] = p->occupied[i];
        out[off++] = p->model[i];
        out[off++] = p->count[i];
        const uint8_t dl = p->device_len[i];
        out[off++] = dl;
        if (dl > 0) {
            memcpy(&out[off], p->device[i], dl);
            off += dl;
        }
    }
    return off;
}

bool ble_parse_profiles_response(const uint8_t *payload, size_t len,
                                 ble_profiles_payload_t *out)
{
    if (!payload || !out || len < 1) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    const uint8_t status = payload[0];
    if (status != BLE_PROFILE_LIST_OK) {
        if (status > BLE_PROFILE_LIST_BAD_ARGS || len != 1) {
            return false;
        }
        out->status = status;
        return true;
    }
    if (len < 2 || payload[1] != BLE_PROFILE_SLOTS) {
        return false;
    }
    size_t off = 2;
    for (size_t i = 0; i < BLE_PROFILE_SLOTS; i++) {
        if (off + 4u > len) {
            return false;
        }
        const uint8_t occ = payload[off];
        const uint8_t model = payload[off + 1];
        const uint8_t count = payload[off + 2];
        const uint8_t dl = payload[off + 3];
        off += 4u;
        if (occ > 1u || dl > BLE_PROFILE_DEVICE_MAX || off + dl > len) {
            return false;
        }
        out->occupied[i] = occ;
        out->model[i] = model;
        out->count[i] = count;
        out->device_len[i] = dl;
        if (dl > 0) {
            copy_fixed_string(out->device[i], sizeof(out->device[i]),
                              &payload[off], dl);
            off += dl;
        }
    }
    if (off != len) {
        return false;
    }
    out->status = status;
    out->slot_count = BLE_PROFILE_SLOTS;
    return true;
}

size_t ble_build_profile_save_response(uint8_t status, uint8_t *out, size_t cap)
{
    return build_u8(status, out, cap);
}

bool ble_parse_profile_save_response(const uint8_t *payload, size_t len,
                                     uint8_t *status_out)
{
    return parse_u8(payload, len, status_out);
}

size_t ble_build_profile_apply_response(uint8_t status, uint8_t *out, size_t cap)
{
    return build_u8(status, out, cap);
}

bool ble_parse_profile_apply_response(const uint8_t *payload, size_t len,
                                      uint8_t *status_out)
{
    return parse_u8(payload, len, status_out);
}

size_t ble_build_profile_status_response(const ble_profile_status_payload_t *s,
                                         uint8_t *out, size_t cap)
{
    if (!s || !out || cap < 1) {
        return 0;
    }
    if (s->status != BLE_PROFILE_APPLY_OK) {
        out[0] = s->status;
        return 1;
    }
    if (cap < 5 || s->state > BLE_PROFILE_STATE_FAILED ||
        s->error > BLE_PROFILE_ERR_BUSY ||
        s->total > BLE_PROFILE_MAX_FIELDS || s->processed > s->total) {
        return 0;
    }
    out[0] = s->status;
    out[1] = s->state;
    out[2] = s->error;
    out[3] = s->processed;
    out[4] = s->total;
    return 5;
}

bool ble_parse_profile_status_response(const uint8_t *payload, size_t len,
                                       ble_profile_status_payload_t *out)
{
    if (!payload || !out || len < 1) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    const uint8_t status = payload[0];
    out->status = status;
    if (status != BLE_PROFILE_APPLY_OK) {
        if (status > BLE_PROFILE_APPLY_FAILED || len != 1) {
            return false;
        }
        return true;
    }
    if (len != 5) {
        return false;
    }
    const uint8_t state = payload[1];
    const uint8_t error = payload[2];
    const uint8_t processed = payload[3];
    const uint8_t total = payload[4];
    if (state > BLE_PROFILE_STATE_FAILED ||
        error > BLE_PROFILE_ERR_BUSY ||
        total > BLE_PROFILE_MAX_FIELDS || processed > total) {
        return false;
    }
    out->state = state;
    out->error = error;
    out->processed = processed;
    out->total = total;
    return true;
}
