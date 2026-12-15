#pragma once
#include <stdint.h>
#include <stddef.h>
typedef int spi_host_device_t;
#define SPI2_HOST 2
#define SPI_DMA_CH_AUTO 1
typedef struct { int mosi_io_num, miso_io_num, sclk_io_num, quadwp_io_num, quadhd_io_num; int max_transfer_sz; } spi_bus_config_t;
int spi_bus_initialize(spi_host_device_t, const spi_bus_config_t *, int);
