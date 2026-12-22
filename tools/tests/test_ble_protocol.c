/* Host tests for main/ble_protocol.c (pure C protocol codec). */
#include <string.h>

#include "ble_protocol.h"
#include "test_harness.h"

static size_t fill_pattern(uint8_t *buf, size_t len, uint8_t seed)
{
    for (size_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)(seed + (uint8_t)(i * 37u) + (uint8_t)(i >> 3));
    }
    return len;
}

static void test_crc(void)
{
    static const uint8_t vec[] = "123456789";
    TEST_ASSERT(ble_crc16_ccitt_false(vec, 9) == 0x29B1u);
    TEST_ASSERT(ble_crc16_ccitt_false(NULL, 0) == 0xFFFFu);
    const uint8_t zero = 0;
    TEST_ASSERT(ble_crc16_ccitt_false(&zero, 1) == 0xE1F0u);
    /* CRC covers the header, payload and length, not the CRC bytes themselves. */
    uint8_t buf[7] = { 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00 };
    const uint16_t crc = ble_crc16_ccitt_false(buf, 5);
    buf[5] = (uint8_t)(crc & 0xFFu);
    buf[6] = (uint8_t)(crc >> 8);
    TEST_ASSERT(ble_crc16_ccitt_false(buf, 5) == crc);
}

static void test_frame(void)
{
    uint8_t frame[BLE_PROTO_MAX_FRAME];
    const uint8_t payload[] = { 0xDE, 0xAD, 0xBE, 0xEF };
    uint8_t copy[sizeof(payload)];
    uint8_t out[64];

    size_t n = ble_frame_encode(BLE_OP_GET_PARAM, 0x5A, payload, sizeof(payload),
                                out, sizeof(out));
    TEST_ASSERT(n == 7 + sizeof(payload));
    TEST_ASSERT(out[0] == BLE_PROTO_VERSION);
    TEST_ASSERT(out[1] == BLE_OP_GET_PARAM);
    TEST_ASSERT(out[2] == 0x5A);
    TEST_ASSERT(out[3] == sizeof(payload) && out[4] == 0);
    TEST_ASSERT(memcmp(&out[5], payload, sizeof(payload)) == 0);
    const uint16_t crc = ble_crc16_ccitt_false(out, 5 + sizeof(payload));
    TEST_ASSERT(out[5 + sizeof(payload)] == (uint8_t)(crc & 0xFFu));
    TEST_ASSERT(out[6 + sizeof(payload)] == (uint8_t)(crc >> 8));

    ble_frame_t view;
    TEST_ASSERT(ble_frame_decode(out, n, &view));
    TEST_ASSERT(view.version == BLE_PROTO_VERSION);
    TEST_ASSERT(view.opcode == BLE_OP_GET_PARAM);
    TEST_ASSERT(view.seq == 0x5A);
    TEST_ASSERT(view.payload_len == sizeof(payload));
    memcpy(copy, view.payload, view.payload_len);
    TEST_ASSERT(memcmp(copy, payload, sizeof(payload)) == 0);

    /* Empty payload frame. */
    n = ble_frame_encode(BLE_OP_PING, 1, NULL, 0, out, sizeof(out));
    TEST_ASSERT(n == 7);
    TEST_ASSERT(ble_frame_decode(out, n, &view));
    TEST_ASSERT(view.payload_len == 0);
    TEST_ASSERT(view.opcode == BLE_OP_PING && view.seq == 1);

    /* Maximum payload of 502 bytes fits the 512-byte frame buffer (509 bytes). */
    uint8_t big_payload[BLE_PROTO_MAX_PAYLOAD];
    fill_pattern(big_payload, sizeof(big_payload), 3);
    n = ble_frame_encode(BLE_OP_TELEMETRY_EVENT, 0, big_payload,
                         sizeof(big_payload), frame, sizeof(frame));
    TEST_ASSERT(n == 7 + 502);
    TEST_ASSERT(ble_frame_decode(frame, n, &view));
    TEST_ASSERT(view.payload_len == 502);
    TEST_ASSERT(memcmp(view.payload, big_payload, 502) == 0);

    /* Encoder rejects too-large payloads, missing payload and small buffers. */
    TEST_ASSERT(ble_frame_encode(BLE_OP_PING, 0, big_payload, 503, frame, sizeof(frame)) == 0);
    TEST_ASSERT(ble_frame_encode(BLE_OP_PING, 0, NULL, 4, out, sizeof(out)) == 0);
    TEST_ASSERT(ble_frame_encode(BLE_OP_PING, 0, NULL, 0, out, 6) == 0);
    TEST_ASSERT(ble_frame_encode(BLE_OP_PING, 0, NULL, 0, NULL, sizeof(out)) == 0);

    /* Malformed frames are rejected: version, length, CRC, size. */
    n = ble_frame_encode(BLE_OP_PING, 9, payload, sizeof(payload), out, sizeof(out));
    uint8_t bad[64];
    memcpy(bad, out, n);
    bad[0] = 2;
    TEST_ASSERT(!ble_frame_decode(bad, n, &view));
    memcpy(bad, out, n);
    bad[1] = 0xFFu; /* opcode is not CRC-covered? it is - mutate opcode + recompute */
    uint16_t c = ble_crc16_ccitt_false(bad, 5 + sizeof(payload));
    bad[5 + sizeof(payload)] = (uint8_t)(c & 0xFFu);
    bad[6 + sizeof(payload)] = (uint8_t)(c >> 8);
    TEST_ASSERT(ble_frame_decode(bad, n, &view)); /* only CRC matters at this layer */
    memcpy(bad, out, n);
    bad[5] ^= 0x01u;
    TEST_ASSERT(!ble_frame_decode(bad, n, &view)); /* CRC mismatch */
    memcpy(bad, out, n);
    bad[3] = (uint8_t)(sizeof(payload) + 1);
    TEST_ASSERT(!ble_frame_decode(bad, n, &view)); /* length mismatch */
    memcpy(bad, out, n);
    bad[3] = 0xF6;
    bad[4] = 0x01; /* 502 */
    TEST_ASSERT(!ble_frame_decode(bad, n, &view));
    TEST_ASSERT(!ble_frame_decode(out, n - 1, &view));
    TEST_ASSERT(!ble_frame_decode(out, n + 1, &view));
    TEST_ASSERT(!ble_frame_decode(out, 6, &view));
    TEST_ASSERT(!ble_frame_decode(NULL, n, &view));
    TEST_ASSERT(!ble_frame_decode(out, n, NULL));

    uint8_t too_long[BLE_PROTO_MAX_FRAME + 1];
    memset(too_long, 0, sizeof(too_long));
    TEST_ASSERT(!ble_frame_decode(too_long, sizeof(too_long), &view));
}

static void test_chunk_headers(void)
{
    uint8_t data[128];
    fill_pattern(data, sizeof(data), 0x11);
    uint8_t chunk[BLE_CHUNK_MAX_LEN];
    uint8_t big_chunk[BLE_CHUNK_MAX_LEN_LARGE];

    TEST_ASSERT(ble_chunk_count_for_frame(0) == 0);
    TEST_ASSERT(ble_chunk_count_for_frame(1) == 1);
    TEST_ASSERT(ble_chunk_count_for_frame(16) == 1);
    TEST_ASSERT(ble_chunk_count_for_frame(17) == 2);
    TEST_ASSERT(ble_chunk_count_for_frame(32) == 2);
    TEST_ASSERT(ble_chunk_count_for_frame(100) == 7);
    TEST_ASSERT(ble_chunk_count_for_frame(512) == 32);
    TEST_ASSERT(ble_chunk_count_for_frame(513) == 0);

    TEST_ASSERT(ble_chunk_count_for_frame_ex(0, 16) == 0);
    TEST_ASSERT(ble_chunk_count_for_frame_ex(1, 128) == 1);
    TEST_ASSERT(ble_chunk_count_for_frame_ex(100, 64) == 2);
    TEST_ASSERT(ble_chunk_count_for_frame_ex(512, 128) == 4);
    TEST_ASSERT(ble_chunk_count_for_frame_ex(512, 16) == 32);
    TEST_ASSERT(ble_chunk_count_for_frame_ex(512, 1) == 0); /* > 32 chunks */
    TEST_ASSERT(ble_chunk_count_for_frame_ex(100, 0) == 0);
    TEST_ASSERT(ble_chunk_count_for_frame_ex(100, 129) == 0);
    TEST_ASSERT(ble_chunk_count_for_frame_ex(513, 128) == 0);

    size_t n = ble_chunk_encode(5, 2, 7, data, 16, chunk, sizeof(chunk));
    TEST_ASSERT(n == 20);
    TEST_ASSERT(chunk[0] == BLE_CHUNK_MARKER);
    TEST_ASSERT(chunk[1] == 5 && chunk[2] == 2 && chunk[3] == 7);
    TEST_ASSERT(memcmp(&chunk[4], data, 16) == 0);

    ble_chunk_t c;
    TEST_ASSERT(ble_chunk_decode(chunk, n, &c));
    TEST_ASSERT(c.msg_id == 5 && c.index == 2 && c.count == 7 && c.data_len == 16);
    TEST_ASSERT(c.data == &chunk[4]);
    TEST_ASSERT(memcmp(c.data, data, 16) == 0);

    /* Empty-payload chunks are syntactically valid (length 4..20). */
    n = ble_chunk_encode(255, 0, 1, NULL, 0, chunk, sizeof(chunk));
    TEST_ASSERT(n == 4);
    TEST_ASSERT(ble_chunk_decode(chunk, n, &c));
    TEST_ASSERT(c.msg_id == 255 && c.data_len == 0 && c.index == 0 && c.count == 1);

    /* Encoder rejects invalid headers. */
    TEST_ASSERT(ble_chunk_encode(0, 0, 1, data, 1, chunk, sizeof(chunk)) == 0);
    TEST_ASSERT(ble_chunk_encode(1, 0, 0, data, 1, chunk, sizeof(chunk)) == 0);
    TEST_ASSERT(ble_chunk_encode(1, 0, 33, data, 1, chunk, sizeof(chunk)) == 0);
    TEST_ASSERT(ble_chunk_encode(1, 2, 2, data, 1, chunk, sizeof(chunk)) == 0);
    TEST_ASSERT(ble_chunk_encode(1, 0, 1, data, 17, chunk, sizeof(chunk)) == 0);
    TEST_ASSERT(ble_chunk_encode(1, 0, 1, NULL, 1, chunk, sizeof(chunk)) == 0);
    TEST_ASSERT(ble_chunk_encode(1, 0, 1, data, 4, chunk, 7) == 0);
    TEST_ASSERT(ble_chunk_encode(1, 0, 1, data, 1, NULL, sizeof(chunk)) == 0);

    /* Negotiated large chunks carry up to 128 data bytes (132 total). */
    fill_pattern(data, sizeof(data), 0x22);
    n = ble_chunk_encode(9, 0, 1, data, 128, big_chunk, sizeof(big_chunk));
    TEST_ASSERT(n == BLE_CHUNK_MAX_LEN_LARGE);
    TEST_ASSERT(big_chunk[0] == BLE_CHUNK_MARKER);
    TEST_ASSERT(ble_chunk_decode(big_chunk, n, &c));
    TEST_ASSERT(c.msg_id == 9 && c.index == 0 && c.count == 1 && c.data_len == 128);
    TEST_ASSERT(memcmp(c.data, data, 128) == 0);
    TEST_ASSERT(ble_chunk_encode(9, 0, 1, data, 129, big_chunk, sizeof(big_chunk)) == 0);
    TEST_ASSERT(ble_chunk_encode(9, 0, 1, data, 128, big_chunk, 131) == 0);

    /* Decoder rejects bad marker/length/count/index/msg id. */
    uint8_t bad[BLE_CHUNK_MAX_LEN_LARGE + 1];
    memset(bad, 0, sizeof(bad));
    bad[0] = BLE_CHUNK_MARKER;
    bad[1] = 1;
    bad[2] = 0;
    bad[3] = 1;
    TEST_ASSERT(ble_chunk_decode(bad, 4, &c));
    bad[0] = 0xA4;
    TEST_ASSERT(!ble_chunk_decode(bad, 4, &c));
    bad[0] = BLE_CHUNK_MARKER;
    TEST_ASSERT(!ble_chunk_decode(bad, 3, &c));
    TEST_ASSERT(ble_chunk_decode(bad, 21, &c));
    TEST_ASSERT(c.data_len == 17);
    TEST_ASSERT(ble_chunk_decode(bad, BLE_CHUNK_MAX_LEN_LARGE, &c));
    TEST_ASSERT(c.data_len == BLE_CHUNK_DATA_MAX_LARGE);
    TEST_ASSERT(!ble_chunk_decode(bad, BLE_CHUNK_MAX_LEN_LARGE + 1, &c));
    bad[1] = 0;
    TEST_ASSERT(!ble_chunk_decode(bad, 4, &c));
    bad[1] = 1;
    bad[3] = 0;
    TEST_ASSERT(!ble_chunk_decode(bad, 4, &c));
    bad[3] = 2;
    bad[2] = 2;
    TEST_ASSERT(!ble_chunk_decode(bad, 4, &c));
    bad[2] = 1;
    TEST_ASSERT(ble_chunk_decode(bad, 4, &c));
    TEST_ASSERT(!ble_chunk_decode(NULL, 4, &c));
    TEST_ASSERT(!ble_chunk_decode(bad, 4, NULL));
}

