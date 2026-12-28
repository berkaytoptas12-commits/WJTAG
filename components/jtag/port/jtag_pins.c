/*
 * SPDX-License-Identifier: MIT
 */
#include <string.h>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/gpio_sig_map.h"
#include "jtag_pins.h"

/* SPI2 belongs to the display. */
#define JTAG_SPI_HOST  SPI3_HOST
#define JTAG_SPI_CLK   SPI3_CLK_OUT_IDX
#define JTAG_SPI_MOSI  SPI3_D_OUT_IDX
/* Clock-to-output of the device plus the wires, for the driver's check. */
#define TDO_DELAY_NS   15

static const char *TAG = "jtag";
uint32_t pins_half_cycles = 60;
static bool bus_ready;
static spi_device_handle_t device;

static void release_device(void)
{
	if (device == NULL)
		return;
	spi_device_release_bus(device);
	spi_bus_remove_device(device);
	device = NULL;
}

void pins_start(bool spi)
{
	const uint64_t outputs = BIT64(CONFIG_JTAG_GPIO_TCK) | BIT64(CONFIG_JTAG_GPIO_TMS) |
				 BIT64(CONFIG_JTAG_GPIO_TDI) | BIT64(CONFIG_JTAG_GPIO_TRST);
	const gpio_config_t out = {.pin_bit_mask = outputs, .mode = GPIO_MODE_OUTPUT};
	const gpio_config_t in = {
		.pin_bit_mask = BIT64(CONFIG_JTAG_GPIO_TDO),
		.mode = GPIO_MODE_INPUT,
		/* An unconnected TDO then reads as a constant, not as noise. */
		.pull_up_en = GPIO_PULLUP_ENABLE,
	};

	/* Levels first, so that enabling the outputs makes no edge on TCK.
	 * TRST is driven high, not pulled up: boards may pull it down. */
	pin_tck(1);
	pin_tms(1);
	pin_tdi(1);
	pin_trst(1);
	/* Slow edges ring less. Ringing on TCK would look like extra clocks. */
	const gpio_drive_cap_t strength = spi ? GPIO_DRIVE_CAP_1 : GPIO_DRIVE_CAP_0;
	gpio_set_drive_capability(CONFIG_JTAG_GPIO_TCK, strength);
	gpio_set_drive_capability(CONFIG_JTAG_GPIO_TMS, strength);
	gpio_set_drive_capability(CONFIG_JTAG_GPIO_TDI, strength);
	gpio_set_drive_capability(CONFIG_JTAG_GPIO_TRST, strength);
	gpio_config(&out);
	gpio_config(&in);

	if (spi) {
		/* This connects the pins to the controller. An edge on TCK is
		 * harmless here: TMS is high and a TAP reset follows. */
		const spi_bus_config_t bus = {
			.sclk_io_num = CONFIG_JTAG_GPIO_TCK,
			.mosi_io_num = CONFIG_JTAG_GPIO_TDI,
			.miso_io_num = CONFIG_JTAG_GPIO_TDO,
			.quadwp_io_num = -1,
			.quadhd_io_num = -1,
		};
		const esp_err_t err = spi_bus_initialize(JTAG_SPI_HOST, &bus, SPI_DMA_DISABLED);
		bus_ready = err == ESP_OK;
		if (!bus_ready)
			ESP_LOGE(TAG, "SPI bus: %s", esp_err_to_name(err));
		/* From now on the pins only change their signal source. */
		gpio_set_pull_mode(CONFIG_JTAG_GPIO_TDO, GPIO_PULLUP_ONLY);
		pins_route_spi(false);
		gpio_set_direction(CONFIG_JTAG_GPIO_TCK, GPIO_MODE_OUTPUT);
		gpio_set_direction(CONFIG_JTAG_GPIO_TDI, GPIO_MODE_OUTPUT);
		pins_route_spi(false);
		gpio_ll_set_output_enable_ctrl(&GPIO, CONFIG_JTAG_GPIO_TCK, false, false);
		gpio_ll_set_output_enable_ctrl(&GPIO, CONFIG_JTAG_GPIO_TDI, false, false);
	}
}

void pins_stop(void)
{
	release_device();
	if (bus_ready)
		spi_bus_free(JTAG_SPI_HOST);
	bus_ready = false;

	const gpio_config_t off = {
		.pin_bit_mask = BIT64(CONFIG_JTAG_GPIO_TCK) | BIT64(CONFIG_JTAG_GPIO_TMS) |
				BIT64(CONFIG_JTAG_GPIO_TDI) | BIT64(CONFIG_JTAG_GPIO_TDO) |
				BIT64(CONFIG_JTAG_GPIO_TRST),
		.mode = GPIO_MODE_INPUT,
		/* Weak enough for another programmer, but the lines do not float. */
		.pull_up_en = GPIO_PULLUP_ENABLE,
	};
	gpio_config(&off);
}

void pins_set_khz(uint32_t khz)
{
	pins_half_cycles = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ * 1000u / 2u / (khz > 0 ? khz : 1);
}

bool pins_spi_set_khz(uint32_t khz)
{
	if (!bus_ready)
		return false;
	release_device();
	const spi_device_interface_config_t config = {
		.mode = 3, /* Clock idles high, data is sampled on the rising edge. */
		.clock_speed_hz = khz * 1000,
		.input_delay_ns = TDO_DELAY_NS,
		.spics_io_num = -1,
		.flags = SPI_DEVICE_BIT_LSBFIRST,
		.queue_size = 1,
	};
	if (spi_bus_add_device(JTAG_SPI_HOST, &config, &device) != ESP_OK) {
		device = NULL;
		return false;
	}
	/* Owning the bus saves time per transfer. The dummy transfer sets the
	 * idle level of the clock while the pins still belong to the GPIOs. */
	uint8_t dummy = 0xff;
	if (spi_device_acquire_bus(device, portMAX_DELAY) != ESP_OK)
		return false;
	pins_spi_transfer(&dummy, &dummy, 1);
	return true;
}

void pins_route_spi(bool spi)
{
	gpio_ll_set_output_signal_matrix_source(&GPIO, CONFIG_JTAG_GPIO_TDI,
						spi ? JTAG_SPI_MOSI : SIG_GPIO_OUT_IDX, false);
	gpio_ll_set_output_signal_matrix_source(&GPIO, CONFIG_JTAG_GPIO_TCK,
						spi ? JTAG_SPI_CLK : SIG_GPIO_OUT_IDX, false);
}

void pins_spi_transfer(const uint8_t *out, uint8_t *in, uint32_t bytes)
{
	/* The driver copies 32-bit words. */
	uint32_t tx[16], rx[16];
	memcpy(tx, out, bytes);
	spi_transaction_t transaction = {
		.length = bytes * 8,
		.tx_buffer = tx,
		.rx_buffer = rx,
	};
	if (spi_device_polling_transmit(device, &transaction) != ESP_OK)
		memset(rx, 0, sizeof(rx)); /* Shows up as wrong data. */
	memcpy(in, rx, bytes);
}

/* At least the given time, never less. Long waits let other tasks run, and
 * so does one tick every half second to keep the idle task (watchdog) alive. */
void pins_delay_us(uint32_t us)
{
	static int64_t last_yield;
	const uint32_t tick_us = portTICK_PERIOD_MS * 1000;

	if (us >= tick_us) {
		vTaskDelay(us / tick_us + 1);
		last_yield = esp_timer_get_time();
		return;
	}
	if (us > 0)
		esp_rom_delay_us(us);
	if (esp_timer_get_time() - last_yield > 500000) {
		vTaskDelay(1);
		last_yield = esp_timer_get_time();
	}
}
