#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// CRSF2 / PL18 Ultra link-statistics (0x14) wire helpers.
//
// The radio displays RSSI in negative dBm and expects positive magnitudes
// (dBm * -1, e.g. 0x30 = 48 -> -48 dBm). It uses 0x1F as a standby sentinel
// that leaves RSSI unchanged. ELRS TX modules send the standard CRSF signed
// negative int8 instead (e.g. -48 dBm = 0xD0). The bridge converts the module
// frame before forwarding it.

#define V2_CRSF2_FRAMETYPE_LINK_STATS 0x14u
#define V2_CRSF2_RSSI_STANDBY         0x1Fu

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
// positive magnitude) to the PL18 magnitude range. 0x1F is reserved by the
// radio as standby, so unavailable values map there and a real -31 dBm
// magnitude is nudged to 30 to avoid being ignored.
static inline uint8_t v2_crsf2_rssi_magnitude(uint8_t raw)
{
    uint8_t mag = (raw >= 128u) ? (uint8_t)(256u - raw) : raw;
    if (mag == 0u) {
        return V2_CRSF2_RSSI_STANDBY;
    }
    if (mag > 100u) {
        mag = 100u;
    }
    if (mag == V2_CRSF2_RSSI_STANDBY) {
        mag = (uint8_t)(V2_CRSF2_RSSI_STANDBY - 1u);
    }
    return mag;
}

// Rewrite an address-normalized module reply in place for the PL18 radio.
// Only 0x14 link-stat frames are changed: offset 0 carries the active
// antenna's RSSI (the PL18 reads that field for its single RSSI display) as a
// positive magnitude, offset 1 stays the other antenna's positive magnitude,
// downlink RSSI (offset 7) becomes a positive magnitude, and the CRC is
// recomputed. Returns true when modified.
static inline bool v2_crsf2_rewrite_link_stats(uint8_t *frame, size_t len)
{
    if (len < 14u || frame[2] != V2_CRSF2_FRAMETYPE_LINK_STATS) {
        return false;
    }

    const uint8_t rssi1 = v2_crsf2_rssi_magnitude(frame[3]);
    const uint8_t rssi2 = v2_crsf2_rssi_magnitude(frame[4]);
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
    frame[10] = v2_crsf2_rssi_magnitude(frame[10]);
    frame[len - 1u] = v2_crsf2_crc8_d5(&frame[2], len - 3u);
    return true;
}