/* Fragments a frame into default <=20-byte chunks and feeds them in `order`. */
static bool feed_frame_with_order(ble_reassembler_t *r, uint8_t msg_id,
                                  const uint8_t *frame, size_t frame_len,
                                  const uint8_t *order, size_t order_len,
                                  unsigned *complete_count, size_t *out_len,
                                  uint8_t *out_buf)
{
    const uint8_t count = (uint8_t)ble_chunk_count_for_frame(frame_len);
    bool saw_other = false;
    for (size_t oi = 0; oi < order_len; oi++) {
        const uint8_t idx = order[oi];
        const size_t off = (size_t)idx * BLE_CHUNK_DATA_MAX;
        size_t dl = frame_len - off;
        if (dl > BLE_CHUNK_DATA_MAX) {
            dl = BLE_CHUNK_DATA_MAX;
        }
        uint8_t chunk[BLE_CHUNK_MAX_LEN];
        const size_t clen = ble_chunk_encode(msg_id, idx, count, frame + off, dl,
                                             chunk, sizeof(chunk));
        TEST_ASSERT(clen == 4 + dl);
        const ble_reasm_result_t res = ble_reassembler_feed(r, chunk, clen);
        if (res == BLE_REASM_COMPLETE) {
            (*complete_count)++;
            *out_len = r->len;
            memcpy(out_buf, r->buf, r->len);
        } else if (res == BLE_REASM_PROGRESS) {
            TEST_ASSERT(*complete_count == 0);
        } else {
            saw_other = true;
        }
    }
    (void)saw_other;
    return *complete_count > 0;
}

static void feed_chunk(ble_reassembler_t *r, uint8_t msg_id, uint8_t idx, uint8_t count,
                       const uint8_t *data, size_t data_len, ble_reasm_result_t expect)
{
    uint8_t chunk[BLE_CHUNK_MAX_LEN];
    const size_t clen = ble_chunk_encode(msg_id, idx, count, data, data_len,
                                         chunk, sizeof(chunk));
    TEST_ASSERT(clen == 4 + data_len);
    TEST_ASSERT(ble_reassembler_feed(r, chunk, clen) == expect);
}

static void test_reassembly(void)
{
    uint8_t frame[512];
    uint8_t out[512];
    ble_reassembler_t r;
    ble_reassembler_t r2;

    /* Sequential reassembly of a 100-byte frame (7 chunks, last is short). */
    fill_pattern(frame, 100, 0x42);
    ble_reassembler_init(&r);
    unsigned complete = 0;
    size_t out_len = 0;
    uint8_t order[7] = { 0, 1, 2, 3, 4, 5, 6 };
    TEST_ASSERT(feed_frame_with_order(&r, 9, frame, 100, order, 7, &complete, &out_len, out));
    TEST_ASSERT(complete == 1 && out_len == 100 && memcmp(out, frame, 100) == 0);

    /* A completed frame leaves the reassembler idle: an immediate second
     * frame reusing the same msg_id and count must reassemble too. */
    fill_pattern(frame, 100, 0x43);
    complete = 0;
    out_len = 0;
    TEST_ASSERT(feed_frame_with_order(&r, 9, frame, 100, order, 7, &complete, &out_len, out));
    TEST_ASSERT(complete == 1 && out_len == 100 && memcmp(out, frame, 100) == 0);

    /* Single-chunk frame completes immediately. */
    ble_reassembler_init(&r);
    static const uint8_t tiny[7] = { 1, 1, 1, 0, 0, 0xAA, 0xBB };
    feed_chunk(&r, 1, 0, 1, tiny, sizeof(tiny), BLE_REASM_COMPLETE);
    TEST_ASSERT(r.len == 7 && memcmp(r.buf, tiny, 7) == 0);

    /* Out-of-order chunks; the short last chunk arriving first must work. */
    fill_pattern(frame, 100, 0x77);
    ble_reassembler_init(&r);
    complete = 0;
    out_len = 0;
    static const uint8_t shuffled[7] = { 3, 0, 6, 1, 5, 2, 4 };
    TEST_ASSERT(feed_frame_with_order(&r, 42, frame, 100, shuffled, 7, &complete, &out_len, out));
    TEST_ASSERT(complete == 1 && out_len == 100 && memcmp(out, frame, 100) == 0);

    /* Two-chunk frame, last chunk (short) first. */
    fill_pattern(frame, 20, 0x19);
    ble_reassembler_init(&r);
    static const uint8_t rev2[2] = { 1, 0 };
    complete = 0;
    out_len = 0;
    TEST_ASSERT(feed_frame_with_order(&r, 3, frame, 20, rev2, 2, &complete, &out_len, out));
    TEST_ASSERT(complete == 1 && out_len == 20 && memcmp(out, frame, 20) == 0);

    /* Duplicate chunk indices are ignored and must not complete early. */
    fill_pattern(frame, 40, 0x23); /* 3 chunks */
    uint8_t c0[16], c1[16], c2[8];
    memcpy(c0, frame, 16);
    memcpy(c1, frame + 16, 16);
    memcpy(c2, frame + 32, 8);
    ble_reassembler_init(&r);
    feed_chunk(&r, 7, 0, 3, c0, 16, BLE_REASM_PROGRESS);
    feed_chunk(&r, 7, 0, 3, c0, 16, BLE_REASM_IGNORED);
    feed_chunk(&r, 7, 0, 3, c0, 16, BLE_REASM_IGNORED);
    feed_chunk(&r, 7, 1, 3, c1, 16, BLE_REASM_PROGRESS);
    feed_chunk(&r, 7, 1, 3, c1, 16, BLE_REASM_IGNORED);
    feed_chunk(&r, 7, 2, 3, c2, 8, BLE_REASM_COMPLETE);
    TEST_ASSERT(r.len == 40 && memcmp(r.buf, frame, 40) == 0);

    /* Missing chunk never completes; a different msg_id restarts at its chunk. */
    uint8_t frame_b[40];
    fill_pattern(frame_b, sizeof(frame_b), 0x91);
    uint8_t b0[16], b1[16], b2[8];
    memcpy(b0, frame_b, 16);
    memcpy(b1, frame_b + 16, 16);
    memcpy(b2, frame_b + 32, 8);
    ble_reassembler_init(&r);
    feed_chunk(&r, 11, 0, 3, c0, 16, BLE_REASM_PROGRESS);
    feed_chunk(&r, 11, 2, 3, c2, 8, BLE_REASM_PROGRESS); /* chunk 1 missing */
    feed_chunk(&r, 12, 0, 3, b0, 16, BLE_REASM_PROGRESS); /* new msg id drops old */
    feed_chunk(&r, 12, 1, 3, b1, 16, BLE_REASM_PROGRESS);
    feed_chunk(&r, 12, 2, 3, b2, 8, BLE_REASM_COMPLETE);
    TEST_ASSERT(r.len == 40 && memcmp(r.buf, frame_b, 40) == 0);

    /* Same msg_id but a different chunk count also restarts cleanly. */
    ble_reassembler_init(&r);
    feed_chunk(&r, 5, 0, 3, c0, 16, BLE_REASM_PROGRESS);
    feed_chunk(&r, 5, 0, 2, frame, 16, BLE_REASM_PROGRESS);
    feed_chunk(&r, 5, 1, 2, frame + 16, 4, BLE_REASM_COMPLETE);
    TEST_ASSERT(r.len == 20 && memcmp(r.buf, frame, 20) == 0);

    /* Invalid chunks are ignored without disturbing an in-flight frame. */
    ble_reassembler_init(&r);
    feed_chunk(&r, 7, 0, 3, c0, 16, BLE_REASM_PROGRESS);
    uint8_t bad[4] = { 0x00, 7, 1, 3 };
    TEST_ASSERT(ble_reassembler_feed(&r, bad, sizeof(bad)) == BLE_REASM_IGNORED);
    TEST_ASSERT(ble_reassembler_feed(&r, bad, 3) == BLE_REASM_IGNORED);
    uint8_t bad_len[BLE_CHUNK_MAX_LEN_LARGE + 1];
    memset(bad_len, 0, sizeof(bad_len));
    bad_len[0] = BLE_CHUNK_MARKER;
    bad_len[1] = 7;
    bad_len[2] = 1;
    bad_len[3] = 3;
    TEST_ASSERT(ble_reassembler_feed(&r, bad_len, BLE_CHUNK_MAX_LEN_LARGE + 1) ==
                BLE_REASM_IGNORED);
    bad_len[3] = 33; /* exceeds 512-byte frame limit */
    TEST_ASSERT(ble_reassembler_feed(&r, bad_len, 20) == BLE_REASM_IGNORED);
    feed_chunk(&r, 7, 1, 3, c1, 16, BLE_REASM_PROGRESS);
    feed_chunk(&r, 7, 2, 3, c2, 8, BLE_REASM_COMPLETE);
    TEST_ASSERT(r.len == 40 && memcmp(r.buf, frame, 40) == 0);

    /* A complete 512-byte frame (32 chunks) reassembles; 513 cannot be sent. */
    fill_pattern(frame, 512, 0x55);
    ble_reassembler_init(&r);
    for (uint8_t i = 0; i < 32; i++) {
        const size_t off = (size_t)i * 16;
        ble_reasm_result_t exp = (i == 31) ? BLE_REASM_COMPLETE : BLE_REASM_PROGRESS;
        uint8_t chunk[BLE_CHUNK_MAX_LEN];
        size_t clen = ble_chunk_encode(200, i, 32, frame + off, 16, chunk, sizeof(chunk));
        TEST_ASSERT(clen == 20);
        TEST_ASSERT(ble_reassembler_feed(&r, chunk, clen) == exp);
    }
    TEST_ASSERT(r.len == 512 && memcmp(r.buf, frame, 512) == 0);

    /* Negotiated large chunks: 100-byte frame as 64 + 36, out of order. */
    fill_pattern(frame, 100, 0x77);
    ble_reassembler_init(&r);
    TEST_ASSERT(ble_chunk_count_for_frame_ex(100, 64) == 2);
    uint8_t big_chunk[BLE_CHUNK_MAX_LEN_LARGE];
    size_t blen = ble_chunk_encode(201, 1, 2, frame + 64, 36, big_chunk, sizeof(big_chunk));
    TEST_ASSERT(blen == 40);
    TEST_ASSERT(ble_reassembler_feed(&r, big_chunk, blen) == BLE_REASM_PROGRESS);
    blen = ble_chunk_encode(201, 0, 2, frame, 64, big_chunk, sizeof(big_chunk));
    TEST_ASSERT(blen == 68);
    TEST_ASSERT(ble_reassembler_feed(&r, big_chunk, blen) == BLE_REASM_COMPLETE);
    TEST_ASSERT(r.len == 100 && memcmp(r.buf, frame, 100) == 0);

    /* A full 512-byte frame as 4 x 128 data bytes reassembles. */
    fill_pattern(frame, 512, 0x66);
    ble_reassembler_init(&r);
    TEST_ASSERT(ble_chunk_count_for_frame_ex(512, 128) == 4);
    for (uint8_t i = 0; i < 4; i++) {
        blen = ble_chunk_encode(202, i, 4, frame + (size_t)i * 128, 128,
                                big_chunk, sizeof(big_chunk));
        TEST_ASSERT(blen == BLE_CHUNK_MAX_LEN_LARGE);
        const ble_reasm_result_t exp = (i == 3) ? BLE_REASM_COMPLETE : BLE_REASM_PROGRESS;
        TEST_ASSERT(ble_reassembler_feed(&r, big_chunk, blen) == exp);
    }
    TEST_ASSERT(r.len == 512 && memcmp(r.buf, frame, 512) == 0);

    /* Separate reassembler instances keep independent state. */
    ble_reassembler_init(&r);
    ble_reassembler_init(&r2);
    fill_pattern(frame, 100, 0x31);
    uint8_t frame2[100];
    fill_pattern(frame2, 100, 0xC3);
    for (uint8_t i = 0; i < 6; i++) {
        feed_chunk(&r, 1, i, 7, frame + i * 16, 16, BLE_REASM_PROGRESS);
        feed_chunk(&r2, 2, i, 7, frame2 + i * 16, 16, BLE_REASM_PROGRESS);
    }
    feed_chunk(&r, 1, 6, 7, frame + 96, 4, BLE_REASM_COMPLETE);
    TEST_ASSERT(r.len == 100 && memcmp(r.buf, frame, 100) == 0);
    TEST_ASSERT(r2.active);
    feed_chunk(&r2, 2, 6, 7, frame2 + 96, 4, BLE_REASM_COMPLETE);
    TEST_ASSERT(r2.len == 100 && memcmp(r2.buf, frame2, 100) == 0);

    ble_reassembler_reset(&r);
    TEST_ASSERT(!r.active && r.len == 0);
    ble_reassembler_reset(NULL);
    ble_reassembler_init(NULL);
    TEST_ASSERT(ble_reassembler_feed(NULL, bad, 4) == BLE_REASM_IGNORED);
    TEST_ASSERT(ble_reassembler_feed(&r, NULL, 0) == BLE_REASM_IGNORED);

    /* Separate outgoing message-id counters wrap 255 -> 1 and never emit 0. */
    ble_msg_id_t ids_a, ids_b;
    ble_msg_id_init(&ids_a);
    ble_msg_id_init(&ids_b);
    for (int i = 1; i <= 255; i++) {
        TEST_ASSERT(ble_msg_id_next(&ids_a) == (uint8_t)i);
    }
    TEST_ASSERT(ble_msg_id_next(&ids_a) == 1);
    TEST_ASSERT(ble_msg_id_next(&ids_a) == 2);
    TEST_ASSERT(ble_msg_id_next(&ids_b) == 1);
    ble_msg_id_init(NULL);
    TEST_ASSERT(ble_msg_id_next(NULL) == 1);
}

