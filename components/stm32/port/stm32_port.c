/*
 * SPDX-License-Identifier: MIT
 */
#include "driver/gpio.h"
#include "esp_timer.h"
#include "stm32_port.h"

static void configure(gpio_mode_t mode)
{
	const gpio_config_t c = {
		.pin_bit_mask = BIT64(CONFIG_STM32_GPIO_NRST),
		.mode = mode,
		.pull_up_en = GPIO_PULLUP_ENABLE,
	};
	gpio_config(&c);
}

void port_start(void)
{
	gpio_set_level(CONFIG_STM32_GPIO_NRST, 1); /* First, so that there is no pulse. */
	configure(GPIO_MODE_INPUT_OUTPUT_OD);
}

void port_nrst(bool level) { gpio_set_level(CONFIG_STM32_GPIO_NRST, level); }
void port_stop(void) { configure(GPIO_MODE_INPUT); }
uint32_t port_time_us(void) { return (uint32_t)esp_timer_get_time(); }
