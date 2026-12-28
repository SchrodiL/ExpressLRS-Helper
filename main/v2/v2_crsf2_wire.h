#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// CRSF2 / PL18 Ultra link-statistics (0x14) wire helpers.
//
// The radio expects RSSI in the 0..100 field range (larger = weaker signal)
// and uses 0x1F as a standby sentinel that leaves RSSI unchanged. ELRS TX
// modules send the standard CRSF signed negative int8 dBm instead (e.g.
// -48 dBm = 0xD0). The bridge linearizes each direction's dBm RSSI over its
// RF-mode link budget before forwarding it to the radio:
//
//   -30 dBm (strong reference)              -> 0
//   mode sensitivity (e.g. -105 dBm)        -> 100
//   RSSI between the two                    -> linear interpolation
//
// Stronger than -30 dBm clamps to 0; weaker than the mode sensitivity clamps
// to 100. Sensitivity exists once per canonical RF mode and does not depend on
// the ELRS firmware version; the version only resolves the rf_Mode index to
// that mode because ELRS 3.x and 4.x number their RF rate enums differently.
// Unrecognized mode/version uses a fixed default sensitivity (still linear).

#define V2_CRSF2_FRAMETYPE_LINK_STATS 0x14u
#define V2_CRSF2_RSSI_STANDBY         0x1Fu
#define V2_CRSF2_RSSI_STRONG_DBM      30   // |dBm| of the 0-point (-30 dBm)
#define V2_CRSF2_RSSI_MAX             100u
#define V2_CRSF2_RSSI_DEFAULT_SENS_DBM 105 // used when rf_mode cannot be resolved

// Canonical RF modes shared by the ELRS 3.x and 4.x enum tables. Band is part
// of the mode because the same rate has a different sensitivity on 900 MHz
// and 2.4 GHz.
typedef enum {
    V2_CRSF_MODE_UNKNOWN = 0,
    V2_CRSF_MODE_900_4HZ,
    V2_CRSF_MODE_900_25HZ,
    V2_CRSF_MODE_900_50HZ,
    V2_CRSF_MODE_900_100HZ,
    V2_CRSF_MODE_900_100FULL,
    V2_CRSF_MODE_900_150HZ,
    V2_CRSF_MODE_900_200HZ,
    V2_CRSF_MODE_900_200FULL,
    V2_CRSF_MODE_900_250HZ,
    V2_CRSF_MODE_900_333FULL,
    V2_CRSF_MODE_900_500HZ,
    V2_CRSF_MODE_900_D50HZ,
    V2_CRSF_MODE_900_K1000,
    V2_CRSF_MODE_2G4_25HZ,
    V2_CRSF_MODE_2G4_50HZ,
    V2_CRSF_MODE_2G4_100HZ,
    V2_CRSF_MODE_2G4_100FULL,
    V2_CRSF_MODE_2G4_150HZ,
    V2_CRSF_MODE_2G4_200HZ,
    V2_CRSF_MODE_2G4_200FULL,
    V2_CRSF_MODE_2G4_250HZ,
    V2_CRSF_MODE_2G4_333FULL,
    V2_CRSF_MODE_2G4_500HZ,
    V2_CRSF_MODE_2G4_D250HZ,
    V2_CRSF_MODE_2G4_D500HZ,
    V2_CRSF_MODE_2G4_F500HZ,
    V2_CRSF_MODE_2G4_F1000HZ,
    V2_CRSF_MODE_2G4_DK250HZ,
    V2_CRSF_MODE_2G4_DK500HZ,
    V2_CRSF_MODE_2G4_K1000HZ,
    V2_CRSF_MODE_DUAL_X100FULL,
    V2_CRSF_MODE_DUAL_X150HZ,
} v2_crsf2_mode_t;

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

// Convert an ELRS signed-negative wire RSSI byte (or an already positive
// magnitude) to a positive dBm magnitude. 0 means no RSSI available.
static inline int v2_crsf2_rssi_dbm_magnitude(uint8_t raw)
{
    if (raw == 0u) {
        return 0;
    }
    return (raw >= 128u) ? (int)(256u - raw) : (int)raw;
}

