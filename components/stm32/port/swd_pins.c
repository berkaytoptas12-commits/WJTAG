/*
 * SPDX-License-Identifier: MIT
 */
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "swd_pins.h"

uint32_t swd_half_cycles = 60;

static void configure(int pin, gpio_mode_t mode)
{
	const gpio_config_t c = {
		.pin_bit_mask = BIT64(pin),
		.mode = mode,
		.pull_up_en = GPIO_PULLUP_ENABLE,
	};
	gpio_config(&c);
}

void swd_pins_start(uint32_t khz)
{
	swd_half_cycles = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ * 1000u / 2u / (khz > 0 ? khz : 1);
	/* Levels first, so that enabling the outputs makes no edge. */
	pin_swclk(1);
	pin_swdio(1);
	pin_nrst(1);
	/* Slow edges ring less. */
	gpio_set_drive_capability(CONFIG_SWD_GPIO_SWCLK, GPIO_DRIVE_CAP_0);
	gpio_set_drive_capability(CONFIG_SWD_GPIO_SWDIO, GPIO_DRIVE_CAP_0);
	configure(CONFIG_SWD_GPIO_SWCLK, GPIO_MODE_OUTPUT);
	configure(CONFIG_SWD_GPIO_SWDIO, GPIO_MODE_INPUT_OUTPUT);
	configure(CONFIG_SWD_GPIO_NRESET, GPIO_MODE_INPUT_OUTPUT_OD);
}

void swd_pins_stop(void)
{
	configure(CONFIG_SWD_GPIO_SWCLK, GPIO_MODE_INPUT);
	configure(CONFIG_SWD_GPIO_SWDIO, GPIO_MODE_INPUT);
	configure(CONFIG_SWD_GPIO_NRESET, GPIO_MODE_INPUT);
}

uint32_t swd_time_us(void)
{
	return (uint32_t)esp_timer_get_time();
}

void swd_delay_us(uint32_t us)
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
