/* Host tests for main/fc_msp.c (MSP-over-CRSF flight-controller fetch). */
#include <stdio.h>
#include <string.h>

#include "fc_msp.h"
#include "test_harness.h"

static uint8_t crc8_d5(const uint8_t *data, size_t len)
{
    uint8_t crc = 0;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x80u) ? (uint8_t)((crc << 1) ^ 0xD5u)
                                : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static size_t send_fc_frame(uint8_t status, const uint8_t *body, size_t body_len,
                            uint32_t now_ms)
{
    uint8_t frame[256];
    const size_t total = 7 + body_len;
    TEST_ASSERT(total <= sizeof(frame));
    if (total > sizeof(frame)) {
        return 0;
    }
    frame[0] = 0xEA;
    frame[1] = (uint8_t)(5 + body_len);
    frame[2] = 0x7B;
    frame[3] = 0xEA;
    frame[4] = 0xC8;
    frame[5] = status;
    if (body_len > 0) {
        memcpy(&frame[6], body, body_len);
    }
    frame[6 + body_len] = 0; /* CRC is validated by crsf_driver before this */
    fc_msp_handle_response_frame(frame, total, now_ms);
    return total;
}

static void send_msp_simple(uint8_t cmd, const uint8_t *data, size_t len,
                            uint32_t now_ms)
{
    uint8_t body[160];
    TEST_ASSERT(len + 2 <= sizeof(body));
    if (len + 2 > sizeof(body)) {
        return;
    }
    body[0] = (uint8_t)len;
    body[1] = cmd;
    if (len > 0) {
        memcpy(&body[2], data, len);
    }
    /* seq stays 0 across a single complete response. */
    send_fc_frame(0x30, body, len + 2, now_ms);
}

static void send_msp_chunked(uint8_t cmd, const uint8_t *data, size_t len,
                             uint32_t now_ms)
{
    uint8_t body[64];
    size_t off = 0;
    uint8_t seq = 5;

    TEST_ASSERT(len <= 255);
    body[0] = (uint8_t)len;
    body[1] = cmd;
    size_t take = len < 30 ? len : 30;
    if (take > 0) {
        memcpy(&body[2], data, take);
    }
    send_fc_frame((uint8_t)(0x30u | seq), body, 2 + take, now_ms);
    off += take;
    seq = (uint8_t)((seq + 1u) & 0x0Fu);
    while (off < len) {
        take = len - off;
        if (take > 20) {
            take = 20;
        }
        send_fc_frame((uint8_t)(0x20u | seq), data + off, take, now_ms);
        off += take;
        seq = (uint8_t)((seq + 1u) & 0x0Fu);
    }
}

static void send_msp_jumbo(uint8_t cmd, const uint8_t *data, size_t len,
                           uint32_t now_ms)
{
    uint8_t body[64];
    uint8_t seq = 2;
    size_t off = 0;

    TEST_ASSERT(len > 0 && len <= FC_MSP_RESPONSE_MAX);
    body[0] = 0xFF;
    body[1] = cmd;
    body[2] = (uint8_t)(len & 0xFFu);
    body[3] = (uint8_t)((len >> 8) & 0xFFu);
    size_t take = len < 28 ? len : 28;
    memcpy(&body[4], data, take);
    send_fc_frame((uint8_t)(0x30u | seq), body, 4 + take, now_ms);
    off += take;
    seq = (uint8_t)((seq + 1u) & 0x0Fu);
    while (off < len) {
        take = len - off;
        if (take > 50) {
            take = 50;
        }
        send_fc_frame((uint8_t)(0x20u | seq), data + off, take, now_ms);
        off += take;
        seq = (uint8_t)((seq + 1u) & 0x0Fu);
    }
}

static void expect_request(uint8_t cmd, const uint8_t *payload, size_t plen,
                           uint32_t now_ms)
{
    uint8_t req[FC_MSP_REQUEST_MAX];
    size_t n = 0;
    TEST_ASSERT(fc_msp_wants_request());
    TEST_ASSERT(fc_msp_build_request(req, sizeof(req), &n));
    TEST_ASSERT(n == 9 + plen);
    TEST_ASSERT(req[0] == 0xC8);
    TEST_ASSERT(req[1] == 7 + plen);
    TEST_ASSERT(req[2] == 0x7A);
    TEST_ASSERT(req[3] == 0xC8);
    TEST_ASSERT(req[4] == 0xEA);
    TEST_ASSERT(req[5] == 0x30);
    TEST_ASSERT(req[6] == plen);
    TEST_ASSERT(req[7] == cmd);
    for (size_t i = 0; i < plen; i++) {
        TEST_ASSERT(req[8 + i] == payload[i]);
    }
    TEST_ASSERT(req[n - 1] == crc8_d5(&req[2], n - 3));
    /* Building twice before marking is harmless; marking consumes it. */
    fc_msp_mark_request_sent(now_ms);
    TEST_ASSERT(!fc_msp_wants_request());
}

