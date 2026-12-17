#pragma once

// Serial log gate. Nothing is printed over the console by default: the PC
// must send "read" + Enter over the USB-Serial-JTAG port (H1 D+/D-) before
// ESP_LOG output starts. The gate closes again if the USB host unplugs or
// when the PC sends "stop" + Enter.
void log_gate_start(void);