static void test_pong_status(void)
{
    uint8_t buf[128];
    ble_pong_payload_t p = {
        .protocol_version = 1,
        .fw_major = 1,
        .fw_minor = 2,
        .fw_patch = 3,
        .capabilities = BLE_CAP_ALL,
        .mode = 1,
    };
    size_t n = ble_build_pong(&p, buf, sizeof(buf));
    TEST_ASSERT(n == 7);
    TEST_ASSERT(buf[0] == 1 && buf[1] == 1 && buf[2] == 2 && buf[3] == 3);
    TEST_ASSERT(buf[4] == 0xFF && buf[5] == 0x07 && buf[6] == 1);
    TEST_ASSERT(ble_build_pong(&p, buf, 6) == 0);
    TEST_ASSERT(ble_build_pong(NULL, buf, sizeof(buf)) == 0);
    ble_pong_payload_t po;
    TEST_ASSERT(ble_parse_pong(buf, 7, &po));
    TEST_ASSERT(po.protocol_version == 1 && po.fw_major == 1 && po.fw_minor == 2 &&
                po.fw_patch == 3 && po.capabilities == BLE_CAP_ALL && po.mode == 1);
    TEST_ASSERT(!ble_parse_pong(buf, 6, &po));
    TEST_ASSERT(!ble_parse_pong(buf, 8, &po));
    TEST_ASSERT(!ble_parse_pong(NULL, 7, &po));
    TEST_ASSERT(!ble_parse_pong(buf, 7, NULL));

    ble_status_payload_t s;
    memset(&s, 0, sizeof(s));
    s.mode = 1;
    s.flags = BLE_STATUS_FLAG_MODULE_CONNECTED | BLE_STATUS_FLAG_DEVICE_INFO_READY |
              BLE_STATUS_FLAG_PARAMS_LOADED | BLE_STATUS_FLAG_ELRS_VALID |
              BLE_STATUS_FLAG_ELRS_CONNECTED | BLE_STATUS_FLAG_ELRS_ARMED |
              BLE_STATUS_FLAG_ELRS_MODEL_MISMATCH | BLE_STATUS_FLAG_BLE_OWNS_CONFIG;
    s.param_count = 42;
    s.device_id = BLE_STATUS_MODULE_ID;
    s.param_revision = 0x11223344u;
    s.uptime_ms = 0x55667788u;
    s.fw_major = 3;
    s.fw_minor = 5;
    s.fw_patch = 9;
    strcpy(s.module_name, "ELRS 2.4GHz TX");
    strcpy(s.elrs_message, "ARMED LQ 100");
    n = ble_build_status(&s, buf, sizeof(buf));
    TEST_ASSERT(n == 17 + strlen(s.module_name) + strlen(s.elrs_message));
    TEST_ASSERT(buf[0] == 1 && buf[1] == 0xFF && buf[2] == 42 && buf[3] == 0xEE);
    TEST_ASSERT(buf[4] == 0x44 && buf[5] == 0x33 && buf[6] == 0x22 && buf[7] == 0x11);
    TEST_ASSERT(buf[8] == 0x88 && buf[9] == 0x77 && buf[10] == 0x66 && buf[11] == 0x55);
    TEST_ASSERT(buf[12] == 3 && buf[13] == 5 && buf[14] == 9);
    TEST_ASSERT(buf[15] == 14);
    TEST_ASSERT(memcmp(&buf[16], "ELRS 2.4GHz TX", 14) == 0);
    TEST_ASSERT(buf[30] == 12);
    TEST_ASSERT(memcmp(&buf[31], "ARMED LQ 100", 12) == 0);

    ble_status_payload_t sp;
    TEST_ASSERT(ble_parse_status(buf, n, &sp));
    TEST_ASSERT(sp.mode == 1 && sp.flags == 0xFF && sp.param_count == 42 &&
                sp.device_id == 0xEE && sp.param_revision == 0x11223344u &&
                sp.uptime_ms == 0x55667788u && sp.fw_major == 3 && sp.fw_minor == 5 &&
                sp.fw_patch == 9 && sp.module_name_len == 14 && sp.elrs_message_len == 12);
    TEST_ASSERT(strcmp(sp.module_name, "ELRS 2.4GHz TX") == 0);
    TEST_ASSERT(strcmp(sp.elrs_message, "ARMED LQ 100") == 0);

    /* Max lengths: 31-byte name and 23-byte message. */
    ble_status_payload_t smax;
    memset(&smax, 0, sizeof(smax));
    memset(smax.module_name, 'N', 31);
    smax.module_name[31] = '\0';
    memset(smax.elrs_message, 'M', 23);
    smax.elrs_message[23] = '\0';
    smax.device_id = 0xEE;
    n = ble_build_status(&smax, buf, sizeof(buf));
    TEST_ASSERT(n == 17 + 31 + 23);
    TEST_ASSERT(ble_parse_status(buf, n, &sp));
    TEST_ASSERT(sp.module_name_len == 31 && sp.elrs_message_len == 23);
    TEST_ASSERT(strlen(sp.module_name) == 31 && strlen(sp.elrs_message) == 23);

    /* Full arrays without a NUL are capped to the field limits (31/23). */
    ble_status_payload_t slong;
    memset(&slong, 0, sizeof(slong));
    memset(slong.module_name, 'A', sizeof(slong.module_name));
    memset(slong.elrs_message, 'B', sizeof(slong.elrs_message));
    n = ble_build_status(&slong, buf, sizeof(buf));
    TEST_ASSERT(n == 17 + 31 + 23);
    TEST_ASSERT(ble_parse_status(buf, n, &sp));
    TEST_ASSERT(sp.module_name_len == 31 && sp.elrs_message_len == 23);

    /* Malformed status payloads. */
    TEST_ASSERT(!ble_parse_status(buf, 16, &sp));
    TEST_ASSERT(!ble_parse_status(buf, n - 1, &sp));
    TEST_ASSERT(!ble_parse_status(buf, n + 1, &sp));
    TEST_ASSERT(!ble_parse_status(NULL, n, &sp));
    TEST_ASSERT(!ble_parse_status(buf, n, NULL));
    uint8_t bad[128];
    memcpy(bad, buf, n);
    bad[15] = 32;
    TEST_ASSERT(!ble_parse_status(bad, n, &sp));
    memcpy(bad, buf, n);
    bad[16 + 31] = 24;
    TEST_ASSERT(!ble_parse_status(bad, n, &sp));
    TEST_ASSERT(ble_build_status(&s, buf, 10) == 0);
    TEST_ASSERT(ble_build_status(NULL, buf, sizeof(buf)) == 0);
}