static size_t build_names(char *out, size_t cap, const char *const *names,
                          size_t count)
{
    size_t off = 0;
    for (size_t i = 0; i < count; i++) {
        const size_t nl = strlen(names[i]);
        TEST_ASSERT(off + nl + 2 <= cap);
        if (i > 0) {
            out[off++] = ';';
        }
        memcpy(&out[off], names[i], nl);
        off += nl;
    }
    out[off] = '\0';
    return off;
}

static void test_fc_msp_bf_fetch(void)
{
    fc_msp_reset();
    fc_msp_status_t st;
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_IDLE && st.mode_count == 0);
    TEST_ASSERT(!fc_msp_wants_request());

    TEST_ASSERT(fc_msp_begin(100));
    TEST_ASSERT(!fc_msp_begin(100)); /* already running */

    /* MSP_FC_VARIANT */
    expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, 100);
    send_msp_simple(FC_MSP_CMD_FC_VARIANT, (const uint8_t *)"BTFL", 4, 110);

    /* MSP_API_VERSION, chunked across two CRSF frames. */
    expect_request(FC_MSP_CMD_API_VERSION, NULL, 0, 120);
    const uint8_t api[3] = { 1, 1, 46 };
    send_msp_chunked(FC_MSP_CMD_API_VERSION, api, sizeof(api), 130);

    /* MSP_FC_VERSION */
    expect_request(FC_MSP_CMD_FC_VERSION, NULL, 0, 140);
    const uint8_t fw[3] = { 4, 5, 5 };
    send_msp_simple(FC_MSP_CMD_FC_VERSION, fw, sizeof(fw), 150);

    /* MSP_RX_MAP */
    expect_request(FC_MSP_CMD_RX_MAP, NULL, 0, 160);
    send_msp_simple(FC_MSP_CMD_RX_MAP, (const uint8_t *)"AETR1234", 8, 170);

    /* MSP_BOXIDS page 0: 32 active boxes forces BF page 1. */
    expect_request(FC_MSP_CMD_BOXIDS, NULL, 0, 180);
    uint8_t ids0[32];
    for (uint8_t i = 0; i < 32; i++) {
        ids0[i] = i;
    }
    send_msp_simple(FC_MSP_CMD_BOXIDS, ids0, sizeof(ids0), 190);

    expect_request(FC_MSP_CMD_BOXNAMES, NULL, 0, 200);
    const char *names0[32];
    static char name_storage[32][16];
    for (int i = 0; i < 32; i++) {
        if (i == 0) {
            snprintf(name_storage[i], sizeof(name_storage[i]), "ARM");
        } else if (i == 1) {
            snprintf(name_storage[i], sizeof(name_storage[i]), "ANGLE");
        } else if (i == 2) {
            snprintf(name_storage[i], sizeof(name_storage[i]), "HORIZON");
        } else {
            snprintf(name_storage[i], sizeof(name_storage[i]), "BOX%d", i);
        }
        names0[i] = name_storage[i];
    }
    char names_buf[600];
    const size_t names_len = build_names(names_buf, sizeof(names_buf), names0, 32);
    send_msp_chunked(FC_MSP_CMD_BOXNAMES, (const uint8_t *)names_buf, names_len, 210);

    /* Page 1 request carries a one-byte page number. */
    const uint8_t page1[1] = { 1 };
    expect_request(FC_MSP_CMD_BOXIDS, page1, 1, 220);
    const uint8_t ids1[2] = { 32, 33 };
    send_msp_simple(FC_MSP_CMD_BOXIDS, ids1, sizeof(ids1), 230);
    expect_request(FC_MSP_CMD_BOXNAMES, page1, 1, 240);
    send_msp_simple(FC_MSP_CMD_BOXNAMES, (const uint8_t *)"POSHOLD;RTH", 11, 250);

    /* Page 2 returns the same boxes (old BF ignoring the page arg): stop. */
    /* (Handled in the dedicated paging test below.) */

    expect_request(FC_MSP_CMD_MODE_RANGES, NULL, 0, 260);
    uint8_t ranges[80];
    memset(ranges, 0, sizeof(ranges));
    ranges[0] = 0; ranges[1] = 0; ranges[2] = 10; ranges[3] = 30;   /* ARM AUX1 */
    ranges[4] = 1; ranges[5] = 0; ranges[6] = 5;  ranges[7] = 9;    /* ANGLE AUX1 */
    ranges[8] = 2; ranges[9] = 1; ranges[10] = 0; ranges[11] = 48;  /* HORIZON AUX2 */
    ranges[12] = 32; ranges[13] = 3; ranges[14] = 20; ranges[15] = 30; /* POSHOLD AUX4 */
    ranges[16] = 33; ranges[17] = 12; ranges[18] = 1; ranges[19] = 2;  /* AUX13 invalid */
    ranges[20] = 5; ranges[21] = 0; ranges[22] = 30; ranges[23] = 10;  /* unused slot */
    send_msp_chunked(FC_MSP_CMD_MODE_RANGES, ranges, sizeof(ranges), 270);

    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_DONE);
    TEST_ASSERT(st.error == FC_MSP_ERR_NONE);
    TEST_ASSERT(st.progress == 100);
    TEST_ASSERT(st.variant_len == 4 && strcmp(st.variant, "BTFL") == 0);
    TEST_ASSERT(st.fw_version[0] == 4 && st.fw_version[1] == 5 && st.fw_version[2] == 5);
    TEST_ASSERT(st.api_version[0] == 1 && st.api_version[1] == 46);
    TEST_ASSERT(st.rx_map_len == 8 && memcmp(st.rx_map, "AETR1234", 8) == 0);
    TEST_ASSERT(st.mode_count == 4);

    fc_msp_mode_t m;
    TEST_ASSERT(fc_msp_get_mode(0, &m));
    TEST_ASSERT(m.permanent_id == 0 && m.aux_index == 0 && m.start_step == 10 &&
                m.end_step == 30 && strcmp(m.name, "ARM") == 0);
    TEST_ASSERT(fc_msp_get_mode(1, &m));
    TEST_ASSERT(strcmp(m.name, "ANGLE") == 0 && m.start_step == 5 && m.end_step == 9);
    TEST_ASSERT(fc_msp_get_mode(2, &m));
    TEST_ASSERT(strcmp(m.name, "HORIZON") == 0 && m.aux_index == 1 &&
                m.start_step == 0 && m.end_step == 48);
    TEST_ASSERT(fc_msp_get_mode(3, &m));
    TEST_ASSERT(strcmp(m.name, "POSHOLD") == 0 && m.permanent_id == 32 &&
                m.aux_index == 3 && m.start_step == 20 && m.end_step == 30);
    TEST_ASSERT(!fc_msp_get_mode(4, &m));
    TEST_ASSERT(!fc_msp_wants_request());
}

