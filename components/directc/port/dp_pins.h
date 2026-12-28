/*
 * SPDX-License-Identifier: MIT
 *
 * JTAG pin access and delays for DirectC. The tests put their own dp_pins.h
 * first in the include path to connect a simulated FPGA instead.
 */
#ifndef DP_PINS_H
#define DP_PINS_H

#include <stdbool.h>
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "esp_cpu.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/gpio_ll.h"

#define HALF_PERIOD_CYCLES \
	(CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ * 1000 / 2 / CONFIG_DIRECTC_TCK_KHZ)

static inline void pins_start(void)
{
	const gpio_config_t out = {
		.pin_bit_mask = BIT64(CONFIG_DIRECTC_GPIO_TCK) | BIT64(CONFIG_DIRECTC_GPIO_TMS) |
				BIT64(CONFIG_DIRECTC_GPIO_TDI) | BIT64(CONFIG_DIRECTC_GPIO_TRST),
		.mode = GPIO_MODE_OUTPUT,
	};
	const gpio_config_t in = {
		.pin_bit_mask = BIT64(CONFIG_DIRECTC_GPIO_TDO),
		.mode = GPIO_MODE_INPUT,
		/* An unconnected TDO then reads as a constant, not as noise. */
		.pull_up_en = GPIO_PULLUP_ENABLE,
	};
	/* Levels first, so that enabling the outputs makes no edge on TCK.
	 * TRSTB is driven high, not pulled up: boards may pull it down. */
	gpio_set_level(CONFIG_DIRECTC_GPIO_TCK, 1);
	gpio_set_level(CONFIG_DIRECTC_GPIO_TMS, 1);
	gpio_set_level(CONFIG_DIRECTC_GPIO_TDI, 1);
	gpio_set_level(CONFIG_DIRECTC_GPIO_TRST, 1);
	gpio_config(&out);
	gpio_config(&in);
}

/* Release the bus, so another programmer on the board can use it. */
static inline void pins_stop(void)
{
	const gpio_config_t off = {
		.pin_bit_mask = BIT64(CONFIG_DIRECTC_GPIO_TCK) | BIT64(CONFIG_DIRECTC_GPIO_TMS) |
				BIT64(CONFIG_DIRECTC_GPIO_TDI) | BIT64(CONFIG_DIRECTC_GPIO_TRST) |
				BIT64(CONFIG_DIRECTC_GPIO_TDO),
		.mode = GPIO_MODE_INPUT,
	};
	gpio_config(&off);
}

static inline void pin_trst(bool level) { gpio_ll_set_level(&GPIO, CONFIG_DIRECTC_GPIO_TRST, level); }
static inline void pin_tck(bool level) { gpio_ll_set_level(&GPIO, CONFIG_DIRECTC_GPIO_TCK, level); }
static inline void pin_tms(bool level) { gpio_ll_set_level(&GPIO, CONFIG_DIRECTC_GPIO_TMS, level); }
static inline void pin_tdi(bool level) { gpio_ll_set_level(&GPIO, CONFIG_DIRECTC_GPIO_TDI, level); }
static inline bool pin_tdo(void) { return gpio_ll_get_level(&GPIO, CONFIG_DIRECTC_GPIO_TDO); }

static inline void half_period(void)
{
	const uint32_t start = esp_cpu_get_cycle_count();
	while (esp_cpu_get_cycle_count() - start < HALF_PERIOD_CYCLES) {
	}
}

/* At least the given time, never less. Long waits let other tasks run, and
 * so does one tick every half second to keep the idle task (watchdog) alive. */
static inline void pins_delay_us(unsigned long us)
{
	static int64_t last_yield;
	const unsigned long tick_us = portTICK_PERIOD_MS * 1000;

	if (us >= tick_us) {
		vTaskDelay(us / tick_us + 1);
		last_yield = esp_timer_get_time();
		return;
	}
	esp_rom_delay_us(us);
	if (esp_timer_get_time() - last_yield > 500000) {
		vTaskDelay(1);
		last_yield = esp_timer_get_time();
	}
}

#endif /* DP_PINS_H */