static void test_small_payloads(void)
{
    uint8_t buf[16];
    uint8_t st = 0xFF;
    size_t n = 0;

    for (uint8_t s = 0; s <= 4; s++) {
        TEST_ASSERT(ble_build_config_enter_response(s, buf, sizeof(buf)) == 1);
        TEST_ASSERT(ble_parse_config_enter_response(buf, 1, &st) && st == s);
    }
    for (uint8_t s = 0; s <= 3; s++) {
        TEST_ASSERT(ble_build_config_exit_response(s, buf, sizeof(buf)) == 1);
        TEST_ASSERT(ble_parse_config_exit_response(buf, 1, &st) && st == s);
    }
    TEST_ASSERT(!ble_parse_config_enter_response(buf, 2, &st));
    TEST_ASSERT(!ble_parse_config_exit_response(buf, 0, &st));
    TEST_ASSERT(ble_build_config_enter_response(0, NULL, 1) == 0);
    TEST_ASSERT(ble_build_config_exit_response(0, buf, 0) == 0);

    uint8_t dev = 0, field = 0;
    n = ble_build_get_param_request(0xEE, 0x07, buf, sizeof(buf));
    TEST_ASSERT(n == 2 && buf[0] == 0xEE && buf[1] == 0x07);
    TEST_ASSERT(ble_parse_get_param_request(buf, 2, &dev, &field));
    TEST_ASSERT(dev == 0xEE && field == 0x07);
    TEST_ASSERT(!ble_parse_get_param_request(buf, 1, &dev, &field));
    TEST_ASSERT(!ble_parse_get_param_request(buf, 3, &dev, &field));
    TEST_ASSERT(ble_build_get_param_request(1, 2, buf, 1) == 0);

    /* WRITE_PARAM request */
    uint8_t val[BLE_PARAM_VALUE_MAX];
    fill_pattern(val, sizeof(val), 0x61);
    n = ble_build_write_param_request(0xEE, 0x05, val, 1, buf, sizeof(buf));
    TEST_ASSERT(n == 5 && buf[0] == 0xEE && buf[1] == 0x05 && buf[2] == 1 &&
                buf[3] == 0 && buf[4] == val[0]);
    ble_write_param_request_t wr;
    TEST_ASSERT(ble_parse_write_param_request(buf, n, &wr));
    TEST_ASSERT(wr.device_id == 0xEE && wr.field_id == 0x05 && wr.value_len == 1 &&
                memcmp(wr.value, val, 1) == 0);

    uint8_t wbuf[4 + BLE_PARAM_VALUE_MAX];
    n = ble_build_write_param_request(0xEE, 0x20, val, sizeof(val), wbuf, sizeof(wbuf));
    TEST_ASSERT(n == 4 + 57);
    TEST_ASSERT(n == 61);
    TEST_ASSERT(ble_parse_write_param_request(wbuf, n, &wr));
    TEST_ASSERT(wr.value_len == 57 && memcmp(wr.value, val, 57) == 0);
    TEST_ASSERT(ble_build_write_param_request(0xEE, 1, val, 0, wbuf, sizeof(wbuf)) == 0);
    TEST_ASSERT(ble_build_write_param_request(0xEE, 1, val, 58, wbuf, sizeof(wbuf)) == 0);
    TEST_ASSERT(ble_build_write_param_request(0xEE, 1, NULL, 1, wbuf, sizeof(wbuf)) == 0);
    TEST_ASSERT(ble_build_write_param_request(0xEE, 1, val, 4, wbuf, 7) == 0);

    TEST_ASSERT(!ble_parse_write_param_request(wbuf, 3, &wr));
    TEST_ASSERT(!ble_parse_write_param_request(wbuf, n - 1, &wr));
    TEST_ASSERT(!ble_parse_write_param_request(wbuf, n + 1, &wr));
    TEST_ASSERT(!ble_parse_write_param_request(NULL, n, &wr));
    TEST_ASSERT(!ble_parse_write_param_request(wbuf, n, NULL));
    uint8_t bad_w[8] = { 0xEE, 1, 0x00, 0x00, 0x01 };
    TEST_ASSERT(!ble_parse_write_param_request(bad_w, 6, &wr)); /* VL=0 */
    bad_w[2] = 0x3A; /* 58 */
    TEST_ASSERT(!ble_parse_write_param_request(bad_w, 8, &wr));
    bad_w[2] = 0x02;
    TEST_ASSERT(!ble_parse_write_param_request(bad_w, 7, &wr)); /* VL mismatch */

    for (uint8_t s = 0; s <= 7; s++) {
        TEST_ASSERT(ble_build_write_response(s, buf, sizeof(buf)) == 1);
        TEST_ASSERT(ble_parse_write_response(buf, 1, &st) && st == s);
    }
    TEST_ASSERT(!ble_parse_write_response(buf, 0, &st));
    TEST_ASSERT(!ble_parse_write_response(buf, 2, &st));
    TEST_ASSERT(ble_build_write_response(0, buf, 0) == 0);

    for (uint8_t s = 0; s <= 3; s++) {
        TEST_ASSERT(ble_build_reload_response(s, buf, sizeof(buf)) == 1);
        TEST_ASSERT(ble_parse_reload_response(buf, 1, &st) && st == s);
    }
    TEST_ASSERT(!ble_parse_reload_response(buf, 0, &st));
    TEST_ASSERT(!ble_parse_reload_response(buf, 3, &st));
    TEST_ASSERT(ble_build_reload_response(0, NULL, 1) == 0);
}

static void test_param_descriptor(void)
{
    uint8_t buf[600];
    uint8_t frame[600];
    ble_param_descriptor_t d;
    memset(&d, 0, sizeof(d));
    d.status = 0;
    d.device_id = 0xEE;
    d.field_id = 7;
    d.parent = 2;
    d.type = (uint8_t)(BLE_PARAM_HIDDEN_FLAG | BLE_PARAM_TYPE_SELECT);
    d.decimals = 2;
    d.string_max_len = 17;
    d.step = -5;
    d.value = 3;
    d.min = -10;
    d.max = 100;
    d.default_value = 1;
    d.float_value = 1.25f;
    d.float_min = -2.5f;
    d.float_max = 3.75f;
    d.float_default = 0.5f;
    strcpy(d.name, "Packet Rate");
    strcpy(d.unit, "Hz");
    strcpy(d.text, "50Hz;100Hz;250Hz;500Hz");

    const size_t n = ble_build_param_descriptor(&d, buf, sizeof(buf));
    TEST_ASSERT(n == 49 + strlen(d.name) + strlen(d.unit) + strlen(d.text));
    TEST_ASSERT(buf[0] == 0);
    TEST_ASSERT(buf[1] == 0xEE && buf[2] == 7 && buf[3] == 2);
    TEST_ASSERT(buf[4] == 0x89 && buf[5] == 2 && buf[6] == 17);
    TEST_ASSERT(buf[7] == 0 && buf[8] == 0);
    TEST_ASSERT((int32_t)((uint32_t)buf[9] | ((uint32_t)buf[10] << 8) |
                          ((uint32_t)buf[11] << 16) | ((uint32_t)buf[12] << 24)) == -5);
    TEST_ASSERT(buf[13] == 3 && buf[14] == 0 && buf[15] == 0 && buf[16] == 0);
    TEST_ASSERT(buf[45] == strlen(d.name));
    TEST_ASSERT(memcmp(&buf[46], d.name, strlen(d.name)) == 0);
    const size_t lu_off = 46 + strlen(d.name);
    TEST_ASSERT(buf[lu_off] == 2);
    TEST_ASSERT(memcmp(&buf[lu_off + 1], "Hz", 2) == 0);
    const size_t lt_off = 47 + strlen(d.name) + 2;
    TEST_ASSERT(buf[lt_off] == (strlen(d.text) & 0xFFu));
    TEST_ASSERT(buf[lt_off + 1] == (strlen(d.text) >> 8));
    TEST_ASSERT(memcmp(&buf[lt_off + 2], d.text, strlen(d.text)) == 0);

    ble_param_descriptor_t p;
    TEST_ASSERT(ble_parse_param_response(buf, n, &p));
    TEST_ASSERT(p.status == 0 && p.device_id == 0xEE && p.field_id == 7 && p.parent == 2);
    TEST_ASSERT(p.type == 0x89 && p.decimals == 2 && p.string_max_len == 17);
    TEST_ASSERT(p.step == -5 && p.value == 3 && p.min == -10 && p.max == 100 &&
                p.default_value == 1);
    TEST_ASSERT(p.float_value == 1.25f && p.float_min == -2.5f &&
                p.float_max == 3.75f && p.float_default == 0.5f);
    TEST_ASSERT(p.name_len == strlen(d.name) && strcmp(p.name, d.name) == 0);
    TEST_ASSERT(p.unit_len == 2 && strcmp(p.unit, "Hz") == 0);
    TEST_ASSERT(p.text_len == strlen(d.text) && strcmp(p.text, d.text) == 0);

    /* Maximum descriptor: 31-byte name, 16-byte unit, 320-byte text (416 bytes). */
    ble_param_descriptor_t dmax;
    memset(&dmax, 0, sizeof(dmax));
    dmax.device_id = 0xEE;
    dmax.field_id = 63;
    memset(dmax.name, 'N', 31);
    dmax.name[31] = '\0';
    memset(dmax.unit, 'U', 16);
    dmax.unit[16] = '\0';
    memset(dmax.text, 'T', 320);
    dmax.text[320] = '\0';
    const size_t nmax = ble_build_param_descriptor(&dmax, buf, sizeof(buf));
    TEST_ASSERT(nmax == 49 + 31 + 16 + 320);
    TEST_ASSERT(nmax == 416);
    TEST_ASSERT(nmax <= BLE_PROTO_MAX_PAYLOAD);
    TEST_ASSERT(ble_parse_param_response(buf, nmax, &p));
    TEST_ASSERT(p.name_len == 31 && p.unit_len == 16 && p.text_len == 320);
    TEST_ASSERT(strlen(p.name) == 31 && strlen(p.unit) == 16 && strlen(p.text) == 320);

    /* ELRS Model Match unit " (ID: 02)" (9 bytes) survives the round trip. */
    ble_param_descriptor_t dm;
    memset(&dm, 0, sizeof(dm));
    dm.device_id = 0xEE;
    dm.field_id = 9;
    strcpy(dm.name, "Model Match");
    strcpy(dm.unit, " (ID: 02)");
    strcpy(dm.text, "Off;On");
    uint8_t mbuf[128];
    const size_t mid = ble_build_param_descriptor(&dm, mbuf, sizeof(mbuf));
    TEST_ASSERT(ble_parse_param_response(mbuf, mid, &p));
    TEST_ASSERT(p.unit_len == 9 && strcmp(p.unit, " (ID: 02)") == 0);

    /* Full frame -> chunk transport -> frame -> descriptor pipeline. */
    const size_t fn = ble_frame_encode(BLE_OP_PARAM_RESP, 9, buf, nmax, frame, sizeof(frame));
    TEST_ASSERT(fn == 7 + 416);
    const uint8_t count = (uint8_t)ble_chunk_count_for_frame(fn);
    TEST_ASSERT(count == 27);
    ble_reassembler_t r;
    ble_reassembler_init(&r);
    uint8_t out_frame[BLE_PROTO_MAX_FRAME];
    size_t out_len = 0;
    bool complete = false;
    for (uint8_t i = 0; i < count; i++) {
        const size_t off = (size_t)i * 16;
        size_t dl = fn - off;
        if (dl > 16) {
            dl = 16;
        }
        uint8_t chunk[BLE_CHUNK_MAX_LEN];
        const size_t clen = ble_chunk_encode(77, i, count, frame + off, dl, chunk, sizeof(chunk));
        TEST_ASSERT(clen == 4 + dl);
        const ble_reasm_result_t res = ble_reassembler_feed(&r, chunk, clen);
        if (res == BLE_REASM_COMPLETE) {
            complete = true;
            out_len = r.len;
            memcpy(out_frame, r.buf, r.len);
        }
    }
    TEST_ASSERT(complete && out_len == fn);
    ble_frame_t fv;
    TEST_ASSERT(ble_frame_decode(out_frame, out_len, &fv));
    TEST_ASSERT(fv.opcode == BLE_OP_PARAM_RESP && fv.seq == 9);
    TEST_ASSERT(ble_parse_param_response(fv.payload, fv.payload_len, &p));
    TEST_ASSERT(p.text_len == 320 && p.field_id == 63);

    /* Error status payload is a single byte. */
    for (uint8_t s = 1; s <= 5; s++) {
        TEST_ASSERT(ble_build_param_response_status(s, buf, sizeof(buf)) == 1);
        TEST_ASSERT(buf[0] == s);
        TEST_ASSERT(ble_parse_param_response(buf, 1, &p));
        TEST_ASSERT(p.status == s && p.name_len == 0 && p.text_len == 0);
    }
    TEST_ASSERT(ble_build_param_response_status(0, buf, 0) == 0);
    TEST_ASSERT(!ble_parse_param_response(buf, 0, &p));
    buf[1] = 0;
    TEST_ASSERT(!ble_parse_param_response(buf, 2, &p));

    /* Builder buffer too small / NULL. */
    const size_t dn = ble_build_param_descriptor(&d, buf, sizeof(buf));
    TEST_ASSERT(dn > 0);
    TEST_ASSERT(ble_build_param_descriptor(&d, buf, dn - 1) == 0);
    TEST_ASSERT(ble_build_param_descriptor(NULL, buf, sizeof(buf)) == 0);
    TEST_ASSERT(ble_build_param_descriptor(&d, NULL, sizeof(buf)) == 0);

    /* Malformed descriptors: truncated, trailing byte, oversized length fields. */
    TEST_ASSERT(!ble_parse_param_response(buf, dn - 1, &p));
    buf[dn] = 0;
    TEST_ASSERT(!ble_parse_param_response(buf, dn + 1, &p));
    TEST_ASSERT(!ble_parse_param_response(NULL, dn, &p));
    TEST_ASSERT(!ble_parse_param_response(buf, dn, NULL));
    uint8_t copy[600];
    memcpy(copy, buf, dn);
    copy[45] = 32;
    TEST_ASSERT(!ble_parse_param_response(copy, dn, &p));
    memcpy(copy, buf, dn);
    copy[46 + strlen(d.name)] = 17;
    TEST_ASSERT(!ble_parse_param_response(copy, dn, &p));
    memcpy(copy, buf, dn);
    copy[47 + strlen(d.name) + 2] = (uint8_t)((321u) & 0xFFu);
    copy[48 + strlen(d.name) + 2] = (uint8_t)(321u >> 8);
    TEST_ASSERT(!ble_parse_param_response(copy, dn, &p));
    /* A descriptor without status byte cannot be parsed. */
    TEST_ASSERT(!ble_parse_param_response(buf + 1, dn - 1, &p));
    /* Minimum descriptor (empty strings). */
    ble_param_descriptor_t de;
    memset(&de, 0, sizeof(de));
    de.device_id = 0xEE;
    const size_t ne = ble_build_param_descriptor(&de, buf, sizeof(buf));
    TEST_ASSERT(ne == 49);
    TEST_ASSERT(ble_parse_param_response(buf, ne, &p));
    TEST_ASSERT(p.name[0] == '\0' && p.unit[0] == '\0' && p.text[0] == '\0');
    TEST_ASSERT(p.name_len == 0 && p.unit_len == 0 && p.text_len == 0);
    TEST_ASSERT(!ble_parse_param_response(buf, 48, &p));
}