static void test_fc_msp_paging_duplicate_stops(void)
{
    fc_msp_reset();
    TEST_ASSERT(fc_msp_begin(0));
    expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, 0);
    send_msp_simple(FC_MSP_CMD_FC_VARIANT, (const uint8_t *)"BTFL", 4, 1);
    expect_request(FC_MSP_CMD_API_VERSION, NULL, 0, 2);
    const uint8_t api[3] = { 1, 1, 46 };
    send_msp_simple(FC_MSP_CMD_API_VERSION, api, 3, 3);
    expect_request(FC_MSP_CMD_FC_VERSION, NULL, 0, 4);
    const uint8_t fw[3] = { 4, 5, 5 };
    send_msp_simple(FC_MSP_CMD_FC_VERSION, fw, 3, 5);
    expect_request(FC_MSP_CMD_RX_MAP, NULL, 0, 6);
    send_msp_simple(FC_MSP_CMD_RX_MAP, (const uint8_t *)"AETR1234", 8, 7);

    uint8_t ids[32];
    for (uint8_t i = 0; i < 32; i++) {
        ids[i] = i;
    }
    char names[256];
    size_t noff = 0;
    for (int i = 0; i < 32; i++) {
        noff += (size_t)snprintf(names + noff, sizeof(names) - noff, "%sBX%d",
                                 i == 0 ? "A" : "", i);
        if (i != 31) {
            names[noff++] = ';';
        }
    }

    expect_request(FC_MSP_CMD_BOXIDS, NULL, 0, 10);
    send_msp_simple(FC_MSP_CMD_BOXIDS, ids, 32, 11);
    expect_request(FC_MSP_CMD_BOXNAMES, NULL, 0, 12);
    send_msp_chunked(FC_MSP_CMD_BOXNAMES, (const uint8_t *)names, noff, 13);

    const uint8_t page1[1] = { 1 };
    expect_request(FC_MSP_CMD_BOXIDS, page1, 1, 14);
    send_msp_simple(FC_MSP_CMD_BOXIDS, ids, 32, 15);
    expect_request(FC_MSP_CMD_BOXNAMES, page1, 1, 16);
    send_msp_chunked(FC_MSP_CMD_BOXNAMES, (const uint8_t *)names, noff, 17);

    /* No progress on page 1 -> must not request page 2; go to MODE_RANGES. */
    expect_request(FC_MSP_CMD_MODE_RANGES, NULL, 0, 18);
}

