#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// CRSF2 / PL18 Ultra link-statistics (0x14) wire helpers.
//
// The radio displays RSSI in negative dBm and expects positive magnitudes
// (dBm * -1, e.g. 0x30 = 48 -> -48 dBm). It uses 0xFF as the standby sentinel
// that leaves RSSI unchanged; 0x1F is an ordinary magnitude (31 -> -31 dBm,
// confirmed on hardware 2026-12-28). ELRS TX modules send the standard CRSF
// signed negative int8 instead (e.g. -48 dBm = 0xD0). The bridge converts the
// module frame before forwarding it.

#define V2_CRSF2_FRAMETYPE_LINK_STATS 0x14u
#define V2_CRSF2_RSSI_STANDBY         0xFFu

static inline uint8_t v2_crsf2_crc8_d5(const uint8_t *data, size_t len)
{
    uint8_t crc = 0;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0xD5)
                               : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

// Convert one link-stat RSSI byte (signed negative ELRS wire byte or already
// positive magnitude) to the PL18 magnitude range. Unavailable RSSI maps to
// the 0xFF standby sentinel; 0x1F stays 31 (the PL18 displays -31 dBm for it).
// Note raw 0xFF on the wire is ELRS signed -1 dBm and converts to magnitude 1,
// so it never collides with the output-only standby sentinel.
static inline uint8_t v2_crsf2_rssi_magnitude(uint8_t raw)
{
    uint8_t mag = (raw >= 128u) ? (uint8_t)(256u - raw) : raw;
    if (mag == 0u) {
        return V2_CRSF2_RSSI_STANDBY;
    }
    if (mag > 100u) {
        mag = 100u;
    }
    return mag;
}

// Rewrite an address-normalized module reply in place for the PL18 radio.
// Only 0x14 link-stat frames are changed: offset 0 carries the active
// antenna's RSSI (the PL18 reads that field for its single RSSI display) as a
// positive magnitude, offset 1 stays the other antenna's positive magnitude,
// downlink RSSI (offset 7) becomes a positive magnitude, and the CRC is
// recomputed. When a link quality field is 0 the corresponding RSSI is stale
// (ELRS keeps the last uplink RSSI after telemetry loss), so it is replaced
// by the standby sentinel instead of forwarding a stale value. Returns true
// when modified.
static inline bool v2_crsf2_rewrite_link_stats(uint8_t *frame, size_t len)
{
    if (len < 14u || frame[2] != V2_CRSF2_FRAMETYPE_LINK_STATS) {
        return false;
    }

    const bool uplink_live = frame[5] != 0u;
    const bool downlink_live = frame[11] != 0u;
    const uint8_t rssi1 = uplink_live ? v2_crsf2_rssi_magnitude(frame[3])
                                      : V2_CRSF2_RSSI_STANDBY;
    const uint8_t rssi2 = uplink_live ? v2_crsf2_rssi_magnitude(frame[4])
                                      : V2_CRSF2_RSSI_STANDBY;
    const bool ant2 = frame[7] != 0u;

    uint8_t active = ant2 ? rssi2 : rssi1;
    if (active == V2_CRSF2_RSSI_STANDBY) {
        const uint8_t other = ant2 ? rssi1 : rssi2;
        if (other != V2_CRSF2_RSSI_STANDBY) {
            active = other;
        }
    }

    frame[3] = active;
    frame[4] = rssi2;
    frame[10] = downlink_live ? v2_crsf2_rssi_magnitude(frame[10])
                              : V2_CRSF2_RSSI_STANDBY;
    frame[len - 1u] = v2_crsf2_crc8_d5(&frame[2], len - 3u);
    return true;
}
