/* SPDX-License-Identifier: MIT
 * Debug port of an ARM Cortex-M over JTAG, and memory access through it.
 * jtag_open() must have been called. */
#ifndef DAP_H
#define DAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Finds the processor in the chain of an STM32 and powers up its debug port.
 * *idcode: of the first device in the chain, 0 if there is none. */
bool dap_connect(uint32_t *idcode);
/* Switches the debug port off, so that the target can save power again. */
void dap_disconnect(void);

/* After an error, the other calls fail too until dap_clear(). */
bool dap_failed(void);
void dap_clear(void);

uint32_t mem_read32(uint32_t address);
void mem_write32(uint32_t address, uint32_t value);
/* Whole words. */
void mem_read(uint32_t address, uint8_t *data, size_t length);
/* With accesses of unit = 2 or 4 bytes. While the flash is busy with one of
 * them, the target makes the next one wait. */
void mem_write(uint32_t address, const uint8_t *data, size_t length, unsigned unit);

#endif /* DAP_H */