static void test_fc_msp_paging_timeout_falls_back(void)
{
    fc_msp_reset();
    TEST_ASSERT(fc_msp_begin(0));
    expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, 0);
    send_msp_simple(FC_MSP_CMD_FC_VARIANT, (const uint8_t *)"BTFL", 4, 1);
    expect_request(FC_MSP_CMD_API_VERSION, NULL, 0, 2);
    const uint8_t api[3] = { 1, 1, 46 };
    send_msp_simple(FC_MSP_CMD_API_VERSION, api, 3, 3);
    expect_request(FC_MSP_CMD_FC_VERSION, NULL, 0, 4);
    const uint8_t fw[3] = { 4, 5, 5 };
    send_msp_simple(FC_MSP_CMD_FC_VERSION, fw, 3, 5);
    expect_request(FC_MSP_CMD_RX_MAP, NULL, 0, 6);
    send_msp_simple(FC_MSP_CMD_RX_MAP, (const uint8_t *)"AETR1234", 8, 7);

    uint8_t ids[32];
    for (uint8_t i = 0; i < 32; i++) {
        ids[i] = i;
    }
    char names[256];
    size_t noff = 0;
    for (int i = 0; i < 32; i++) {
        noff += (size_t)snprintf(names + noff, sizeof(names) - noff, "B%d", i);
        if (i != 31) {
            names[noff++] = ';';
        }
    }
    expect_request(FC_MSP_CMD_BOXIDS, NULL, 0, 10);
    send_msp_simple(FC_MSP_CMD_BOXIDS, ids, 32, 11);
    expect_request(FC_MSP_CMD_BOXNAMES, NULL, 0, 12);
    send_msp_chunked(FC_MSP_CMD_BOXNAMES, (const uint8_t *)names, noff, 13);

    const uint8_t page1[1] = { 1 };
    expect_request(FC_MSP_CMD_BOXIDS, page1, 1, 100);
    /* No reply: after timeout the fetch falls back to MODE_RANGES. */
    fc_msp_tick(100 + 4000);
    expect_request(FC_MSP_CMD_MODE_RANGES, NULL, 0, 4200);
    uint8_t ranges[4] = { 0, 0, 0, 48 };
    send_msp_simple(FC_MSP_CMD_MODE_RANGES, ranges, 4, 4300);
    fc_msp_status_t st;
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_DONE);
    TEST_ASSERT(st.mode_count == 1);
    fc_msp_mode_t m;
    TEST_ASSERT(fc_msp_get_mode(0, &m));
    TEST_ASSERT(strcmp(m.name, "B0") == 0);
}

static void test_fc_msp_paging_error_falls_back(void)
{
    fc_msp_reset();
    TEST_ASSERT(fc_msp_begin(0));
    expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, 0);
    send_msp_simple(FC_MSP_CMD_FC_VARIANT, (const uint8_t *)"BTFL", 4, 1);
    expect_request(FC_MSP_CMD_API_VERSION, NULL, 0, 2);
    const uint8_t api[3] = { 1, 1, 46 };
    send_msp_simple(FC_MSP_CMD_API_VERSION, api, 3, 3);
    expect_request(FC_MSP_CMD_FC_VERSION, NULL, 0, 4);
    const uint8_t fw[3] = { 4, 5, 5 };
    send_msp_simple(FC_MSP_CMD_FC_VERSION, fw, 3, 5);
    expect_request(FC_MSP_CMD_RX_MAP, NULL, 0, 6);
    send_msp_simple(FC_MSP_CMD_RX_MAP, (const uint8_t *)"AETR1234", 8, 7);

    uint8_t ids[32];
    for (uint8_t i = 0; i < 32; i++) {
        ids[i] = i;
    }
    char names[256];
    size_t noff = 0;
    for (int i = 0; i < 32; i++) {
        noff += (size_t)snprintf(names + noff, sizeof(names) - noff, "C%d", i);
        if (i != 31) {
            names[noff++] = ';';
        }
    }
    expect_request(FC_MSP_CMD_BOXIDS, NULL, 0, 10);
    send_msp_simple(FC_MSP_CMD_BOXIDS, ids, 32, 11);
    expect_request(FC_MSP_CMD_BOXNAMES, NULL, 0, 12);
    send_msp_chunked(FC_MSP_CMD_BOXNAMES, (const uint8_t *)names, noff, 13);

    const uint8_t page1[1] = { 1 };
    expect_request(FC_MSP_CMD_BOXIDS, page1, 1, 14);
    /* An FC that does not accept a page byte replies with an MSP error. */
    const uint8_t err_body[3] = { 1, FC_MSP_CMD_BOXIDS, 0x01 };
    send_fc_frame(0xB0, err_body, sizeof(err_body), 15);
    /* Fall back to MODE_RANGES with the page-0 boxes intact. */
    expect_request(FC_MSP_CMD_MODE_RANGES, NULL, 0, 16);
    uint8_t ranges[4] = { 5, 0, 0, 48 };
    send_msp_simple(FC_MSP_CMD_MODE_RANGES, ranges, 4, 17);
    fc_msp_status_t st;
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_DONE && st.mode_count == 1);
    fc_msp_mode_t m;
    TEST_ASSERT(fc_msp_get_mode(0, &m));
    TEST_ASSERT(strcmp(m.name, "C5") == 0);
}

