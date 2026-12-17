#include "log_gate.h"

// Board entry point (main/v2/v2_main.c).
void v2_app_main(void);

void app_main(void)
{
    log_gate_start();
    v2_app_main();
}