// Resolve a CRSF rf_Mode byte to the version-independent canonical mode.
static inline v2_crsf2_mode_t v2_crsf2_mode_from_rf_mode(uint8_t rf_mode,
                                                         uint8_t fw_major)
{
    if (fw_major >= 4) {
        // ELRS 4.x: 900 MHz 0..11, 2.4 GHz 20..36, dual-band 100..101.
        switch (rf_mode) {
        case 0:   return V2_CRSF_MODE_900_25HZ;
        case 1:   return V2_CRSF_MODE_900_50HZ;
        case 2:   return V2_CRSF_MODE_900_100HZ;
        case 3:   return V2_CRSF_MODE_900_100FULL;
        case 4:   return V2_CRSF_MODE_900_150HZ;
        case 5:   return V2_CRSF_MODE_900_200HZ;
        case 6:   return V2_CRSF_MODE_900_200FULL;
        case 7:   return V2_CRSF_MODE_900_250HZ;
        case 8:   return V2_CRSF_MODE_900_333FULL;
        case 9:   return V2_CRSF_MODE_900_500HZ;
        case 10:  return V2_CRSF_MODE_900_D50HZ;
        case 11:  return V2_CRSF_MODE_900_K1000;
        case 20:  return V2_CRSF_MODE_2G4_25HZ;
        case 21:  return V2_CRSF_MODE_2G4_50HZ;
        case 22:  return V2_CRSF_MODE_2G4_100HZ;
        case 23:  return V2_CRSF_MODE_2G4_100FULL;
        case 24:  return V2_CRSF_MODE_2G4_150HZ;
        case 25:  return V2_CRSF_MODE_2G4_200HZ;
        case 26:  return V2_CRSF_MODE_2G4_200FULL;
        case 27:  return V2_CRSF_MODE_2G4_250HZ;
        case 28:  return V2_CRSF_MODE_2G4_333FULL;
        case 29:  return V2_CRSF_MODE_2G4_500HZ;
        case 30:  return V2_CRSF_MODE_2G4_D250HZ;
        case 31:  return V2_CRSF_MODE_2G4_D500HZ;
        case 32:  return V2_CRSF_MODE_2G4_F500HZ;
        case 33:  return V2_CRSF_MODE_2G4_F1000HZ;
        case 34:  return V2_CRSF_MODE_2G4_DK250HZ;
        case 35:  return V2_CRSF_MODE_2G4_DK500HZ;
        case 36:  return V2_CRSF_MODE_2G4_K1000HZ;
        case 100: return V2_CRSF_MODE_DUAL_X100FULL;
        case 101: return V2_CRSF_MODE_DUAL_X150HZ;
        default:  return V2_CRSF_MODE_UNKNOWN;
        }
    }
    if (fw_major >= 1 && fw_major <= 3) {
        // ELRS 3.x enum (indices shared across bands resolve to the 2.4 GHz
        // sensitivity for 25Hz/50Hz/250Hz-style labels; 900-only rates keep
        // their 900 MHz entries).
        switch (rf_mode) {
        case 0:  return V2_CRSF_MODE_900_4HZ;
        case 1:  return V2_CRSF_MODE_900_25HZ;
        case 2:  return V2_CRSF_MODE_2G4_50HZ;
        case 3:  return V2_CRSF_MODE_900_100HZ;
        case 4:  return V2_CRSF_MODE_2G4_100FULL;
        case 5:  return V2_CRSF_MODE_2G4_150HZ;
        case 6:  return V2_CRSF_MODE_900_200HZ;
        case 7:  return V2_CRSF_MODE_2G4_250HZ;
        case 8:  return V2_CRSF_MODE_2G4_333FULL;
        case 9:  return V2_CRSF_MODE_2G4_500HZ;
        case 10: return V2_CRSF_MODE_2G4_D250HZ;
        case 11: return V2_CRSF_MODE_2G4_D500HZ;
        case 12: return V2_CRSF_MODE_2G4_F500HZ;
        case 13: return V2_CRSF_MODE_2G4_F1000HZ;
        case 14: return V2_CRSF_MODE_900_D50HZ;
        case 15: return V2_CRSF_MODE_900_200FULL;
        case 16: return V2_CRSF_MODE_2G4_DK500HZ;
        case 17: return V2_CRSF_MODE_2G4_K1000HZ;
        case 18: return V2_CRSF_MODE_900_K1000;
        case 19: return V2_CRSF_MODE_900_K1000;
        default: return V2_CRSF_MODE_UNKNOWN;
        }
    }
    return V2_CRSF_MODE_UNKNOWN;
}