static void test_fc_msp_inav_skips_boxnames(void)
{
    fc_msp_reset();
    TEST_ASSERT(fc_msp_begin(0));
    expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, 0);
    send_msp_simple(FC_MSP_CMD_FC_VARIANT, (const uint8_t *)"INAV", 4, 1);
    expect_request(FC_MSP_CMD_API_VERSION, NULL, 0, 2);
    const uint8_t api[3] = { 2, 2, 0 };
    send_msp_simple(FC_MSP_CMD_API_VERSION, api, 3, 3);
    expect_request(FC_MSP_CMD_FC_VERSION, NULL, 0, 4);
    const uint8_t fw[3] = { 8, 0, 1 };
    send_msp_simple(FC_MSP_CMD_FC_VERSION, fw, 3, 5);
    expect_request(FC_MSP_CMD_RX_MAP, NULL, 0, 6);
    send_msp_simple(FC_MSP_CMD_RX_MAP, (const uint8_t *)"AETR", 4, 7);

    /* INAV has no box paging and its MSP-over-telemetry response buffer can
     * be too small for the full BOXNAMES list, so BOXIDS/BOXNAMES are skipped
     * and names come from the stable INAV permanent-ID table. */
    expect_request(FC_MSP_CMD_MODE_RANGES, NULL, 0, 8);
    uint8_t ranges[40 * 4];
    memset(ranges, 0, sizeof(ranges));
    ranges[0] = 10; ranges[1] = 2; ranges[2] = 4; ranges[3] = 48;   /* NAV RTH */
    ranges[4] = 52; ranges[5] = 0; ranges[6] = 1; ranges[7] = 2;    /* TURTLE */
    ranges[8] = 99; ranges[9] = 1; ranges[10] = 0; ranges[11] = 48; /* unknown */
    ranges[12] = 13; ranges[13] = 0; ranges[14] = 0; ranges[15] = 0; /* unused */
    send_msp_chunked(FC_MSP_CMD_MODE_RANGES, ranges, sizeof(ranges), 9);

    fc_msp_status_t st;
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_DONE);
    TEST_ASSERT(st.mode_count == 3);
    fc_msp_mode_t m;
    TEST_ASSERT(fc_msp_get_mode(0, &m));
    TEST_ASSERT(strcmp(m.name, "NAV RTH") == 0 && m.permanent_id == 10 &&
                m.aux_index == 2 && m.start_step == 4);
    TEST_ASSERT(fc_msp_get_mode(1, &m));
    TEST_ASSERT(strcmp(m.name, "TURTLE") == 0 && m.permanent_id == 52);
    TEST_ASSERT(fc_msp_get_mode(2, &m));
    TEST_ASSERT(strcmp(m.name, "MODE 99") == 0 && m.permanent_id == 99);
}

static void test_fc_msp_inav_boxnames_error_not_needed(void)
{
    /* Even if an INAV box-name reply would be an MSP error, the firmware never
     * asks for it; the fetch completes from MODE_RANGES. */
    fc_msp_reset();
    TEST_ASSERT(fc_msp_begin(0));
    expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, 0);
    send_msp_simple(FC_MSP_CMD_FC_VARIANT, (const uint8_t *)"INAV", 4, 1);
    expect_request(FC_MSP_CMD_API_VERSION, NULL, 0, 2);
    const uint8_t api[3] = { 2, 2, 0 };
    send_msp_simple(FC_MSP_CMD_API_VERSION, api, 3, 3);
    expect_request(FC_MSP_CMD_FC_VERSION, NULL, 0, 4);
    const uint8_t fw[3] = { 8, 0, 1 };
    send_msp_simple(FC_MSP_CMD_FC_VERSION, fw, 3, 5);
    expect_request(FC_MSP_CMD_RX_MAP, NULL, 0, 6);
    send_msp_simple(FC_MSP_CMD_RX_MAP, (const uint8_t *)"AETR", 4, 7);
    expect_request(FC_MSP_CMD_MODE_RANGES, NULL, 0, 8);
    const uint8_t ranges[32] = {
        0, 0, 0, 0,   0, 0, 0, 0,   0, 0, 0, 0,   0, 0, 0, 0,
        0, 0, 0, 0,   0, 0, 0, 0,   0, 0, 0, 0,   0, 0, 0, 0,
    };
    send_msp_chunked(FC_MSP_CMD_MODE_RANGES, ranges, sizeof(ranges), 9);
    fc_msp_status_t st;
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_DONE && st.mode_count == 0);
    TEST_ASSERT(!fc_msp_wants_request());
}

