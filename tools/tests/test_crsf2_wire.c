/* Host tests for main/v2/v2_crsf2_wire.h (CRSF -> CRSF2 radio conversion). */
#include <string.h>

#include "v2_crsf2_wire.h"
#include "test_harness.h"

static void seal_link_stats(uint8_t *f)
{
    f[13] = v2_crsf2_crc8_d5(&f[2], 11);
}

static void test_rssi_encoding(void)
{
    /* ELRS signed-negative wire bytes -> PL18 positive dBm magnitudes. */
    TEST_ASSERT(v2_crsf2_rssi_magnitude(0xD0) == 48);  /* -48 dBm */
    TEST_ASSERT(v2_crsf2_rssi_magnitude(0xBA) == 70);  /* -70 dBm */
    TEST_ASSERT(v2_crsf2_rssi_magnitude(0x9C) == 100); /* -100 dBm */
    /* Already-positive magnitudes pass through (non-ELRS module firmware). */
    TEST_ASSERT(v2_crsf2_rssi_magnitude(48) == 48);
    TEST_ASSERT(v2_crsf2_rssi_magnitude(100) == 100);
    /* Values above the PL18 range clamp to 100. */
    TEST_ASSERT(v2_crsf2_rssi_magnitude(0x88) == 100); /* -120 dBm */
    TEST_ASSERT(v2_crsf2_rssi_magnitude(0x80) == 100); /* -128 dBm */
    /* No RSSI -> standby sentinel; a real -31 dBm avoids the sentinel. */
    TEST_ASSERT(v2_crsf2_rssi_magnitude(0) == V2_CRSF2_RSSI_STANDBY);
    TEST_ASSERT(v2_crsf2_rssi_magnitude(0xE1) == 30);
    TEST_ASSERT(v2_crsf2_rssi_magnitude(0x1F) == 30);
}

static void test_crc_matches_protocol_examples(void)
{
    static const uint8_t battery[] = {
        0xEA, 0x0A, 0x08, 0x00, 0x7B, 0x00, 0x2D,
        0x00, 0x02, 0x01, 0x50, 0x4A,
    };
    TEST_ASSERT(v2_crsf2_crc8_d5(&battery[2], sizeof(battery) - 3) == 0x4A);
}

static void test_link_stats_rewrite_active_antenna(void)
{
    /* ELRS frame: RSSI1 -48 (0xD0), RSSI2 -70 (0xBA), LQ 100, SNR -7,
       active antenna 1, RF mode 4, power 3, downlink -80 (0xB0), LQ 99,
       SNR -7. */
    uint8_t f[14] = {
        0xEA, 0x0C, 0x14, 0xD0, 0xBA, 0x64, 0xF9,
        0x01, 0x04, 0x03, 0xB0, 0x63, 0xF9, 0x00,
    };
    seal_link_stats(f);
    TEST_ASSERT(v2_crsf2_rewrite_link_stats(f, sizeof(f)));
    TEST_ASSERT(f[0] == 0xEA && f[1] == 0x0C && f[2] == 0x14);
    TEST_ASSERT(f[3] == 70);   /* active antenna (ant 2) in offset 0 */
    TEST_ASSERT(f[4] == 70);   /* active antenna (ant 2) in offset 1 */
    TEST_ASSERT(f[10] == 80);  /* downlink magnitude */
    TEST_ASSERT(f[13] == v2_crsf2_crc8_d5(&f[2], 11));
    /* LQ/SNR/RF fields preserved. */
    TEST_ASSERT(f[5] == 100 && f[6] == 0xF9 && f[7] == 1 && f[8] == 4 && f[9] == 3);
}

static void test_link_stats_active_antenna_at_offset0(void)
{
    /* PL18 reads offset 0 for its single RSSI display. Antenna 1 is active
       (RSSI1 -48), while offset 1 keeps antenna 2's own magnitude (-70). */
    uint8_t f[14] = {
        0xEA, 0x0C, 0x14, 0xD0, 0xBA, 0x64, 0x00,
        0x00, 0x02, 0x02, 0x00, 0x00, 0x00, 0x00,
    };
    seal_link_stats(f);
    TEST_ASSERT(v2_crsf2_rewrite_link_stats(f, sizeof(f)));
    TEST_ASSERT(f[3] == 48);
    TEST_ASSERT(f[4] == 70);
    TEST_ASSERT(f[13] == v2_crsf2_crc8_d5(&f[2], 11));

    /* Active antenna 1 with its RSSI unavailable falls back to antenna 1 at
       offset 0; offset 1 remains unavailable. */
    uint8_t g[14] = {
        0xEA, 0x0C, 0x14, 0xBA, 0x00, 0x64, 0x00,
        0x01, 0x02, 0x02, 0x00, 0x00, 0x00, 0x00,
    };
    seal_link_stats(g);
    TEST_ASSERT(v2_crsf2_rewrite_link_stats(g, sizeof(g)));
    TEST_ASSERT(g[3] == 70);
    TEST_ASSERT(g[4] == V2_CRSF2_RSSI_STANDBY);

    /* Both antennas unavailable -> standby sentinel in offset 0 and 1. */
    uint8_t h[14] = {
        0xEA, 0x0C, 0x14, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x02, 0x02, 0x00, 0x00, 0x00, 0x00,
    };
    seal_link_stats(h);
    TEST_ASSERT(v2_crsf2_rewrite_link_stats(h, sizeof(h)));
    TEST_ASSERT(h[3] == V2_CRSF2_RSSI_STANDBY);
    TEST_ASSERT(h[4] == V2_CRSF2_RSSI_STANDBY);
}

static void test_non_link_stats_left_alone(void)
{
    uint8_t f[12] = {
        0xEA, 0x0A, 0x08, 0x00, 0x7B, 0x00, 0x2D,
        0x00, 0x02, 0x01, 0x50, 0x4A,
    };
    const uint8_t orig[12] = {
        0xEA, 0x0A, 0x08, 0x00, 0x7B, 0x00, 0x2D,
        0x00, 0x02, 0x01, 0x50, 0x4A,
    };
    TEST_ASSERT(!v2_crsf2_rewrite_link_stats(f, sizeof(f)));
    TEST_ASSERT(memcmp(f, orig, sizeof(f)) == 0);

    uint8_t short_frame[13] = {
        0xEA, 0x0B, 0x14, 0xD0, 0xBA, 0x64, 0xF9,
        0x01, 0x04, 0x03, 0xB0, 0x63, 0x00,
    };
    TEST_ASSERT(!v2_crsf2_rewrite_link_stats(short_frame, sizeof(short_frame)));
}

void test_crsf2_wire(void)
{
    test_rssi_encoding();
    test_crc_matches_protocol_examples();
    test_link_stats_rewrite_active_antenna();
    test_link_stats_active_antenna_at_offset0();
    test_non_link_stats_left_alone();
}
