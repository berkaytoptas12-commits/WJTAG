/*
 * SPDX-License-Identifier: MIT
 *
 * Pin access for swd.c. The tests put their own swd_pins.h first in the
 * include path to connect a simulated target instead.
 */
#ifndef SWD_PINS_H
#define SWD_PINS_H

#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"
#include "esp_cpu.h"
#include "hal/gpio_ll.h"

extern uint32_t swd_half_cycles;

/* SWCLK and SWDIO high, NRST released. The other JTAG lines stay as they are:
 * inputs with weak pull-ups. */
void swd_pins_start(uint32_t khz);
/* All pins become inputs with weak pull-ups. */
void swd_pins_stop(void);
/* Other tasks can run during longer waits, and now and then with 0. */
void swd_delay_us(uint32_t us);
uint32_t swd_time_us(void);

static inline void pin_swclk(bool level) { gpio_ll_set_level(&GPIO, CONFIG_SWD_GPIO_SWCLK, level); }
static inline void pin_swdio(bool level) { gpio_ll_set_level(&GPIO, CONFIG_SWD_GPIO_SWDIO, level); }
static inline bool pin_swdio_in(void) { return gpio_ll_get_level(&GPIO, CONFIG_SWD_GPIO_SWDIO); }
static inline void pin_swdio_drive(bool drive)
{
	if (drive)
		gpio_ll_output_enable(&GPIO, CONFIG_SWD_GPIO_SWDIO);
	else
		gpio_ll_output_disable(&GPIO, CONFIG_SWD_GPIO_SWDIO);
}
/* Open drain: the target and its reset button may pull it low too. */
static inline void pin_nrst(bool level) { gpio_ll_set_level(&GPIO, CONFIG_SWD_GPIO_NRESET, level); }

static inline void swd_half_period(void)
{
	const uint32_t start = esp_cpu_get_cycle_count();
	while (esp_cpu_get_cycle_count() - start < swd_half_cycles) {
	}
}

#endif /* SWD_PINS_H */
