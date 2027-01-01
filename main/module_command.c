#include "module_command.h"

uint8_t module_command_map_write(uint8_t cached_status, uint8_t requested_status)
{
    if (requested_status == CRSF_CMD_STATUS_CONFIRM) {
        return cached_status == CRSF_CMD_STATUS_CONFIRMATION_NEEDED
                   ? CRSF_CMD_STATUS_CONFIRM
                   : CRSF_CMD_STATUS_START;
    }
    return requested_status;
}
