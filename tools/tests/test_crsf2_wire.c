/* Host tests for main/v2/v2_crsf2_wire.h (CRSF -> CRSF2 radio mapping). */
#include <string.h>

#include "v2_crsf2_wire.h"
#include "test_harness.h"

static void seal_link_stats(uint8_t *f)
{
    f[13] = v2_crsf2_crc8_d5(&f[2], 11);
}

static void test_raw_magnitude(void)
{
    /* ELRS signed-negative wire bytes -> positive dBm magnitude. */
    TEST_ASSERT(v2_crsf2_rssi_dbm_magnitude(0xD0) == 48);  /* -48 dBm */
    TEST_ASSERT(v2_crsf2_rssi_dbm_magnitude(0xBA) == 70);  /* -70 dBm */
    TEST_ASSERT(v2_crsf2_rssi_dbm_magnitude(0x9C) == 100); /* -100 dBm */
    TEST_ASSERT(v2_crsf2_rssi_dbm_magnitude(0x88) == 120); /* -120 dBm */
    /* Already-positive magnitudes pass through (non-ELRS firmware). */
    TEST_ASSERT(v2_crsf2_rssi_dbm_magnitude(48) == 48);
    TEST_ASSERT(v2_crsf2_rssi_dbm_magnitude(100) == 100);
    /* No RSSI. */
    TEST_ASSERT(v2_crsf2_rssi_dbm_magnitude(0) == 0);
}

static void test_sensitivity_is_version_independent(void)
{
    /* Same canonical mode resolves to the same sensitivity from both ELRS
       3.x and 4.x rf_Mode numbering. */
    TEST_ASSERT(v2_crsf2_mode_sensitivity_dbm(
                    v2_crsf2_mode_from_rf_mode(9, 3)) == 105);   /* 3.x 500Hz */
    TEST_ASSERT(v2_crsf2_mode_sensitivity_dbm(
                    v2_crsf2_mode_from_rf_mode(29, 4)) == 105);  /* 4.x 500Hz 2.4G */
    TEST_ASSERT(v2_crsf2_mode_sensitivity_dbm(
                    v2_crsf2_mode_from_rf_mode(9, 4)) == 105);   /* 4.x 500Hz 900 */

    TEST_ASSERT(v2_crsf2_sensitivity_dbm(4, 3) == 112);   /* 3.x 100Full */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(3, 4) == 112);   /* 4.x 100Full 900 */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(23, 4) == 112);  /* 4.x 100Full 2.4G */

    TEST_ASSERT(v2_crsf2_sensitivity_dbm(5, 3) == 112);   /* 3.x 150Hz */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(4, 4) == 112);   /* 4.x 150Hz 900 */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(24, 4) == 112);  /* 4.x 150Hz 2.4G */

    TEST_ASSERT(v2_crsf2_sensitivity_dbm(14, 3) == 112);  /* 3.x D50Hz */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(10, 4) == 112);  /* 4.x D50Hz 900 */

    TEST_ASSERT(v2_crsf2_sensitivity_dbm(19, 3) == 101);  /* 3.x K1000Full */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(11, 4) == 101);  /* 4.x K1000Full */

    /* Band-specific entries remain distinct and fixed. */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(1, 4) == 120);   /* 50Hz 900 */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(21, 4) == 115);  /* 50Hz 2.4G */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(2, 3) == 115);   /* legacy shared 50Hz */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(7, 4) == 111);   /* 250Hz 900 */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(27, 4) == 108);  /* 250Hz 2.4G */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(7, 3) == 108);   /* legacy shared 250Hz */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(33, 4) == 104);  /* F1000Hz */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(36, 4) == 103);  /* K1000Hz */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(101, 4) == 112); /* X150Hz */

    /* Unknown modes / unknown firmware major use the unified default. */
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(99, 4) ==
                V2_CRSF2_RSSI_DEFAULT_SENS_DBM);
    TEST_ASSERT(v2_crsf2_sensitivity_dbm(29, 0) ==
                V2_CRSF2_RSSI_DEFAULT_SENS_DBM);
}

