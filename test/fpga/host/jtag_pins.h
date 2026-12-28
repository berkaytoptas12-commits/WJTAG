/* Host/emulator replacement for components/jtag/port/jtag_pins.h: drives the
 * simulated FPGA, also through a model of the SPI controller. */
#ifndef JTAG_PINS_H
#define JTAG_PINS_H
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include "tap_sim.h"

extern bool sim_spi_owns_pins;      /* TCK and TDI follow the SPI controller. */
extern uint32_t sim_spi_khz, sim_spi_max_khz; /* Faster than max: wrong data. */
extern uint64_t sim_spi_bits;
extern uint32_t sim_total_us;

static inline void pins_start(bool spi) { sim_spi_owns_pins = false; sim_pins(1, 1, 1, 1); }
static inline void pins_stop(void) { if (sim_spi_owns_pins) abort(); }
static inline void pins_set_khz(uint32_t khz) { if (khz == 0) abort(); }
static inline bool pins_spi_set_khz(uint32_t khz) { if (sim_spi_owns_pins) abort(); sim_spi_khz = khz; return true; }
static inline void pins_route_spi(bool spi) { sim_spi_owns_pins = spi; }
static inline void pin_trst(bool l) { sim_pins(-1, -1, -1, l); }
static inline void pin_tms(bool l) { sim_pins(-1, l, -1, -1); }
/* A GPIO write must not be lost because the controller has the pin. */
static inline void pin_tck(bool l) { if (sim_spi_owns_pins) abort(); sim_pins(l, -1, -1, -1); }
static inline void pin_tdi(bool l) { if (sim_spi_owns_pins) abort(); sim_pins(-1, -1, l, -1); }
static inline bool pin_tdo(void) { return sim_tdo(); }
static inline void pins_half_period(void) {}

/* Mode 3, least significant bit first. */
static inline void pins_spi_transfer(const uint8_t *out, uint8_t *in, uint32_t bytes)
{
	if (!sim_spi_owns_pins || bytes == 0 || bytes > 64)
		abort();
	for (uint32_t i = 0; i < bytes; i++) {
		uint8_t rx = 0;
		for (int b = 0; b < 8; b++) {
			sim_pins(0, -1, out[i] >> b & 1, -1);
			rx |= sim_tdo() << b;
			sim_pins(1, -1, -1, -1);
		}
		in[i] = rx;
	}
	if (sim_spi_khz > sim_spi_max_khz)
		in[bytes / 2] ^= 0x10;
	sim_spi_bits += bytes * 8;
}

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
static inline void pins_delay_us(uint32_t us)
{
	static unsigned n;
	sim_total_us += us;
	if (us >= 1000 || ++n % 2000 == 0)
		vTaskDelay(1);
}
#else
static inline void pins_delay_us(uint32_t us) { sim_total_us += us; }
#endif
#endif
