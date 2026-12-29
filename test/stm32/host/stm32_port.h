/* Replacement for components/stm32/port/stm32_port.h: the simulated STM32. */
#ifndef STM32_PORT_H
#define STM32_PORT_H
#include "stm32_sim.h"
static inline void port_start(void) { stm32_sim_nrst(true); }
static inline void port_nrst(bool level) { stm32_sim_nrst(level); }
static inline void port_stop(void) { stm32_sim_nrst(true); }
static inline uint32_t port_time_us(void) { return stm32_sim_time_us(); }
#endif
