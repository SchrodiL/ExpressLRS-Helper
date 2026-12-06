#include "board.h"

// The actual entry point lives in main/legacy or main/v2, selected at build
// time (BOARD=LEGACY / BOARD=V2) so the two boards never share board code.
void app_main(void)
{
    board_app_main();
}
