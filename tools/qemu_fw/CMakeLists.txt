cmake_minimum_required(VERSION 3.16)

# Build only main + its explicit dependency closure. This keeps the QEMU
# prototype small and, more importantly, keeps the real SPI/ADC/LCD drivers
# out of the link so the QEMU HAL in main/ can supply the esp_rgb panel and
# the UART-driven key ladder.
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(elrs_qemu_fw)
