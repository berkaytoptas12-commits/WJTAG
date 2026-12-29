/*
 * SPDX-License-Identifier: MIT
 *
 * What stm32.c needs besides the JTAG port. The tests put their own
 * stm32_port.h first in the include path.
 */
#ifndef STM32_PORT_H
#define STM32_PORT_H

#include <stdbool.h>
#include <stdint.h>

/* Open drain: the target and its reset button may pull NRST low too. */
void port_start(void);
void port_nrst(bool level);
void port_stop(void);
uint32_t port_time_us(void);

#endif /* STM32_PORT_H */