static void test_fc_msp_jumbo_and_truncation(void)
{
    fc_msp_reset();
    TEST_ASSERT(fc_msp_begin(0));
    expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, 0);
    send_msp_simple(FC_MSP_CMD_FC_VARIANT, (const uint8_t *)"BTFL", 4, 1);
    expect_request(FC_MSP_CMD_API_VERSION, NULL, 0, 2);
    const uint8_t api[3] = { 1, 1, 46 };
    send_msp_jumbo(FC_MSP_CMD_API_VERSION, api, 3, 3);
    expect_request(FC_MSP_CMD_FC_VERSION, NULL, 0, 4);
    const uint8_t fw[3] = { 4, 5, 5 };
    send_msp_simple(FC_MSP_CMD_FC_VERSION, fw, 3, 5);
    expect_request(FC_MSP_CMD_RX_MAP, NULL, 0, 6);
    send_msp_simple(FC_MSP_CMD_RX_MAP, (const uint8_t *)"AETR1234", 8, 7);

    uint8_t ids[20];
    for (uint8_t i = 0; i < 20; i++) {
        ids[i] = i;
    }
    char names[400];
    size_t noff = 0;
    for (int i = 0; i < 20; i++) {
        char longname[32];
        snprintf(longname, sizeof(longname), "LONG_BOX_NAME_%02d", i);
        if (i > 0) {
            names[noff++] = ';';
        }
        const size_t nl = strlen(longname);
        memcpy(names + noff, longname, nl);
        noff += nl;
    }
    TEST_ASSERT(noff > 255);
    expect_request(FC_MSP_CMD_BOXIDS, NULL, 0, 10);
    send_msp_simple(FC_MSP_CMD_BOXIDS, ids, 20, 11);
    expect_request(FC_MSP_CMD_BOXNAMES, NULL, 0, 12);
    send_msp_jumbo(FC_MSP_CMD_BOXNAMES, (const uint8_t *)names, noff, 13);
    expect_request(FC_MSP_CMD_MODE_RANGES, NULL, 0, 14);
    uint8_t ranges[8];
    memset(ranges, 0, sizeof(ranges));
    ranges[0] = 19; ranges[1] = 0; ranges[2] = 1; ranges[3] = 48;
    send_msp_chunked(FC_MSP_CMD_MODE_RANGES, ranges, sizeof(ranges), 15);

    fc_msp_status_t st;
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_DONE && st.mode_count == 1);
    fc_msp_mode_t m;
    TEST_ASSERT(fc_msp_get_mode(0, &m));
    TEST_ASSERT(strcmp(m.name, "LONG_BOX_NAME_19") == 0);
}

static void test_fc_msp_pending_request_times_out(void)
{
    fc_msp_reset();
    TEST_ASSERT(fc_msp_begin(50000));

    /* Never hand the pending request to the UART: the wait for a bus gap is
     * bounded by the same 4 s timeout as an in-flight request, retried and
     * finally fails with TIMEOUT instead of reporting RUNNING forever. */
    fc_msp_tick(50000); /* start waiting for a gap */
    fc_msp_tick(53999);
    fc_msp_status_t st;
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_RUNNING);
    TEST_ASSERT(fc_msp_wants_request());
    fc_msp_tick(54000); /* attempt 0 timed out -> retry pending */
    TEST_ASSERT(fc_msp_wants_request());
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_RUNNING);

    fc_msp_tick(54001);
    fc_msp_tick(58001); /* attempt 1 timed out -> retry pending */
    TEST_ASSERT(fc_msp_wants_request());
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_RUNNING);

    fc_msp_tick(58002);
    fc_msp_tick(62002); /* attempt 2 timed out -> failed */
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_FAILED && st.error == FC_MSP_ERR_TIMEOUT);
    TEST_ASSERT(!fc_msp_wants_request());
}

