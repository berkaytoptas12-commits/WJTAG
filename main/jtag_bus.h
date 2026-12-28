/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * The CMSIS-DAP server and the PolarFire programmer drive the same pins.
 * Whoever wants to use them must own the bus.
 */
#ifndef JTAG_BUS_H
#define JTAG_BUS_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>

// False if someone else owns the bus. Does not wait.
bool jtag_bus_acquire(void);
void jtag_bus_release(void);

// While set, the device must not restart. Owner only.
void jtag_bus_set_critical(bool critical);
bool jtag_bus_critical(void);

#ifdef __cplusplus
}
#endif

#endif // JTAG_BUS_H
