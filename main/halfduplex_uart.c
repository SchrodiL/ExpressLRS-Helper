#include "halfduplex_uart.h"

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "soc/gpio_pins.h"
#include "soc/gpio_sig_map.h"

#include "user_config.h"

static const char *TAG = "crsf_tx";

// Routed through the GPIO matrix exactly like ExpressLRS
// CRSFHandset::duplex_set_TX()/duplex_set_RX().
_Static_assert(CRSF_UART_NUM == UART_NUM_1,
               "update CRSF_TX_SIG/CRSF_RX_SIG for the selected UART");
#define CRSF_TX_SIG U1TXD_OUT_IDX
#define CRSF_RX_SIG U1RXD_IN_IDX

static uint32_t g_current_baudrate = CRSF_BAUDRATE;
static bool g_inverted = (CRSF_TXRX_INVERTED != 0);
static QueueHandle_t g_event_queue = NULL;

// ExpressLRS duplex_set_TX():
//   floating pulls -> preload idle level -> output direction ->
//   detach UART RX (feed a constant) -> route UART TX onto the pad.
//
// The order matters: gpio_set_direction(OUTPUT) internally calls
// gpio_output_enable(), which routes FUNCx_OUT_SEL to SIG_GPIO_OUT_IDX and
// disconnects the UART. Routing the UART TX must therefore happen AFTER it.
static void halfduplex_bus_set_tx(void)
{
	gpio_set_pull_mode(CRSF_GPIO_TXRX, GPIO_FLOATING);
	gpio_set_level(CRSF_GPIO_TXRX, g_inverted ? 0 : 1);
	gpio_set_direction(CRSF_GPIO_TXRX, GPIO_MODE_OUTPUT);

	// Feed a constant into the RX matrix while we drive the pad so our own
	// bytes are never received (ExpressLRS MATRIX_DETACH_IN_LOW/HIGH).
	esp_rom_gpio_connect_in_signal(
		g_inverted ? GPIO_MATRIX_CONST_ZERO_INPUT : GPIO_MATRIX_CONST_ONE_INPUT,
		CRSF_RX_SIG, false);

	esp_rom_gpio_connect_out_signal(CRSF_GPIO_TXRX, CRSF_TX_SIG, g_inverted, false);
}

// ExpressLRS duplex_set_RX():
//   input direction -> route the pad into the UART RX matrix -> pulls.
// gpio_set_direction(INPUT) calls gpio_output_disable(), which clears the
// output enable and switches OEN_SEL to the GPIO register, so the pad is
// really released on ESP32-C3.
static void halfduplex_bus_set_rx(void)
{
	gpio_set_direction(CRSF_GPIO_TXRX, GPIO_MODE_INPUT);
	esp_rom_gpio_connect_in_signal(CRSF_GPIO_TXRX, CRSF_RX_SIG, g_inverted);

	if (g_inverted) {
		gpio_pulldown_en(CRSF_GPIO_TXRX);
		gpio_pullup_dis(CRSF_GPIO_TXRX);
	} else {
		gpio_pullup_en(CRSF_GPIO_TXRX);
		gpio_pulldown_dis(CRSF_GPIO_TXRX);
	}
}

