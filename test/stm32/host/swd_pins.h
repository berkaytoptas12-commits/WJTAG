/* Replacement for components/stm32/port/swd_pins.h: drives the simulated STM32. */
#ifndef SWD_PINS_H
#define SWD_PINS_H
#include <stdbool.h>
#include <stdint.h>
#include "stm32_sim.h"

static inline void swd_pins_start(uint32_t khz) { sim_swd_nrst(true); sim_swd_clock(true); sim_swd_level(true); sim_swd_drive(true); }
static inline void swd_pins_stop(void) { sim_swd_drive(false); sim_swd_nrst(true); }
static inline void pin_swclk(bool l) { sim_swd_clock(l); }
static inline void pin_swdio(bool l) { sim_swd_level(l); }
static inline bool pin_swdio_in(void) { return sim_swd_read(); }
static inline void pin_swdio_drive(bool d) { sim_swd_drive(d); }
static inline void pin_nrst(bool l) { sim_swd_nrst(l); }
static inline void swd_half_period(void) {}
static inline uint32_t swd_time_us(void) { return sim_swd_time_us(); }
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
static inline void swd_delay_us(uint32_t us)
{
	static unsigned n;
	sim_swd_wait_us(us);
	if (us >= 10000 || ++n % 100 == 0)
		vTaskDelay(1);
}
#else
static inline void swd_delay_us(uint32_t us) { sim_swd_wait_us(us); }
#endif
#endif
