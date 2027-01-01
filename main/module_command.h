#pragma once

#include <stdint.h>

/* CRSF command parameter status values (crsf.md 0x2B COMMAND). */
#define CRSF_CMD_STATUS_READY               0
#define CRSF_CMD_STATUS_START               1
#define CRSF_CMD_STATUS_PROGRESS            2
#define CRSF_CMD_STATUS_CONFIRMATION_NEEDED 3
#define CRSF_CMD_STATUS_CONFIRM             4
#define CRSF_CMD_STATUS_CANCEL              5
#define CRSF_CMD_STATUS_POLL                6

/* Map a UI "execute" write to the value TBS expects for the cached state. */
uint8_t module_command_map_write(uint8_t cached_status, uint8_t requested_status);
