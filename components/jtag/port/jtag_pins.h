/*
 * SPDX-License-Identifier: MIT
 *
 * Pin access for jtag.c. The tests put their own jtag_pins.h first in the
 * include path to connect a simulated chain instead.
 */
#ifndef JTAG_PINS_H
#define JTAG_PINS_H

#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"
#include "esp_cpu.h"
#include "hal/gpio_ll.h"

extern uint32_t pins_half_cycles;

/* All outputs high, TDO input. With spi, also prepares the SPI controller. */
void pins_start(bool spi);
/* All pins become inputs with weak pull-ups, so another programmer can use the
 * bus. */
void pins_stop(void);
void pins_set_khz(uint32_t khz);
void pins_delay_us(uint32_t us);

/* False if the controller cannot do this speed. TCK stays with the GPIOs. */
bool pins_spi_set_khz(uint32_t khz);
/* Hands TCK and TDI to the SPI controller, or back. Both idle high. */
void pins_route_spi(bool spi);
/* Up to 64 bytes, least significant bit first. */
void pins_spi_transfer(const uint8_t *out, uint8_t *in, uint32_t bytes);

static inline void pin_trst(bool level) { gpio_ll_set_level(&GPIO, CONFIG_JTAG_GPIO_TRST, level); }
static inline void pin_tck(bool level) { gpio_ll_set_level(&GPIO, CONFIG_JTAG_GPIO_TCK, level); }
static inline void pin_tms(bool level) { gpio_ll_set_level(&GPIO, CONFIG_JTAG_GPIO_TMS, level); }
static inline void pin_tdi(bool level) { gpio_ll_set_level(&GPIO, CONFIG_JTAG_GPIO_TDI, level); }
static inline bool pin_tdo(void) { return gpio_ll_get_level(&GPIO, CONFIG_JTAG_GPIO_TDO); }

static inline void pins_half_period(void)
{
	const uint32_t start = esp_cpu_get_cycle_count();
	while (esp_cpu_get_cycle_count() - start < pins_half_cycles) {
	}
}

#endif /* JTAG_PINS_H */
