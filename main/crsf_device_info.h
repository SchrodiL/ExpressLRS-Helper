#pragma once

#include <stddef.h>
#include <stdint.h>

/*
 * Length of the NUL-terminated name field in a 0x29 device-info frame,
 * counted from frame[5] (sync, len, type, dest, origin precede it).
 *
 * The CRSF trailer follows the terminator, so the name's own NUL is the
 * authoritative length; a module whose trailer is longer than ELRS's still
 * keeps its fw/fldcnt offsets after the name. When no terminator appears
 * inside the region the ELRS layout assumes (payload_len - 18), fall back to
 * that size. Precondition: payload_len >= 18 (crsf_parse_device_info checks
 * this); returns 0 otherwise.
 */
static inline size_t crsf_device_info_name_size(const uint8_t *frame, uint8_t payload_len)
{
    if (payload_len < 18U) {
        return 0;
    }
    const size_t max_name_size = (size_t)(payload_len - 18U);
    for (size_t i = 0; i < max_name_size; i++) {
        if (frame[5 + i] == 0) {
            return i + 1U;
        }
    }
    return max_name_size;
}