// Single sensitivity table, independent of the ELRS firmware version.
// Returns a positive dBm magnitude (e.g. 105 for -105 dBm); 0 for unknown.
static inline int v2_crsf2_mode_sensitivity_dbm(v2_crsf2_mode_t mode)
{
    switch (mode) {
    case V2_CRSF_MODE_900_4HZ:        return 126;
    case V2_CRSF_MODE_900_25HZ:       return 123;
    case V2_CRSF_MODE_900_50HZ:       return 120;
    case V2_CRSF_MODE_900_100HZ:      return 117;
    case V2_CRSF_MODE_900_100FULL:    return 112;
    case V2_CRSF_MODE_900_150HZ:      return 112;
    case V2_CRSF_MODE_900_200HZ:      return 112;
    case V2_CRSF_MODE_900_200FULL:    return 111;
    case V2_CRSF_MODE_900_250HZ:      return 111;
    case V2_CRSF_MODE_900_333FULL:    return 105;
    case V2_CRSF_MODE_900_500HZ:      return 105;
    case V2_CRSF_MODE_900_D50HZ:      return 112;
    case V2_CRSF_MODE_900_K1000:      return 101;
    case V2_CRSF_MODE_2G4_25HZ:       return 118;
    case V2_CRSF_MODE_2G4_50HZ:       return 115;
    case V2_CRSF_MODE_2G4_100HZ:      return 112;
    case V2_CRSF_MODE_2G4_100FULL:    return 112;
    case V2_CRSF_MODE_2G4_150HZ:      return 112;
    case V2_CRSF_MODE_2G4_200HZ:      return 110;
    case V2_CRSF_MODE_2G4_200FULL:    return 109;
    case V2_CRSF_MODE_2G4_250HZ:      return 108;
    case V2_CRSF_MODE_2G4_333FULL:    return 105;
    case V2_CRSF_MODE_2G4_500HZ:      return 105;
    case V2_CRSF_MODE_2G4_D250HZ:     return 104;
    case V2_CRSF_MODE_2G4_D500HZ:     return 104;
    case V2_CRSF_MODE_2G4_F500HZ:     return 104;
    case V2_CRSF_MODE_2G4_F1000HZ:    return 104;
    case V2_CRSF_MODE_2G4_DK250HZ:    return 103;
    case V2_CRSF_MODE_2G4_DK500HZ:    return 103;
    case V2_CRSF_MODE_2G4_K1000HZ:    return 103;
    case V2_CRSF_MODE_DUAL_X100FULL:  return 112;
    case V2_CRSF_MODE_DUAL_X150HZ:    return 112;
    default:                          return 0;
    }
}

static inline int v2_crsf2_sensitivity_dbm(uint8_t rf_mode, uint8_t fw_major)
{
    const int sens = v2_crsf2_mode_sensitivity_dbm(
        v2_crsf2_mode_from_rf_mode(rf_mode, fw_major));
    return (sens > 0) ? sens : V2_CRSF2_RSSI_DEFAULT_SENS_DBM;
}

// Map one wire RSSI byte to the CRSF2/PL18 0..100 scale using the mode's
// sensitivity. There is no direct dBm output path: unknown sensitivities use
// V2_CRSF2_RSSI_DEFAULT_SENS_DBM and still run through the same linear map.
static inline uint8_t v2_crsf2_rssi_map(uint8_t raw, int sensitivity_dbm)
{
    const int mag = v2_crsf2_rssi_dbm_magnitude(raw);
    if (mag <= 0) {
        return V2_CRSF2_RSSI_STANDBY;
    }
    if (sensitivity_dbm <= V2_CRSF2_RSSI_STRONG_DBM) {
        sensitivity_dbm = V2_CRSF2_RSSI_DEFAULT_SENS_DBM;
    }

    int out;
    if (mag <= V2_CRSF2_RSSI_STRONG_DBM) {
        out = 0;
    } else if (mag >= sensitivity_dbm) {
        out = (int)V2_CRSF2_RSSI_MAX;
    } else {
        const int span = sensitivity_dbm - V2_CRSF2_RSSI_STRONG_DBM;
        out = ((mag - V2_CRSF2_RSSI_STRONG_DBM) * (int)V2_CRSF2_RSSI_MAX +
               span / 2) / span;
    }

    if (out < 0) {
        out = 0;
    }
    if (out > (int)V2_CRSF2_RSSI_MAX) {
        out = (int)V2_CRSF2_RSSI_MAX;
    }
    if (out == (int)V2_CRSF2_RSSI_STANDBY) {
        out = (int)V2_CRSF2_RSSI_STANDBY - 1;
    }
    return (uint8_t)out;
}

// Rewrite an address-normalized module reply in place for the PL18 radio.
// Only 0x14 link-stat frames are changed: RSSI fields 0/1/7 become
// sensitivity-linearized 0..100 values, offset 1 carries the active antenna's
// RSSI (PL18 Ultra reads only offset 1), and the CRC is recomputed.
static inline bool v2_crsf2_rewrite_link_stats(uint8_t *frame, size_t len,
                                               uint8_t fw_major)
{
    if (len < 14u || frame[2] != V2_CRSF2_FRAMETYPE_LINK_STATS) {
        return false;
    }

    const int sens = v2_crsf2_sensitivity_dbm(frame[8], fw_major);
    const bool ant2 = frame[7] != 0u;
    const uint8_t raw1 = frame[3];
    const uint8_t raw2 = frame[4];
    const uint8_t raw_active = ant2 ? raw2 : raw1;
    const uint8_t raw_other = ant2 ? raw1 : raw2;
    const uint8_t raw_selected = (raw_active != 0u) ? raw_active : raw_other;

    frame[3] = v2_crsf2_rssi_map(raw1, sens);
    frame[4] = v2_crsf2_rssi_map(raw_selected, sens);
    frame[10] = v2_crsf2_rssi_map(frame[10], sens);
    frame[len - 1u] = v2_crsf2_crc8_d5(&frame[2], len - 3u);
    return true;
}