static void test_telemetry(void)
{
    uint8_t payload[BLE_TELEMETRY_PAYLOAD_LEN];
    ble_telemetry_payload_t t;
    memset(&t, 0, sizeof(t));
    t.flags = BLE_TLM_FLAG_LINK_VALID | BLE_TLM_FLAG_ELRS_VALID |
              BLE_TLM_FLAG_BATTERY_VALID | BLE_TLM_FLAG_GPS_VALID |
              BLE_TLM_FLAG_ATTITUDE_VALID | BLE_TLM_FLAG_FLIGHT_MODE_VALID |
              BLE_TLM_FLAG_CHANNELS_VALID | BLE_TLM_FLAG_MODULE_CONNECTED;
    t.mode = 1;
    t.elrs_flags = BLE_ELRS_FLAG_CONNECTED | BLE_ELRS_FLAG_ARMED |
                   BLE_ELRS_FLAG_MODEL_MISMATCH;
    t.uptime_ms = 0x12345678u;
    t.uplink_rssi1 = 61;
    t.uplink_rssi2 = 59;
    t.uplink_lq = 97;
    t.uplink_snr = -7;
    t.active_antenna = 1;
    t.rf_mode = 7;
    t.tx_power = 4;
    t.downlink_rssi = 55;
    t.downlink_lq = 99;
    t.downlink_snr = -3;
    t.pkts_good = 0x1234u;
    t.pkts_bad = 9;
    strcpy(t.elrs_message, "ARMED");
    t.battery_voltage_dv = 168;
    t.battery_current_da = -25;
    t.battery_capacity_mah = 1234;
    t.battery_remaining_pct = 87;
    t.battery_cell_count = 4;
    t.gps_latitude = 312304000;
    t.gps_longitude = -1214735000;
    t.gps_groundspeed = 456;
    t.gps_heading = 27450;
    t.gps_altitude = 1123;
    t.gps_satellites = 12;
    t.attitude_pitch = -520;
    t.attitude_roll = 340;
    t.attitude_yaw = 12345;
    strcpy(t.flight_mode, "ANGLE");
    t.rx_model_id = 5;
    for (uint16_t i = 0; i < BLE_TELEMETRY_CHANNELS; i++) {
        t.channels[i] = (uint16_t)(172u + i * 100u);
    }

    TEST_ASSERT(ble_build_telemetry(&t, payload, sizeof(payload)) == 128);
    TEST_ASSERT(payload[0] == 0xFF && payload[1] == 1 && payload[2] == 0x07 && payload[3] == 0);
    TEST_ASSERT(payload[4] == 0x78 && payload[5] == 0x56 && payload[6] == 0x34 && payload[7] == 0x12);
    TEST_ASSERT(payload[8] == 61 && payload[9] == 59 && payload[10] == 97 && payload[11] == (uint8_t)-7);
    TEST_ASSERT(payload[12] == 1 && payload[13] == 7 && payload[14] == 4);
    TEST_ASSERT(payload[15] == 55 && payload[16] == 99 && payload[17] == (uint8_t)-3);
    TEST_ASSERT(payload[18] == 0x34 && payload[19] == 0x12 && payload[20] == 9 && payload[21] == 0);
    TEST_ASSERT(memcmp(&payload[22], "ARMED", 5) == 0);
    for (size_t i = 27; i < 46; i++) {
        TEST_ASSERT(payload[i] == 0);
    }
    TEST_ASSERT(payload[46] == 0xA8 && payload[47] == 0x00);
    TEST_ASSERT(payload[48] == (uint8_t)-25 && payload[49] == 0xFF);
    TEST_ASSERT(payload[50] == (1234u & 0xFFu) && payload[51] == (1234u >> 8));
    TEST_ASSERT(payload[54] == 87 && payload[55] == 4);
    TEST_ASSERT(payload[56] == (uint8_t)(312304000u & 0xFFu));
    TEST_ASSERT(payload[60] == (uint8_t)((uint32_t)-1214735000 & 0xFFu));
    TEST_ASSERT(payload[64] == (uint8_t)(456 & 0xFFu) && payload[65] == (uint8_t)(456 >> 8));
    TEST_ASSERT(payload[66] == (uint8_t)(27450 & 0xFFu) && payload[67] == (uint8_t)(27450 >> 8));
    TEST_ASSERT(payload[68] == (uint8_t)(1123 & 0xFFu) && payload[69] == (uint8_t)(1123 >> 8));
    TEST_ASSERT(payload[70] == 12 && payload[71] == 0);
    TEST_ASSERT(payload[72] == (uint8_t)-520 && payload[73] == (uint8_t)(-520 >> 8));
    TEST_ASSERT(payload[74] == (uint8_t)(340 & 0xFF) && payload[75] == (uint8_t)(340 >> 8));
    TEST_ASSERT(payload[76] == (uint8_t)(12345 & 0xFF) && payload[77] == (uint8_t)(12345 >> 8));
    TEST_ASSERT(memcmp(&payload[78], "ANGLE", 5) == 0);
    for (size_t i = 83; i < 94; i++) {
        TEST_ASSERT(payload[i] == 0);
    }
    for (size_t i = 0; i < 16; i++) {
        const uint16_t ch = (uint16_t)(172u + i * 100u);
        TEST_ASSERT(payload[94 + i * 2] == (uint8_t)(ch & 0xFFu));
        TEST_ASSERT(payload[94 + i * 2 + 1] == (uint8_t)(ch >> 8));
    }
    TEST_ASSERT(payload[126] == 5 && payload[127] == 0);

    ble_telemetry_payload_t p;
    TEST_ASSERT(ble_parse_telemetry(payload, 128, &p));
    TEST_ASSERT(p.flags == 0xFF && p.mode == 1 && p.elrs_flags == 0x07);
    TEST_ASSERT(p.uptime_ms == 0x12345678u);
    TEST_ASSERT(p.uplink_rssi1 == 61 && p.uplink_rssi2 == 59 && p.uplink_lq == 97 &&
                p.uplink_snr == -7 && p.active_antenna == 1 && p.rf_mode == 7 &&
                p.tx_power == 4 && p.downlink_rssi == 55 && p.downlink_lq == 99 &&
                p.downlink_snr == -3 && p.pkts_good == 0x1234u && p.pkts_bad == 9);
    TEST_ASSERT(strcmp(p.elrs_message, "ARMED") == 0);
    TEST_ASSERT(p.battery_voltage_dv == 168 && p.battery_current_da == -25 &&
                p.battery_capacity_mah == 1234 && p.battery_remaining_pct == 87 &&
                p.battery_cell_count == 4);
    TEST_ASSERT(p.gps_latitude == 312304000 && p.gps_longitude == -1214735000 &&
                p.gps_groundspeed == 456 && p.gps_heading == 27450 &&
                p.gps_altitude == 1123 && p.gps_satellites == 12);
    TEST_ASSERT(p.attitude_pitch == -520 && p.attitude_roll == 340 && p.attitude_yaw == 12345);
    TEST_ASSERT(strcmp(p.flight_mode, "ANGLE") == 0);
    TEST_ASSERT(p.rx_model_id == 5);
    for (size_t i = 0; i < 16; i++) {
        TEST_ASSERT(p.channels[i] == (uint16_t)(172u + i * 100u));
    }

    /* Maximum string field lengths (23 and 15 chars, plus NUL). */
    ble_telemetry_payload_t ts;
    memset(&ts, 0, sizeof(ts));
    memset(ts.elrs_message, 'M', 23);
    ts.elrs_message[23] = '\0';
    memset(ts.flight_mode, 'F', 15);
    ts.flight_mode[15] = '\0';
    TEST_ASSERT(ble_build_telemetry(&ts, payload, sizeof(payload)) == 128);
    TEST_ASSERT(memcmp(&payload[22], ts.elrs_message, 23) == 0 && payload[45] == 0);
    TEST_ASSERT(memcmp(&payload[78], ts.flight_mode, 15) == 0 && payload[93] == 0);
    TEST_ASSERT(ble_parse_telemetry(payload, 128, &p));
    TEST_ASSERT(strlen(p.elrs_message) == 23 && strcmp(p.elrs_message, ts.elrs_message) == 0);
    TEST_ASSERT(strlen(p.flight_mode) == 15 && strcmp(p.flight_mode, ts.flight_mode) == 0);

    /* A full field without NUL is truncated to the NUL-terminated struct limit. */
    uint8_t raw[128];
    memset(raw, 0, sizeof(raw));
    memset(&raw[22], 'X', 24);
    memset(&raw[78], 'Y', 16);
    TEST_ASSERT(ble_parse_telemetry(raw, 128, &p));
    TEST_ASSERT(strlen(p.elrs_message) == 23 && p.elrs_message[23] == '\0');
    TEST_ASSERT(strlen(p.flight_mode) == 15 && p.flight_mode[15] == '\0');

    /* Input validation. */
    TEST_ASSERT(ble_build_telemetry(&t, payload, 127) == 0);
    TEST_ASSERT(ble_build_telemetry(NULL, payload, 128) == 0);
    TEST_ASSERT(ble_build_telemetry(&t, NULL, 128) == 0);
    TEST_ASSERT(!ble_parse_telemetry(raw, 127, &p));
    TEST_ASSERT(!ble_parse_telemetry(raw, 129, &p));
    TEST_ASSERT(!ble_parse_telemetry(NULL, 128, &p));
    TEST_ASSERT(!ble_parse_telemetry(raw, 128, NULL));

    /* Telemetry event frame through chunk transport (135-byte frame, 9 chunks). */
    TEST_ASSERT(ble_build_telemetry(&t, payload, sizeof(payload)) == 128);
    uint8_t frame[BLE_PROTO_MAX_FRAME];
    const size_t fn = ble_frame_encode(BLE_OP_TELEMETRY_EVENT, 0, payload, 128,
                                       frame, sizeof(frame));
    TEST_ASSERT(fn == 135);
    const uint8_t count = (uint8_t)ble_chunk_count_for_frame(fn);
    TEST_ASSERT(count == 9);
    ble_reassembler_t r;
    ble_reassembler_init(&r);
    uint8_t out[BLE_PROTO_MAX_FRAME];
    size_t out_len = 0;
    bool complete = false;
    for (uint8_t i = 0; i < count; i++) {
        uint8_t chunk[BLE_CHUNK_MAX_LEN];
        const size_t clen = ble_chunk_encode(7, i, count, frame + i * 16,
                                             (fn - i * 16 > 16) ? 16 : fn - i * 16,
                                             chunk, sizeof(chunk));
        TEST_ASSERT(ble_reassembler_feed(&r, chunk, clen) ==
                    (i == count - 1 ? BLE_REASM_COMPLETE : BLE_REASM_PROGRESS));
        if (i == count - 1) {
            complete = true;
            out_len = r.len;
            memcpy(out, r.buf, r.len);
        }
    }
    TEST_ASSERT(complete && out_len == 135);
    ble_frame_t fv;
    TEST_ASSERT(ble_frame_decode(out, out_len, &fv));
    TEST_ASSERT(fv.opcode == BLE_OP_TELEMETRY_EVENT && fv.seq == 0 && fv.payload_len == 128);
    TEST_ASSERT(ble_parse_telemetry(fv.payload, fv.payload_len, &p));
    TEST_ASSERT(strcmp(p.flight_mode, "ANGLE") == 0 && p.battery_cell_count == 4);
}

