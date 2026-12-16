#pragma once

#include <stdbool.h>

// CRSF2 (PL18 Ultra) virtual telemetry test firmware.
// When V2_CRSF2_TELEMETRY_TEST is enabled, the helper listens on the shared
// CRSF wire in bypass/listen mode and answers every radio 0x16 channel frame
// with fake 0x14 link statistics and 0x08 battery frames after the PL18
// releases the bus (~800 us). Calls are no-ops in normal firmware.
void v2_crsf2_test_set_enabled(bool enabled);