static void test_fc_msp_paging_four_pages(void)
{
    fc_msp_reset();
    TEST_ASSERT(FC_MSP_MAX_BOXES >= 128);
    TEST_ASSERT(fc_msp_begin(0));
    expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, 0);
    send_msp_simple(FC_MSP_CMD_FC_VARIANT, (const uint8_t *)"BTFL", 4, 1);
    expect_request(FC_MSP_CMD_API_VERSION, NULL, 0, 2);
    const uint8_t api[3] = { 1, 1, 46 };
    send_msp_simple(FC_MSP_CMD_API_VERSION, api, 3, 3);
    expect_request(FC_MSP_CMD_FC_VERSION, NULL, 0, 4);
    const uint8_t fw[3] = { 4, 5, 5 };
    send_msp_simple(FC_MSP_CMD_FC_VERSION, fw, 3, 5);
    expect_request(FC_MSP_CMD_RX_MAP, NULL, 0, 6);
    send_msp_simple(FC_MSP_CMD_RX_MAP, (const uint8_t *)"AETR1234", 8, 7);

    uint32_t t = 10;
    for (uint8_t page = 0; page < 4; page++) {
        uint8_t ids[32];
        for (int i = 0; i < 32; i++) {
            ids[i] = (uint8_t)(page * 32 + i);
        }
        char names[256];
        size_t noff = 0;
        for (int i = 0; i < 32; i++) {
            noff += (size_t)snprintf(names + noff, sizeof(names) - noff,
                                     "M%u_%d", (unsigned)page, i);
            if (i != 31) {
                names[noff++] = ';';
            }
        }
        const uint8_t pg[1] = { page };
        if (page == 0) {
            expect_request(FC_MSP_CMD_BOXIDS, NULL, 0, t);
        } else {
            expect_request(FC_MSP_CMD_BOXIDS, pg, 1, t);
        }
        send_msp_simple(FC_MSP_CMD_BOXIDS, ids, sizeof(ids), t + 1);
        if (page == 0) {
            expect_request(FC_MSP_CMD_BOXNAMES, NULL, 0, t + 2);
        } else {
            expect_request(FC_MSP_CMD_BOXNAMES, pg, 1, t + 2);
        }
        send_msp_chunked(FC_MSP_CMD_BOXNAMES, (const uint8_t *)names, noff, t + 3);
        t += 10;
    }

    expect_request(FC_MSP_CMD_MODE_RANGES, NULL, 0, t);
    const uint8_t ranges[4] = { 127, 0, 0, 48 };
    send_msp_simple(FC_MSP_CMD_MODE_RANGES, ranges, sizeof(ranges), t + 1);
    fc_msp_status_t st;
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_DONE);
    TEST_ASSERT(st.mode_count == 1);
    fc_msp_mode_t m;
    TEST_ASSERT(fc_msp_get_mode(0, &m));
    TEST_ASSERT(m.permanent_id == 127 && strcmp(m.name, "M3_31") == 0);
}

static void test_fc_msp_timeouts_and_errors(void)
{
    fc_msp_reset();
    TEST_ASSERT(fc_msp_begin(1000));
    expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, 1000);
    fc_msp_tick(4999);
    TEST_ASSERT(!fc_msp_wants_request());
    fc_msp_tick(5000);
    TEST_ASSERT(fc_msp_wants_request());
    expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, 5000);
    fc_msp_tick(9000);
    TEST_ASSERT(fc_msp_wants_request());
    expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, 9000);
    fc_msp_tick(13000);
    fc_msp_status_t st;
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_FAILED && st.error == FC_MSP_ERR_TIMEOUT);
    TEST_ASSERT(!fc_msp_wants_request());

    /* MSP error responses are retried, then fail with BAD_RESPONSE. */
    TEST_ASSERT(fc_msp_begin(20000));
    for (int attempt = 0; attempt < 3; attempt++) {
        expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, (uint32_t)(20000 + attempt * 100));
        const uint8_t err_body[3] = { 1, FC_MSP_CMD_FC_VARIANT, 0x01 };
        send_fc_frame(0xB0, err_body, sizeof(err_body), 20050);
    }
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_FAILED &&
                st.error == FC_MSP_ERR_BAD_RESPONSE);

    /* Chunk timeout resets the timer on every accepted chunk. */
    TEST_ASSERT(fc_msp_begin(30000));
    expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, 30000);
    send_msp_simple(FC_MSP_CMD_FC_VARIANT, (const uint8_t *)"BTFL", 4, 30500);
    expect_request(FC_MSP_CMD_API_VERSION, NULL, 0, 30600);
    const uint8_t api[3] = { 1, 1, 46 };
    uint8_t body[4] = { 3, FC_MSP_CMD_API_VERSION, api[0], api[1] };
    send_fc_frame(0x30, body, sizeof(body), 31000);
    fc_msp_tick(33500); /* 2.5 s since the chunk: still alive */
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_RUNNING);
    uint8_t cont[1] = { api[2] };
    send_fc_frame(0x21, cont, 1, 34000);
    expect_request(FC_MSP_CMD_FC_VERSION, NULL, 0, 34100);

    /* Cancellation keeps the failed reason. */
    fc_msp_cancel(FC_MSP_ERR_CANCELLED);
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_FAILED && st.error == FC_MSP_ERR_CANCELLED);
    TEST_ASSERT(!fc_msp_wants_request());

    /* Ignore malformed/wrong-command frames without crashing. */
    const uint8_t garbage[8] = { 0xEA, 6, 0x7B, 0xEA, 0xC8, 0x30, 0x00, 0x00 };
    fc_msp_handle_response_frame(garbage, sizeof(garbage), 40000);
    fc_msp_handle_response_frame(NULL, 0, 40000);
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_FAILED);
}