static void test_fc_codecs(void)
{
    uint8_t buf[64];
    ble_fc_fetch_status_t s;
    memset(&s, 0, sizeof(s));
    s.status = BLE_FC_OK;
    s.fetch_state = BLE_FC_STATE_RUNNING;
    s.fetch_error = BLE_FC_ERR_NONE;
    s.progress = 52;
    s.variant_len = 4;
    memcpy(s.variant, "BTFL", 4);
    s.fw_version[0] = 4; s.fw_version[1] = 5; s.fw_version[2] = 5;
    s.api_version[0] = 1; s.api_version[1] = 46;
    s.mode_count = 3;
    s.rx_map_len = 8;
    memcpy(s.rx_map, "AETR1234", 8);

    size_t n = ble_build_fc_fetch_status_response(&s, buf, sizeof(buf));
    TEST_ASSERT(n == 5 + 4 + 3 + 2 + 1 + 1 + 8);
    ble_fc_fetch_status_t p;
    TEST_ASSERT(ble_parse_fc_fetch_status_response(buf, n, &p));
    TEST_ASSERT(p.status == BLE_FC_OK && p.fetch_state == BLE_FC_STATE_RUNNING &&
                p.progress == 52 && p.variant_len == 4 &&
                strcmp(p.variant, "BTFL") == 0);
    TEST_ASSERT(p.fw_version[2] == 5 && p.api_version[1] == 46 &&
                p.mode_count == 3 && p.rx_map_len == 8 &&
                memcmp(p.rx_map, "AETR1234", 8) == 0);
    uint8_t saved[64];
    memcpy(saved, buf, n);
    TEST_ASSERT(!ble_parse_fc_fetch_status_response(saved, n - 1, &p));
    TEST_ASSERT(!ble_parse_fc_fetch_status_response(saved, n + 1, &p));
    TEST_ASSERT(!ble_parse_fc_fetch_status_response(NULL, n, &p));

    /* Error responses are a single status byte. */
    ble_fc_fetch_status_t err;
    memset(&err, 0, sizeof(err));
    err.status = BLE_FC_AUTH_REQUIRED;
    TEST_ASSERT(ble_build_fc_fetch_status_response(&err, buf, sizeof(buf)) == 1);
    TEST_ASSERT(buf[0] == BLE_FC_AUTH_REQUIRED);
    TEST_ASSERT(ble_parse_fc_fetch_status_response(buf, 1, &p));
    TEST_ASSERT(p.status == BLE_FC_AUTH_REQUIRED);
    TEST_ASSERT(!ble_parse_fc_fetch_status_response(buf, 2, &p));

    /* Bad lengths/fields are rejected. */
    s.variant_len = BLE_FC_VARIANT_MAX + 1;
    TEST_ASSERT(ble_build_fc_fetch_status_response(&s, buf, sizeof(buf)) == 0);
    s.variant_len = 4;
    s.rx_map_len = BLE_FC_RX_MAP_MAX + 1;
    TEST_ASSERT(ble_build_fc_fetch_status_response(&s, buf, sizeof(buf)) == 0);
    s.rx_map_len = 8;
    TEST_ASSERT(ble_build_fc_fetch_status_response(&s, buf, n - 1) == 0);

    /* Start response and get-mode request. */
    TEST_ASSERT(ble_build_fc_fetch_start_response(BLE_FC_BUSY, buf, sizeof(buf)) == 1);
    uint8_t status = 0xFF;
    TEST_ASSERT(ble_parse_fc_fetch_start_response(buf, 1, &status));
    TEST_ASSERT(status == BLE_FC_BUSY);
    TEST_ASSERT(ble_build_fc_get_mode_request(7, buf, sizeof(buf)) == 1);
    uint8_t idx = 0;
    TEST_ASSERT(ble_parse_fc_get_mode_request(buf, 1, &idx) && idx == 7);
    TEST_ASSERT(!ble_parse_fc_get_mode_request(buf, 2, &idx));

    /* Mode response round-trip. */
    ble_fc_mode_t m;
    memset(&m, 0, sizeof(m));
    m.status = BLE_FC_OK;
    m.index = 2;
    m.mode_count = 11;
    m.permanent_id = 33;
    m.aux_index = 4;
    m.start_step = 9;
    m.end_step = 41;
    strcpy(m.name, "POS HOLD");
    m.name_len = 8;
    n = ble_build_fc_mode_response(&m, buf, sizeof(buf));
    TEST_ASSERT(n == 8 + 8);
    ble_fc_mode_t mp;
    TEST_ASSERT(ble_parse_fc_mode_response(buf, n, &mp));
    TEST_ASSERT(mp.status == BLE_FC_OK && mp.index == 2 && mp.mode_count == 11 &&
                mp.permanent_id == 33 && mp.aux_index == 4 &&
                mp.start_step == 9 && mp.end_step == 41 &&
                strcmp(mp.name, "POS HOLD") == 0);
    TEST_ASSERT(!ble_parse_fc_mode_response(buf, n - 1, &mp));
    TEST_ASSERT(!ble_parse_fc_mode_response(buf, n + 1, &mp));
    TEST_ASSERT(ble_build_fc_mode_response(&m, buf, 8) == 0);

    m.status = BLE_FC_NOT_READY;
    TEST_ASSERT(ble_build_fc_mode_response(&m, buf, sizeof(buf)) == 1);
    TEST_ASSERT(ble_parse_fc_mode_response(buf, 1, &mp));
    TEST_ASSERT(mp.status == BLE_FC_NOT_READY);

    /* The capability bit is part of BLE_CAP_ALL. */
    TEST_ASSERT((BLE_CAP_ALL & BLE_CAP_FC_MODES) != 0);
}