static void test_linearized_mapping(void)
{
    /* 500Hz 2.4G sensitivity = 105 => range -30..-105 dBm (75 dB). */
    TEST_ASSERT(v2_crsf2_rssi_map(0xE2, 105) == 0);   /* -30 dBm */
    TEST_ASSERT(v2_crsf2_rssi_map(0xD0, 105) == 24);  /* -48 dBm */
    TEST_ASSERT(v2_crsf2_rssi_map(0xB0, 105) == 67);  /* -80 dBm */
    TEST_ASSERT(v2_crsf2_rssi_map(0x97, 105) == 100); /* -105 dBm */
    TEST_ASSERT(v2_crsf2_rssi_map(0x88, 105) == 100); /* -120 dBm clamp */
    TEST_ASSERT(v2_crsf2_rssi_map(0xFF, 105) == 0);   /* -1 dBm clamp */
    TEST_ASSERT(v2_crsf2_rssi_map(0, 105) == V2_CRSF2_RSSI_STANDBY);

    /* 50Hz 900 sensitivity = 120 => range -30..-120 dBm (90 dB). */
    TEST_ASSERT(v2_crsf2_rssi_map(0xD0, 120) == 20);  /* -48 dBm */
    TEST_ASSERT(v2_crsf2_rssi_map(0xB0, 120) == 56);  /* -80 dBm */
    TEST_ASSERT(v2_crsf2_rssi_map(0x9C, 120) == 78);  /* -100 dBm */
    TEST_ASSERT(v2_crsf2_rssi_map(0x88, 120) == 100); /* -120 dBm */

    /* A linearized value of 31 must not collide with PL18 standby (0x1F). */
    TEST_ASSERT(v2_crsf2_rssi_map(0xCB, 105) == 30);  /* -53 dBm -> 31 -> 30 */

    /* Invalid/unknown sensitivity falls back to the unified default
       sensitivity, never to a direct |dBm| value. */
    TEST_ASSERT(v2_crsf2_rssi_map(0xD0, 0) == 24);    /* default 105 */
    TEST_ASSERT(v2_crsf2_rssi_map(0x88, 0) == 100);
    TEST_ASSERT(v2_crsf2_rssi_map(0xE1, 0) == 1);     /* -31 dBm */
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
    /* ELRS 4.x 500Hz 2.4G (rf_mode 29 -> sensitivity 105). RSSI1 -48 (0xD0),
       RSSI2 -70 (0xBA), active antenna 1, downlink -80 (0xB0). */
    uint8_t f[14] = {
        0xEA, 0x0C, 0x14, 0xD0, 0xBA, 0x64, 0xF9,
        0x01, 29, 0x03, 0xB0, 0x63, 0xF9, 0x00,
    };
    seal_link_stats(f);
    TEST_ASSERT(v2_crsf2_rewrite_link_stats(f, sizeof(f), 4));
    TEST_ASSERT(f[0] == 0xEA && f[1] == 0x0C && f[2] == 0x14);
    TEST_ASSERT(f[3] == 24);   /* -48 dBm -> 24 */
    TEST_ASSERT(f[4] == 53);   /* active antenna 2: -70 dBm -> 53 */
    TEST_ASSERT(f[10] == 67);  /* downlink -80 dBm -> 67 */
    TEST_ASSERT(f[13] == v2_crsf2_crc8_d5(&f[2], 11));
    TEST_ASSERT(f[5] == 100 && f[6] == 0xF9 && f[7] == 1 && f[8] == 29 && f[9] == 3);
}

static void test_link_stats_uses_active_antenna_for_offset1(void)
{
    /* Single-radio receiver with antenna 0 active: RSSI2 stays 0, but the
       PL18 reads only offset 1, so it must receive antenna 1's RSSI. */
    uint8_t f[14] = {
        0xEA, 0x0C, 0x14, 0xD0, 0x00, 0x64, 0x00,
        0x00, 29, 0x02, 0x00, 0x00, 0x00, 0x00,
    };
    seal_link_stats(f);
    TEST_ASSERT(v2_crsf2_rewrite_link_stats(f, sizeof(f), 4));
    TEST_ASSERT(f[3] == 24);
    TEST_ASSERT(f[4] == 24);
    TEST_ASSERT(f[10] == V2_CRSF2_RSSI_STANDBY);
    TEST_ASSERT(f[13] == v2_crsf2_crc8_d5(&f[2], 11));

    /* Active antenna 1 with its RSSI unavailable falls back to antenna 1 RSSI. */
    uint8_t g[14] = {
        0xEA, 0x0C, 0x14, 0xBA, 0x00, 0x64, 0x00,
        0x01, 29, 0x02, 0x00, 0x00, 0x00, 0x00,
    };
    seal_link_stats(g);
    TEST_ASSERT(v2_crsf2_rewrite_link_stats(g, sizeof(g), 4));
    TEST_ASSERT(g[4] == 53);

    /* Both antennas unavailable -> standby sentinel. */
    uint8_t h[14] = {
        0xEA, 0x0C, 0x14, 0x00, 0x00, 0x00, 0x00,
        0x00, 29, 0x02, 0x00, 0x00, 0x00, 0x00,
    };
    seal_link_stats(h);
    TEST_ASSERT(v2_crsf2_rewrite_link_stats(h, sizeof(h), 4));
    TEST_ASSERT(h[4] == V2_CRSF2_RSSI_STANDBY);
}

static void test_legacy_firmware_uses_same_sensitivity_table(void)
{
    /* ELRS 3.x rf_mode 2 = 50Hz (canonical 2.4G sensitivity 115 => span 85):
       -48 dBm -> (18*100 + 42) / 85 = 21. */
    uint8_t f[14] = {
        0xEA, 0x0C, 0x14, 0xD0, 0xD0, 0x64, 0x00,
        0x00, 2, 0x02, 0x00, 0x00, 0x00, 0x00,
    };
    seal_link_stats(f);
    TEST_ASSERT(v2_crsf2_rewrite_link_stats(f, sizeof(f), 3));
    TEST_ASSERT(f[4] == 21);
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
    TEST_ASSERT(!v2_crsf2_rewrite_link_stats(f, sizeof(f), 4));
    TEST_ASSERT(memcmp(f, orig, sizeof(f)) == 0);

    uint8_t short_frame[13] = {
        0xEA, 0x0B, 0x14, 0xD0, 0xBA, 0x64, 0xF9,
        0x01, 29, 0x03, 0xB0, 0x63, 0x00,
    };
    TEST_ASSERT(!v2_crsf2_rewrite_link_stats(short_frame, sizeof(short_frame), 4));
}

void test_crsf2_wire(void)
{
    test_raw_magnitude();
    test_sensitivity_is_version_independent();
    test_linearized_mapping();
    test_crc_matches_protocol_examples();
    test_link_stats_rewrite_active_antenna();
    test_link_stats_uses_active_antenna_for_offset1();
    test_legacy_firmware_uses_same_sensitivity_table();
    test_non_link_stats_left_alone();
}