static void test_fc_msp_boxnames_empty_entry(void)
{
    fc_msp_reset();
    TEST_ASSERT(fc_msp_begin(0));
    expect_request(FC_MSP_CMD_FC_VARIANT, NULL, 0, 0);
    send_msp_simple(FC_MSP_CMD_FC_VARIANT, (const uint8_t *)"BTFL", 4, 1);
    expect_request(FC_MSP_CMD_API_VERSION, NULL, 0, 2);
    const uint8_t api[3] = { 1, 1, 46 };
    send_msp_simple(FC_MSP_CMD_API_VERSION, api, 3, 3);
    expect_request(FC_MSP_CMD_FC_VERSION, NULL, 0, 4);
    const uint8_t fw[3] = { 4, 5, 5 };
    send_msp_simple(FC_MSP_CMD_FC_VERSION, fw, 3, 5);
    expect_request(FC_MSP_CMD_RX_MAP, NULL, 0, 6);
    send_msp_simple(FC_MSP_CMD_RX_MAP, (const uint8_t *)"AETR1234", 8, 7);

    uint8_t ids[32];
    for (uint8_t i = 0; i < 32; i++) {
        ids[i] = i;
    }
    expect_request(FC_MSP_CMD_BOXIDS, NULL, 0, 10);
    send_msp_simple(FC_MSP_CMD_BOXIDS, ids, 32, 11);

    /* 32 entries with empty names at index 1 and the trailing entry. */
    char names[256];
    size_t noff = 0;
    for (int i = 0; i < 32; i++) {
        if (i > 0) {
            names[noff++] = ';';
        }
        if (i == 1 || i == 31) {
            continue;
        }
        const int w = snprintf(names + noff, sizeof(names) - noff, "B%d", i);
        TEST_ASSERT(w > 0 && (size_t)w < sizeof(names) - noff);
        noff += (size_t)w;
    }
    expect_request(FC_MSP_CMD_BOXNAMES, NULL, 0, 12);
    send_msp_chunked(FC_MSP_CMD_BOXNAMES, (const uint8_t *)names, noff, 13);

    /* Page 0 still holds 32 entries even with empty names. */
    const uint8_t page1[1] = { 1 };
    expect_request(FC_MSP_CMD_BOXIDS, page1, 1, 14);
    const uint8_t ids1[2] = { 32, 33 };
    send_msp_simple(FC_MSP_CMD_BOXIDS, ids1, sizeof(ids1), 15);
    expect_request(FC_MSP_CMD_BOXNAMES, page1, 1, 16);
    send_msp_simple(FC_MSP_CMD_BOXNAMES, (const uint8_t *)"POSHOLD;RTH", 11, 17);

    expect_request(FC_MSP_CMD_MODE_RANGES, NULL, 0, 18);
    const uint8_t ranges[12] = {
        0, 0, 10, 30,    /* id 0 -> B0 */
        2, 0, 10, 30,    /* id 2 -> B2 (entry index stays aligned after the gap) */
        32, 1, 5, 20,    /* page 1 -> POSHOLD */
    };
    send_msp_simple(FC_MSP_CMD_MODE_RANGES, ranges, sizeof(ranges), 19);
    fc_msp_status_t st;
    fc_msp_get_status(&st);
    TEST_ASSERT(st.state == FC_MSP_STATE_DONE);
    TEST_ASSERT(st.mode_count == 3);
    fc_msp_mode_t m;
    TEST_ASSERT(fc_msp_get_mode(0, &m) && strcmp(m.name, "B0") == 0);
    TEST_ASSERT(fc_msp_get_mode(1, &m) && strcmp(m.name, "B2") == 0);
    TEST_ASSERT(fc_msp_get_mode(2, &m) && strcmp(m.name, "POSHOLD") == 0);
}

void test_fc_msp(void)
{
    test_fc_msp_bf_fetch();
    test_fc_msp_boxnames_empty_entry();
    test_fc_msp_paging_duplicate_stops();
    test_fc_msp_paging_timeout_falls_back();
    test_fc_msp_paging_error_falls_back();
    test_fc_msp_inav_skips_boxnames();
    test_fc_msp_inav_boxnames_error_not_needed();
    test_fc_msp_jumbo_and_truncation();
    test_fc_msp_paging_four_pages();
    test_fc_msp_pending_request_times_out();
    test_fc_msp_timeouts_and_errors();
}
