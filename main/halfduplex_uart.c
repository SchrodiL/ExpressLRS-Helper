#include "halfduplex_uart.h"

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_rom_sys.h"

#include "crsf_driver.h"
#include "user_config.h"

static const char *TAG = "crsf_tx";

static uint32_t g_tx_delay_us_by_len[CRSF_FRAME_MAX_LEN + 1];
static uint32_t g_current_baudrate = CRSF_BAUDRATE;

static void halfduplex_log_bus_switch_error(const char *phase, esp_err_t err)
{
	ESP_LOGW(TAG, "%s bus switch failed: 0x%x", phase, (unsigned)err);
}

static esp_err_t halfduplex_bus_set_tx(void)
{
	esp_err_t err = gpio_set_direction(CRSF_GPIO_TXRX, GPIO_MODE_INPUT_OUTPUT);
	if (err != ESP_OK) {
		return err;
	}

	err = gpio_pullup_dis(CRSF_GPIO_TXRX);
	if (err != ESP_OK) {
		return err;
	}

	return uart_set_pin(CRSF_UART_NUM,
					CRSF_GPIO_TXRX,
					CRSF_GPIO_TXRX,
					UART_PIN_NO_CHANGE,
					UART_PIN_NO_CHANGE);
}

static esp_err_t halfduplex_bus_set_rx(void)
{
	esp_err_t err = gpio_set_direction(CRSF_GPIO_TXRX, GPIO_MODE_INPUT);
	if (err != ESP_OK) {
		return err;
	}

	return gpio_pullup_en(CRSF_GPIO_TXRX);
}

static uint32_t halfduplex_compute_tx_delay_us(size_t len)
{
	if (len == 0U || g_current_baudrate == 0U) {
		return (uint32_t)CRSF_TXRX_GUARD_US;
	}

	const uint64_t bits = (uint64_t)len * 10ULL;
	const uint64_t us = (bits * 1000000ULL + (uint64_t)g_current_baudrate - 1ULL) /
						 (uint64_t)g_current_baudrate;
	return (uint32_t)us + (uint32_t)CRSF_TXRX_GUARD_US;
}

static uint32_t halfduplex_get_tx_delay_us(size_t len)
{
	if (len <= CRSF_FRAME_MAX_LEN) {
		return g_tx_delay_us_by_len[len];
	}

	return halfduplex_compute_tx_delay_us(len);
}

esp_err_t halfduplex_uart_init(void)
{
	g_current_baudrate = CRSF_BAUDRATE;

	const uart_config_t cfg = {
		.baud_rate = (int)g_current_baudrate,
		.data_bits = UART_DATA_8_BITS,
		.parity = UART_PARITY_DISABLE,
		.stop_bits = UART_STOP_BITS_1,
		.flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
		.source_clk = UART_SCLK_DEFAULT,
	};

	ESP_RETURN_ON_ERROR(uart_driver_install(CRSF_UART_NUM, 1024, 0, 0, NULL, 0), TAG,
					"uart_driver_install failed");
	ESP_RETURN_ON_ERROR(uart_param_config(CRSF_UART_NUM, &cfg), TAG,
					"uart_param_config failed");
	ESP_RETURN_ON_ERROR(uart_set_pin(CRSF_UART_NUM,
						 CRSF_GPIO_TXRX,
						 CRSF_GPIO_TXRX,
						 UART_PIN_NO_CHANGE,
						 UART_PIN_NO_CHANGE),
				TAG,
				"uart_set_pin failed");
	ESP_RETURN_ON_ERROR(uart_set_mode(CRSF_UART_NUM, UART_MODE_UART), TAG,
					"uart_set_mode failed");
	ESP_RETURN_ON_ERROR(halfduplex_bus_set_rx(), TAG, "halfduplex_bus_set_rx failed");

	for (size_t len = 0; len <= CRSF_FRAME_MAX_LEN; len++) {
		g_tx_delay_us_by_len[len] = halfduplex_compute_tx_delay_us(len);
	}

	return ESP_OK;
}

esp_err_t halfduplex_uart_set_baudrate(uint32_t baudrate)
{
	if (baudrate == 0U) {
		return ESP_ERR_INVALID_ARG;
	}

	ESP_RETURN_ON_ERROR(uart_set_baudrate(CRSF_UART_NUM, baudrate), TAG,
					"uart_set_baudrate failed");

	g_current_baudrate = baudrate;
	for (size_t len = 0; len <= CRSF_FRAME_MAX_LEN; len++) {
		g_tx_delay_us_by_len[len] = halfduplex_compute_tx_delay_us(len);
	}

	ESP_LOGI(TAG, "UART baudrate switched to %lu", (unsigned long)g_current_baudrate);
	return ESP_OK;
}

uint32_t halfduplex_uart_get_baudrate(void)
{
	return g_current_baudrate;
}

int halfduplex_uart_send_blocking(const uint8_t *buf, size_t len)
{
	if (!buf || len == 0U) {
		return -1;
	}

	const esp_err_t err = halfduplex_bus_set_tx();
	if (err != ESP_OK) {
		halfduplex_log_bus_switch_error("TX", err);
	}

	const int written = uart_write_bytes(CRSF_UART_NUM, buf, len);
	esp_rom_delay_us(halfduplex_get_tx_delay_us((size_t)((written > 0) ? written : 0)));

	// 丢弃半双工回显：TX 期间 UART RX 收到的自身发送字节
	uart_flush_input(CRSF_UART_NUM);

	const esp_err_t rx_err = halfduplex_bus_set_rx();
	if (rx_err != ESP_OK) {
		halfduplex_log_bus_switch_error("RX", rx_err);
	}

	return written;
}

int halfduplex_uart_read_bytes(uint8_t *buf, size_t max_len)
{
	if (!buf || max_len == 0U) {
		return -1;
	}

	return uart_read_bytes(CRSF_UART_NUM, buf, max_len, 0);
}