esp_err_t halfduplex_uart_init(void)
{
	g_current_baudrate = CRSF_BAUDRATE;
	g_inverted = (CRSF_TXRX_INVERTED != 0);

	const uart_config_t cfg = {
		.baud_rate = (int)g_current_baudrate,
		.data_bits = UART_DATA_8_BITS,
		.parity = UART_PARITY_DISABLE,
		.stop_bits = UART_STOP_BITS_1,
		.flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
		.source_clk = UART_SCLK_DEFAULT,
	};

	ESP_RETURN_ON_ERROR(uart_driver_install(CRSF_UART_NUM, 2048, 0, 16,
							 &g_event_queue, 0),
					TAG,
					"uart_driver_install failed");
	ESP_RETURN_ON_ERROR(uart_param_config(CRSF_UART_NUM, &cfg), TAG,
						"uart_param_config failed");
	// The module replies are short (< 120-byte FIFO threshold), so the driver
	// normally posts UART_DATA from the RX timeout. Shorten the timeout from
	// the default 10 symbol periods (~29 us) to 2 (~6 us) so the bridge task
	// wakes soon after the last module byte.
	ESP_RETURN_ON_ERROR(uart_set_rx_timeout(CRSF_UART_NUM, 2), TAG,
						"uart_set_rx_timeout failed");
	ESP_RETURN_ON_ERROR(uart_set_pin(CRSF_UART_NUM,
							 CRSF_GPIO_TXRX,
							 CRSF_GPIO_TXRX,
							 UART_PIN_NO_CHANGE,
							 UART_PIN_NO_CHANGE),
					TAG,
					"uart_set_pin failed");
	ESP_RETURN_ON_ERROR(uart_set_mode(CRSF_UART_NUM, UART_MODE_UART), TAG,
						"uart_set_mode failed");

	halfduplex_bus_set_rx();
	uart_flush_input(CRSF_UART_NUM);

	ESP_LOGI(TAG, "CRSF UART ready: pin=%d baud=%lu polarity=%s",
			 (int)CRSF_GPIO_TXRX,
			 (unsigned long)g_current_baudrate,
			 g_inverted ? "inverted (S.Port)" : "normal");
	return ESP_OK;
}

uint32_t halfduplex_uart_get_baudrate(void)
{
	return g_current_baudrate;
}

esp_err_t halfduplex_uart_set_line_config(uint32_t baud, bool inverted)
{
	if (baud == 0U) {
		return ESP_ERR_INVALID_ARG;
	}
	if (baud == g_current_baudrate && inverted == g_inverted) {
		return ESP_OK;
	}

	(void)uart_wait_tx_done(CRSF_UART_NUM, pdMS_TO_TICKS(20));
	uart_flush_input(CRSF_UART_NUM);

	const uart_config_t cfg = {
		.baud_rate = (int)baud,
		.data_bits = UART_DATA_8_BITS,
		.parity = UART_PARITY_DISABLE,
		.stop_bits = UART_STOP_BITS_1,
		.flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
		.source_clk = UART_SCLK_DEFAULT,
	};
	const esp_err_t err = uart_param_config(CRSF_UART_NUM, &cfg);
	if (err != ESP_OK) {
		return err;
	}

	g_current_baudrate = baud;
	g_inverted = inverted;
	halfduplex_bus_set_rx();
	return ESP_OK;
}

int halfduplex_uart_send_blocking(const uint8_t *buf, size_t len)
{
	if (!buf || len == 0U) {
		return -1;
	}

	halfduplex_bus_set_tx();

	const int written = uart_write_bytes(CRSF_UART_NUM, buf, len);

	// ExpressLRS waits until the transmitter is idle, then immediately goes
	// back to RX so the module can answer in the very next bit times.
	const esp_err_t wait_err = uart_wait_tx_done(CRSF_UART_NUM, pdMS_TO_TICKS(20));
	if (wait_err != ESP_OK) {
		ESP_LOGW(TAG, "uart_wait_tx_done failed: 0x%x", (unsigned)wait_err);
	}

	// RX was detached during TX, so there is no echo to flush.
	halfduplex_bus_set_rx();

	return written;
}

int halfduplex_uart_read_bytes(uint8_t *buf, size_t max_len)
{
	if (!buf || max_len == 0U) {
		return -1;
	}

	return uart_read_bytes(CRSF_UART_NUM, buf, max_len, 0);
}

void halfduplex_uart_flush_input(void)
{
	uart_flush_input(CRSF_UART_NUM);
}

bool halfduplex_uart_wait_event(void)
{
	if (!g_event_queue) {
		return false;
	}
	uart_event_t evt;
	return xQueueReceive(g_event_queue, &evt, portMAX_DELAY) == pdTRUE;
}
