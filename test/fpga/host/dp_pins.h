/* Host/emulator replacement for port/dp_pins.h: drives the simulated FPGA. */
#ifndef DP_PINS_H
#define DP_PINS_H
#include <stdbool.h>
#include "tap_sim.h"
static inline void pins_start(void) { sim_pins(1, 1, 1, 1); }
static inline void pins_stop(void) {}
static inline void pin_trst(bool l) { sim_pins(-1, -1, -1, l); }
static inline void pin_tck(bool l) { sim_pins(l, -1, -1, -1); }
static inline void pin_tms(bool l) { sim_pins(-1, l, -1, -1); }
static inline void pin_tdi(bool l) { sim_pins(-1, -1, l, -1); }
static inline bool pin_tdo(void) { return sim_tdo(); }
static inline void half_period(void) {}
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
static inline void pins_delay_us(unsigned long us)
{
	static unsigned n;
	if (us >= 1000 || ++n % 2000 == 0)
		vTaskDelay(1);
}
#else
static inline void pins_delay_us(unsigned long us) { (void)us; }
#endif
#endif
