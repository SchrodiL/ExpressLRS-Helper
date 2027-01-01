#include "module_command.h"
#include "test_harness.h"

void test_module_command(void)
{
    TEST_ASSERT(module_command_map_write(CRSF_CMD_STATUS_READY, 4) ==
                CRSF_CMD_STATUS_START);
    TEST_ASSERT(module_command_map_write(CRSF_CMD_STATUS_PROGRESS, 4) ==
                CRSF_CMD_STATUS_START);
    TEST_ASSERT(module_command_map_write(CRSF_CMD_STATUS_CONFIRMATION_NEEDED, 4) ==
                CRSF_CMD_STATUS_CONFIRM);
    TEST_ASSERT(module_command_map_write(CRSF_CMD_STATUS_CONFIRMATION_NEEDED, 5) ==
                CRSF_CMD_STATUS_CANCEL);
    TEST_ASSERT(module_command_map_write(CRSF_CMD_STATUS_READY, 5) ==
                CRSF_CMD_STATUS_CANCEL);
    TEST_ASSERT(module_command_map_write(CRSF_CMD_STATUS_PROGRESS, 6) ==
                CRSF_CMD_STATUS_POLL);
}