static void test_profiles(void)
{
    uint8_t buf[128];
    uint8_t slot = 0xFF;

    /* Slot requests: exactly one byte, slot 0..2. */
    TEST_ASSERT(ble_build_profile_slot_request(0, buf, sizeof(buf)) == 1 && buf[0] == 0);
    TEST_ASSERT(ble_parse_profile_slot_request(buf, 1, &slot) && slot == 0);
    TEST_ASSERT(ble_build_profile_slot_request(2, buf, sizeof(buf)) == 1 && buf[0] == 2);
    TEST_ASSERT(ble_parse_profile_slot_request(buf, 1, &slot) && slot == 2);
    TEST_ASSERT(ble_build_profile_slot_request(3, buf, sizeof(buf)) == 0);
    TEST_ASSERT(ble_build_profile_slot_request(0, buf, 0) == 0);
    buf[0] = 3;
    TEST_ASSERT(!ble_parse_profile_slot_request(buf, 1, &slot));
    buf[0] = 0;
    TEST_ASSERT(!ble_parse_profile_slot_request(buf, 0, &slot));
    TEST_ASSERT(!ble_parse_profile_slot_request(buf, 2, &slot));
    TEST_ASSERT(!ble_parse_profile_slot_request(NULL, 1, &slot));
    TEST_ASSERT(!ble_parse_profile_slot_request(buf, 1, NULL));

    /* Profiles list: metadata for three slots, device names variable length. */
    ble_profiles_payload_t p;
    memset(&p, 0, sizeof(p));
    p.status = BLE_PROFILE_LIST_OK;
    p.slot_count = BLE_PROFILE_SLOTS;
    p.occupied[0] = 1;
    p.model[0] = 12;
    p.count[0] = 20;
    strcpy(p.device[0], "ELRS 2.4GHz");
    p.device_len[0] = (uint8_t)strlen(p.device[0]);
    p.occupied[2] = 1;
    p.model[2] = 63;
    p.count[2] = 1;
    strcpy(p.device[2], "ELRS");
    p.device_len[2] = 4;
    const size_t expected = 2 + (4 + 11) + 4 + (4 + 4);
    size_t n = ble_build_profiles_response(&p, buf, sizeof(buf));
    TEST_ASSERT(n == expected);
    TEST_ASSERT(buf[0] == BLE_PROFILE_LIST_OK && buf[1] == BLE_PROFILE_SLOTS);
    TEST_ASSERT(buf[2] == 1 && buf[3] == 12 && buf[4] == 20 && buf[5] == 11);
    TEST_ASSERT(memcmp(&buf[6], "ELRS 2.4GHz", 11) == 0);
    const size_t slot1 = 6 + 11;
    TEST_ASSERT(buf[slot1] == 0 && buf[slot1 + 1] == 0 && buf[slot1 + 2] == 0 &&
                buf[slot1 + 3] == 0);
    const size_t slot2 = slot1 + 4;
    TEST_ASSERT(buf[slot2] == 1 && buf[slot2 + 1] == 63 && buf[slot2 + 2] == 1 &&
                buf[slot2 + 3] == 4 && memcmp(&buf[slot2 + 4], "ELRS", 4) == 0);

    ble_profiles_payload_t out;
    TEST_ASSERT(ble_parse_profiles_response(buf, n, &out));
    TEST_ASSERT(out.status == BLE_PROFILE_LIST_OK && out.slot_count == 3);
    TEST_ASSERT(out.occupied[0] == 1 && out.model[0] == 12 && out.count[0] == 20 &&
                out.device_len[0] == 11 && strcmp(out.device[0], "ELRS 2.4GHz") == 0);
    TEST_ASSERT(out.occupied[1] == 0 && out.device_len[1] == 0 && out.device[1][0] == '\0');
    TEST_ASSERT(out.occupied[2] == 1 && out.model[2] == 63 && out.count[2] == 1 &&
                out.device_len[2] == 4 && strcmp(out.device[2], "ELRS") == 0);

    /* Max device length and capacity checks. */
    ble_profiles_payload_t maxp;
    memset(&maxp, 0, sizeof(maxp));
    maxp.status = BLE_PROFILE_LIST_OK;
    maxp.slot_count = BLE_PROFILE_SLOTS;
    maxp.occupied[0] = 1;
    maxp.device_len[0] = BLE_PROFILE_DEVICE_MAX;
    memset(maxp.device[0], 'A', BLE_PROFILE_DEVICE_MAX);
    const uint8_t maxdev = (uint8_t)BLE_PROFILE_DEVICE_MAX;
    n = ble_build_profiles_response(&maxp, buf, sizeof(buf));
    TEST_ASSERT(n == 2 + 3 * 4 + BLE_PROFILE_DEVICE_MAX);
    TEST_ASSERT(ble_parse_profiles_response(buf, n, &out));
    TEST_ASSERT(out.device_len[0] == maxdev &&
                strlen(out.device[0]) == BLE_PROFILE_DEVICE_MAX);
    TEST_ASSERT(ble_build_profiles_response(&maxp, buf, n - 1) == 0);
    maxp.device_len[0] = BLE_PROFILE_DEVICE_MAX + 1;
    TEST_ASSERT(ble_build_profiles_response(&maxp, buf, sizeof(buf)) == 0);
    maxp.device_len[0] = 0;
    maxp.occupied[0] = 2;
    TEST_ASSERT(ble_build_profiles_response(&maxp, buf, sizeof(buf)) == 0);
    maxp.occupied[0] = 0;
    maxp.slot_count = 2;
    TEST_ASSERT(ble_build_profiles_response(&maxp, buf, sizeof(buf)) == 0);

    /* Error list responses are a single status byte. */
    p.status = BLE_PROFILE_LIST_NOT_CONFIG;
    n = ble_build_profiles_response(&p, buf, sizeof(buf));
    TEST_ASSERT(n == 1 && buf[0] == BLE_PROFILE_LIST_NOT_CONFIG);
    TEST_ASSERT(ble_parse_profiles_response(buf, n, &out));
    TEST_ASSERT(out.status == BLE_PROFILE_LIST_NOT_CONFIG);
    TEST_ASSERT(!ble_parse_profiles_response(buf, 2, &out));
    p.status = 99;
    TEST_ASSERT(ble_build_profiles_response(&p, buf, sizeof(buf)) == 1);
    TEST_ASSERT(!ble_parse_profiles_response(buf, 1, &out));

    /* Malformed lists: truncated, trailing, bad slot count/occupied/device len. */
    memset(&p, 0, sizeof(p));
    p.status = BLE_PROFILE_LIST_OK;
    p.slot_count = 3;
    p.occupied[0] = 1;
    p.device_len[0] = 2;
    memcpy(p.device[0], "TX", 2);
    n = ble_build_profiles_response(&p, buf, sizeof(buf));
    TEST_ASSERT(ble_parse_profiles_response(buf, n, &out));
    TEST_ASSERT(!ble_parse_profiles_response(buf, n - 1, &out));
    TEST_ASSERT(!ble_parse_profiles_response(buf, n + 1, &out));
    TEST_ASSERT(!ble_parse_profiles_response(NULL, n, &out));
    TEST_ASSERT(!ble_parse_profiles_response(buf, n, NULL));
    uint8_t bad[128];
    memcpy(bad, buf, n);
    bad[1] = 2;
    TEST_ASSERT(!ble_parse_profiles_response(bad, n, &out));
    memcpy(bad, buf, n);
    bad[2] = 2;
    TEST_ASSERT(!ble_parse_profiles_response(bad, n, &out));
    memcpy(bad, buf, n);
    bad[5] = BLE_PROFILE_DEVICE_MAX + 1;
    TEST_ASSERT(!ble_parse_profiles_response(bad, n, &out));

    /* Save / apply responses are single status bytes. */
    uint8_t st = 0xFF;
    TEST_ASSERT(ble_build_profile_save_response(BLE_PROFILE_SAVE_STORAGE_ERROR,
                                                buf, sizeof(buf)) == 1);
    TEST_ASSERT(ble_parse_profile_save_response(buf, 1, &st) &&
                st == BLE_PROFILE_SAVE_STORAGE_ERROR);
    TEST_ASSERT(!ble_parse_profile_save_response(buf, 0, &st));
    TEST_ASSERT(!ble_parse_profile_save_response(buf, 2, &st));
    TEST_ASSERT(ble_build_profile_apply_response(BLE_PROFILE_APPLY_BUSY,
                                                 buf, sizeof(buf)) == 1);
    TEST_ASSERT(ble_parse_profile_apply_response(buf, 1, &st) &&
                st == BLE_PROFILE_APPLY_BUSY);
    TEST_ASSERT(!ble_parse_profile_apply_response(buf, 0, &st));
    TEST_ASSERT(ble_build_profile_apply_response(0, NULL, 1) == 0);

    /* Apply status: 5-byte OK payload, single-byte errors. */
    ble_profile_status_payload_t s;
    memset(&s, 0, sizeof(s));
    s.status = BLE_PROFILE_APPLY_OK;
    s.state = BLE_PROFILE_STATE_RUNNING;
    s.error = BLE_PROFILE_ERR_NONE;
    s.processed = 7;
    s.total = 20;
    n = ble_build_profile_status_response(&s, buf, sizeof(buf));
    TEST_ASSERT(n == 5);
    TEST_ASSERT(buf[0] == 0 && buf[1] == BLE_PROFILE_STATE_RUNNING &&
                buf[2] == BLE_PROFILE_ERR_NONE && buf[3] == 7 && buf[4] == 20);
    ble_profile_status_payload_t sp;
    TEST_ASSERT(ble_parse_profile_status_response(buf, 5, &sp));
    TEST_ASSERT(sp.status == BLE_PROFILE_APPLY_OK &&
                sp.state == BLE_PROFILE_STATE_RUNNING &&
                sp.error == BLE_PROFILE_ERR_NONE && sp.processed == 7 && sp.total == 20);
    TEST_ASSERT(!ble_parse_profile_status_response(buf, 4, &sp));
    TEST_ASSERT(!ble_parse_profile_status_response(buf, 6, &sp));
    TEST_ASSERT(!ble_parse_profile_status_response(NULL, 5, &sp));
    TEST_ASSERT(!ble_parse_profile_status_response(buf, 5, NULL));

    s.status = BLE_PROFILE_APPLY_AUTH_REQUIRED;
    n = ble_build_profile_status_response(&s, buf, sizeof(buf));
    TEST_ASSERT(n == 1 && buf[0] == BLE_PROFILE_APPLY_AUTH_REQUIRED);
    TEST_ASSERT(ble_parse_profile_status_response(buf, 1, &sp));
    TEST_ASSERT(sp.status == BLE_PROFILE_APPLY_AUTH_REQUIRED);
    TEST_ASSERT(!ble_parse_profile_status_response(buf, 2, &sp));

    /* Invalid status fields are rejected by builder and parser. */
    s.status = BLE_PROFILE_APPLY_OK;
    s.state = 4;
    TEST_ASSERT(ble_build_profile_status_response(&s, buf, sizeof(buf)) == 0);
    s.state = BLE_PROFILE_STATE_FAILED;
    s.processed = 7;
    s.total = 20;
    s.error = BLE_PROFILE_ERR_BUSY;
    n = ble_build_profile_status_response(&s, buf, sizeof(buf));
    TEST_ASSERT(n == 5 && buf[2] == BLE_PROFILE_ERR_BUSY);
    TEST_ASSERT(ble_parse_profile_status_response(buf, 5, &sp) &&
                sp.error == BLE_PROFILE_ERR_BUSY);
    s.error = 8;
    TEST_ASSERT(ble_build_profile_status_response(&s, buf, sizeof(buf)) == 0);
    s.error = BLE_PROFILE_ERR_CANCELLED;
    s.processed = 21;
    TEST_ASSERT(ble_build_profile_status_response(&s, buf, sizeof(buf)) == 0);
    s.processed = 7;
    s.total = BLE_PROFILE_MAX_FIELDS + 1;
    TEST_ASSERT(ble_build_profile_status_response(&s, buf, sizeof(buf)) == 0);
    s.total = 20;
    TEST_ASSERT(ble_build_profile_status_response(&s, buf, 4) == 0);

    uint8_t good_status[5] = { 0, BLE_PROFILE_STATE_DONE, BLE_PROFILE_ERR_NONE, 20, 20 };
    TEST_ASSERT(ble_parse_profile_status_response(good_status, 5, &sp));
    uint8_t bad_status[5];
    memcpy(bad_status, good_status, 5);
    bad_status[1] = 4;
    TEST_ASSERT(!ble_parse_profile_status_response(bad_status, 5, &sp));
    memcpy(bad_status, good_status, 5);
    bad_status[2] = 8;
    TEST_ASSERT(!ble_parse_profile_status_response(bad_status, 5, &sp));
    memcpy(bad_status, good_status, 5);
    bad_status[3] = 21;
    TEST_ASSERT(!ble_parse_profile_status_response(bad_status, 5, &sp));
    memcpy(bad_status, good_status, 5);
    bad_status[4] = BLE_PROFILE_MAX_FIELDS + 1;
    TEST_ASSERT(!ble_parse_profile_status_response(bad_status, 5, &sp));

    /* New opcodes/capability follow the request|0x80 and bitmap conventions. */
    TEST_ASSERT(BLE_OP_PROFILES_RESP == (BLE_OP_GET_PROFILES | BLE_OP_RESPONSE_BIT));
    TEST_ASSERT(BLE_OP_SAVE_PROFILE_RESP == (BLE_OP_SAVE_PROFILE | BLE_OP_RESPONSE_BIT));
    TEST_ASSERT(BLE_OP_APPLY_PROFILE_RESP == (BLE_OP_APPLY_PROFILE | BLE_OP_RESPONSE_BIT));
    TEST_ASSERT(BLE_OP_PROFILE_STATUS_RESP == (BLE_OP_PROFILE_STATUS | BLE_OP_RESPONSE_BIT));
    TEST_ASSERT((BLE_CAP_ALL & BLE_CAP_PROFILES) != 0);
    TEST_ASSERT((BLE_CAP_ALL & BLE_CAP_PAIRING) != 0);
    TEST_ASSERT((BLE_CAP_ALL & BLE_CAP_MANAGE) != 0);
    TEST_ASSERT(BLE_CAP_ALL == 0x07FFu);
}

static void test_pairing_theme(void)
{
    uint8_t buf[128];
    ble_pair_payload_t p;
    memset(&p, 0, sizeof(p));
    p.status = BLE_PAIR_OK;
    p.state = BLE_PAIR_STATE_WAIT;
    p.flags = BLE_PAIR_FLAG_APP_CONFIRMED;
    p.authorized_count = 3;
    p.session = 0x12345678u;
    p.code = 42u;
    size_t n = ble_build_pair_state(&p, buf, sizeof(buf));
    TEST_ASSERT(n == BLE_PAIR_PAYLOAD_LEN && n == 28);
    TEST_ASSERT(buf[0] == BLE_PAIR_OK && buf[1] == BLE_PAIR_STATE_WAIT &&
                buf[2] == BLE_PAIR_FLAG_APP_CONFIRMED && buf[3] == 3);
    TEST_ASSERT(buf[4] == 0x78 && buf[5] == 0x56 && buf[6] == 0x34 && buf[7] == 0x12);
    TEST_ASSERT(buf[8] == 42 && buf[9] == 0 && buf[10] == 0 && buf[11] == 0);
    ble_pair_payload_t out;
    TEST_ASSERT(ble_parse_pair_state(buf, n, &out));
    TEST_ASSERT(out.status == BLE_PAIR_OK && out.state == BLE_PAIR_STATE_WAIT &&
                out.flags == BLE_PAIR_FLAG_APP_CONFIRMED && out.authorized_count == 3 &&
                out.session == 0x12345678u && out.code == 42u);

    /* Token round-trip and validation limits. */
    for (size_t i = 0; i < BLE_PAIR_TOKEN_LEN; i++) {
        p.token[i] = (uint8_t)(0xA0 + i);
    }
    p.flags = BLE_PAIR_FLAG_TOKEN_VALID;
    p.state = BLE_PAIR_STATE_PAIRED;
    p.code = 999999u;
    p.authorized_count = BLE_AUTH_MAX_PEERS;
    n = ble_build_pair_state(&p, buf, sizeof(buf));
    TEST_ASSERT(n == BLE_PAIR_PAYLOAD_LEN);
    TEST_ASSERT(ble_parse_pair_state(buf, n, &out));
    TEST_ASSERT(out.state == BLE_PAIR_STATE_PAIRED && out.code == 999999u &&
                out.authorized_count == BLE_AUTH_MAX_PEERS &&
                memcmp(out.token, p.token, BLE_PAIR_TOKEN_LEN) == 0);
    TEST_ASSERT(ble_build_pair_state(&p, buf, n - 1) == 0);
    p.code = BLE_PAIR_CODE_MAX + 1;
    TEST_ASSERT(ble_build_pair_state(&p, buf, sizeof(buf)) == 0);
    p.code = 0;
    p.authorized_count = BLE_AUTH_MAX_PEERS + 1;
    TEST_ASSERT(ble_build_pair_state(&p, buf, sizeof(buf)) == 0);
    p.authorized_count = 0;
    p.state = BLE_PAIR_STATE_FULL + 1;
    TEST_ASSERT(ble_build_pair_state(&p, buf, sizeof(buf)) == 0);
    p.state = BLE_PAIR_STATE_IDLE;
    p.status = BLE_PAIR_NO_SESSION + 1;
    TEST_ASSERT(ble_build_pair_state(&p, buf, sizeof(buf)) == 0);
    TEST_ASSERT(!ble_parse_pair_state(NULL, BLE_PAIR_PAYLOAD_LEN, &out));
    TEST_ASSERT(!ble_parse_pair_state(buf, 27, &out));

    /* Session / token requests. */
    n = ble_build_pair_session_request(0xDEADBEEFu, buf, sizeof(buf));
    TEST_ASSERT(n == 4 && buf[0] == 0xEF && buf[3] == 0xDE);
    uint32_t session = 0;
    TEST_ASSERT(ble_parse_pair_session_request(buf, 4, &session) && session == 0xDEADBEEFu);
    TEST_ASSERT(!ble_parse_pair_session_request(buf, 3, &session));
    TEST_ASSERT(ble_build_pair_session_request(1, buf, 3) == 0);
    uint8_t token[BLE_PAIR_TOKEN_LEN];
    for (size_t i = 0; i < BLE_PAIR_TOKEN_LEN; i++) token[i] = (uint8_t)(i * 7u + 1u);
    n = ble_build_pair_token_request(token, buf, sizeof(buf));
    TEST_ASSERT(n == BLE_PAIR_TOKEN_LEN && memcmp(buf, token, BLE_PAIR_TOKEN_LEN) == 0);
    uint8_t parsed[BLE_PAIR_TOKEN_LEN];
    TEST_ASSERT(ble_parse_pair_token_request(buf, BLE_PAIR_TOKEN_LEN, parsed) &&
                memcmp(parsed, token, BLE_PAIR_TOKEN_LEN) == 0);
    TEST_ASSERT(!ble_parse_pair_token_request(buf, 15, parsed));

    /* Theme payload: six RGB565 colours + style/motion. */
    ble_theme_payload_t t;
    memset(&t, 0, sizeof(t));
    t.bg = 0x0000; t.panel = 0x18C5; t.accent = 0xFC03;
    t.alert = 0xF800; t.text = 0xEF7D; t.text_dim = 0x8410;
    t.ui_style = 1; t.anim_speed = 125; t.anim_curve = 3;
    n = ble_build_theme(&t, buf, sizeof(buf));
    TEST_ASSERT(n == BLE_THEME_PAYLOAD_LEN && n == 16);
    ble_theme_payload_t tout;
    TEST_ASSERT(ble_parse_theme(buf, n, &tout));
    TEST_ASSERT(tout.bg == 0 && tout.panel == 0x18C5 && tout.accent == 0xFC03 &&
                tout.alert == 0xF800 && tout.text == 0xEF7D && tout.text_dim == 0x8410 &&
                tout.ui_style == 1 && tout.anim_speed == 125 && tout.anim_curve == 3);
    TEST_ASSERT(!ble_parse_theme(buf, 15, &tout));
    buf[12] = 2;
    TEST_ASSERT(!ble_parse_theme(buf, 16, &tout));
    buf[12] = 1;
    buf[13] = 24;
    TEST_ASSERT(!ble_parse_theme(buf, 16, &tout));
    buf[13] = 251;
    TEST_ASSERT(!ble_parse_theme(buf, 16, &tout));
    buf[13] = 100;
    buf[14] = 5;
    TEST_ASSERT(!ble_parse_theme(buf, 16, &tout));

    TEST_ASSERT(BLE_OP_PAIR_STATE_RESP == (BLE_OP_PAIR_STATE | BLE_OP_RESPONSE_BIT));
    TEST_ASSERT(BLE_OP_PAIR_REQUEST_RESP == (BLE_OP_PAIR_REQUEST | BLE_OP_RESPONSE_BIT));
    TEST_ASSERT(BLE_OP_PAIR_CONFIRM_RESP == (BLE_OP_PAIR_CONFIRM | BLE_OP_RESPONSE_BIT));
    TEST_ASSERT(BLE_OP_PAIR_CANCEL_RESP == (BLE_OP_PAIR_CANCEL | BLE_OP_RESPONSE_BIT));
    TEST_ASSERT(BLE_OP_PAIR_TOKEN_AUTH_RESP == (BLE_OP_PAIR_TOKEN_AUTH | BLE_OP_RESPONSE_BIT));
    TEST_ASSERT(BLE_OP_PAIR_UNPAIR_RESP == (BLE_OP_PAIR_UNPAIR | BLE_OP_RESPONSE_BIT));
    TEST_ASSERT(BLE_OP_PAIR_CLEAR_RESP == (BLE_OP_PAIR_CLEAR | BLE_OP_RESPONSE_BIT));
    TEST_ASSERT(BLE_OP_GET_THEME_RESP == (BLE_OP_GET_THEME | BLE_OP_RESPONSE_BIT));
}

