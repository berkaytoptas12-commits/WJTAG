/* SPDX-License-Identifier: MIT
 * SWD host and memory access through the AHB-AP. */
#ifndef SWD_H
#define SWD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Connects and powers up the debug port. *dpidr: 0 if nobody answers. */
bool swd_connect(uint32_t *dpidr);
/* Switches the debug port off, so that the target can save power again. */
void swd_disconnect(void);

/* After an error, the other calls fail too until swd_clear(). */
bool swd_failed(void);
void swd_clear(void);

uint32_t mem_read32(uint32_t address);
void mem_write32(uint32_t address, uint32_t value);
/* Whole words. */
void mem_read(uint32_t address, uint8_t *data, size_t length);
/* With accesses of unit = 2 or 4 bytes. While the flash is busy with one of
 * them, the target makes the next one wait. */
void mem_write(uint32_t address, const uint8_t *data, size_t length, unsigned unit);

#endif /* SWD_H */