static void test_management_codecs(void)
{
    uint8_t buf[300];
    uint8_t token[BLE_PAIR_TOKEN_LEN];
    for (size_t i = 0; i < BLE_PAIR_TOKEN_LEN; i++) token[i] = (uint8_t)i;
    TEST_ASSERT(ble_token_id(token) == 0xC8FFF215u);

    /* Pair request with optional client label. */
    const uint8_t cname[] = "Pixel 9";
    size_t n = ble_build_pair_request_name(cname, 7, buf, sizeof(buf));
    TEST_ASSERT(n == 8 && buf[0] == 7 && memcmp(&buf[1], cname, 7) == 0);
    uint8_t parsed_name[BLE_CLIENT_NAME_MAX];
    uint8_t parsed_len = 0xFF;
    TEST_ASSERT(ble_parse_pair_request_name(buf, n, parsed_name, &parsed_len));
    TEST_ASSERT(parsed_len == 7 && memcmp(parsed_name, cname, 7) == 0);
    TEST_ASSERT(!ble_parse_pair_request_name(NULL, 0, parsed_name, &parsed_len));
    TEST_ASSERT(!ble_parse_pair_request_name(buf, 0, parsed_name, &parsed_len));
    buf[0] = 0;
    TEST_ASSERT(!ble_parse_pair_request_name(buf, 1, parsed_name, &parsed_len));
    TEST_ASSERT(!ble_parse_pair_request_name(buf, 7, parsed_name, &parsed_len));
    uint8_t long_name[BLE_CLIENT_NAME_MAX + 1];
    memset(long_name, 'A', sizeof(long_name));
    TEST_ASSERT(ble_build_pair_request_name(long_name, BLE_CLIENT_NAME_MAX + 1,
                                            buf, sizeof(buf)) == 0);
    TEST_ASSERT(ble_build_pair_request_name(long_name, BLE_CLIENT_NAME_MAX + 1,
                                            buf, BLE_CLIENT_NAME_MAX + 1) == 0);

    /* Pairs response: ble name, entries, current marker and IDs. */
    ble_pairs_payload_t pp;
    memset(&pp, 0, sizeof(pp));
    pp.status = BLE_MANAGE_OK;
    pp.count = 2;
    pp.current_index = 1;
    const char ble_name[] = "ELRS-Helper-1234";
    pp.name_len = (uint8_t)strlen(ble_name);
    memcpy(pp.name, ble_name, pp.name_len);
    pp.peers[0].flags = 0;
    pp.peers[0].id = 0x11223344u;
    pp.peers[0].name_len = 7;
    memcpy(pp.peers[0].name, "Pixel 9", 7);
    pp.peers[1].flags = BLE_PEER_FLAG_CURRENT;
    pp.peers[1].id = 0xC8FFF215u;
    pp.peers[1].name_len = 0;
    n = ble_build_pairs_response(&pp, buf, sizeof(buf));
    TEST_ASSERT(n == 4 + 16 + (6 + 7) + 6);
    TEST_ASSERT(buf[0] == BLE_MANAGE_OK && buf[1] == 2 && buf[2] == 1 && buf[3] == 16);
    ble_pairs_payload_t po;
    TEST_ASSERT(ble_parse_pairs_response(buf, n, &po));
    TEST_ASSERT(po.status == BLE_MANAGE_OK && po.count == 2 && po.current_index == 1 &&
                po.name_len == 16 && memcmp(po.name, ble_name, 16) == 0);
    TEST_ASSERT(po.peers[0].id == 0x11223344u && po.peers[0].name_len == 7 &&
                memcmp(po.peers[0].name, "Pixel 9", 7) == 0);
    TEST_ASSERT(po.peers[1].id == 0xC8FFF215u &&
                po.peers[1].flags == BLE_PEER_FLAG_CURRENT && po.peers[1].name_len == 0);
    TEST_ASSERT(!ble_parse_pairs_response(buf, n - 1, &po));
    TEST_ASSERT(!ble_parse_pairs_response(NULL, n, &po));
    buf[n] = 0;
    TEST_ASSERT(!ble_parse_pairs_response(buf, n + 1, &po));
    buf[n] = 0;
    ble_pairs_payload_t bad = pp;
    bad.current_index = 0;
    TEST_ASSERT(ble_build_pairs_response(&bad, buf, sizeof(buf)) == 0);
    bad = pp;
    bad.count = BLE_AUTH_MAX_PEERS + 1;
    bad.current_index = 0xFF;
    bad.peers[0].flags = 0;
    bad.peers[1].flags = 0;
    TEST_ASSERT(ble_build_pairs_response(&bad, buf, sizeof(buf)) == 0);
    bad = pp;
    bad.count = 0;
    bad.current_index = 0xFF;
    bad.peers[0].flags = 0;
    TEST_ASSERT(ble_build_pairs_response(&bad, buf, sizeof(buf)) > 0);
    bad.current_index = 0;
    TEST_ASSERT(ble_build_pairs_response(&bad, buf, sizeof(buf)) == 0);

    /* Single delete request + response. */
    n = ble_build_delete_pair_request(0xA1B2C3D4u, buf, sizeof(buf));
    TEST_ASSERT(n == 4 && buf[0] == 0xD4 && buf[3] == 0xA1);
    uint32_t id = 0;
    TEST_ASSERT(ble_parse_delete_pair_request(buf, 4, &id) && id == 0xA1B2C3D4u);
    TEST_ASSERT(!ble_parse_delete_pair_request(buf, 3, &id));
    n = ble_build_delete_pair_response(BLE_MANAGE_OK, 1, BLE_DELETE_FLAG_LOCAL_REMOVED,
                                       buf, sizeof(buf));
    TEST_ASSERT(n == BLE_DELETE_RSP_LEN && buf[0] == BLE_MANAGE_OK && buf[1] == 1 &&
                buf[2] == BLE_DELETE_FLAG_LOCAL_REMOVED);
    uint8_t status = 0xFF, count = 0xFF, flags = 0xFF;
    TEST_ASSERT(ble_parse_delete_pair_response(buf, n, &status, &count, &flags) &&
                status == BLE_MANAGE_OK && count == 1 &&
                flags == BLE_DELETE_FLAG_LOCAL_REMOVED);
    TEST_ASSERT(!ble_parse_delete_pair_response(buf, 2, &status, &count, &flags));
    buf[2] = 0x02;
    TEST_ASSERT(!ble_parse_delete_pair_response(buf, 3, &status, &count, &flags));

    /* BLE name request/response. */
    n = ble_build_ble_name_response(BLE_MANAGE_OK, (const uint8_t *)ble_name, 16,
                                    buf, sizeof(buf));
    TEST_ASSERT(n == 18 && buf[0] == BLE_MANAGE_OK && buf[1] == 16);
    uint8_t out_name[BLE_BLE_NAME_MAX];
    uint8_t out_len = 0;
    TEST_ASSERT(ble_parse_ble_name_response(buf, n, &status, out_name, &out_len) &&
                status == BLE_MANAGE_OK && out_len == 16 &&
                memcmp(out_name, ble_name, 16) == 0);
    TEST_ASSERT(!ble_parse_ble_name_response(buf, n - 1, &status, out_name, &out_len));
    TEST_ASSERT(ble_build_ble_name_response(BLE_MANAGE_FAILED, NULL, 0,
                                            buf, sizeof(buf)) == 2);
    TEST_ASSERT(ble_parse_ble_name_response(buf, 2, &status, out_name, &out_len) &&
                status == BLE_MANAGE_FAILED && out_len == 0);
    TEST_ASSERT(ble_build_ble_name_response(BLE_MANAGE_BAD_ARGS,
                                            (const uint8_t *)ble_name, 25,
                                            buf, sizeof(buf)) == 0);

    TEST_ASSERT(BLE_OP_GET_PAIRS_RESP == (BLE_OP_GET_PAIRS | BLE_OP_RESPONSE_BIT));
    TEST_ASSERT(BLE_OP_DELETE_PAIR_RESP == (BLE_OP_DELETE_PAIR | BLE_OP_RESPONSE_BIT));
    TEST_ASSERT(BLE_OP_SET_BLE_NAME_RESP == (BLE_OP_SET_BLE_NAME | BLE_OP_RESPONSE_BIT));
}

void test_ble_protocol(void)
{
    test_crc();
    test_frame();
    test_chunk_headers();
    test_reassembly();
    test_pong_status();
    test_small_payloads();
    test_param_descriptor();
    test_telemetry();
    test_fc_codecs();
    test_profiles();
    test_pairing_theme();
    test_management_codecs();
}
