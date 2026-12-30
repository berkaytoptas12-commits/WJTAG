/*
 * SPDX-License-Identifier: MIT
 *
 * Writes the SPI flash that a Xilinx FPGA starts from, through the FPGA: a
 * "bridge" design (main/web/bridges) connects the flash to the JTAG port.
 */
#ifndef XFLASH_H
#define XFLASH_H

#include <stdint.h>
#include "player.h"

typedef enum {
	XFLASH_PROGRAM, /* Erases, writes, compares and starts the FPGA from the flash. */
	XFLASH_VERIFY,  /* Compares and starts the FPGA from the flash. */
} xflash_action_t;

typedef enum {
	XFLASH_OK = 0,
	XFLASH_BAD_FILE,
	XFLASH_BRIDGE,    /* The bridge did not load. detail: step, as for a .bit file. */
	XFLASH_NOT_FOUND, /* No flash behind the bridge. detail: what it answered. */
	XFLASH_TOO_LARGE, /* detail: size of the flash. */
	XFLASH_PROTECTED, /* detail: status register. */
	XFLASH_TIMEOUT,   /* detail: address. */
	XFLASH_MISMATCH,  /* detail: address. */
	XFLASH_CANCELLED,
	XFLASH_NO_START,  /* All is written, but the FPGA does not start from it. */
} xflash_error_t;

typedef struct {
	xflash_error_t error;
	uint32_t detail;
} xflash_result_t;

/* program: checked with player_check(), of the kind PLAYER_XFLASH.
 * jtag_open() must have been called. */
xflash_result_t xflash_run(xflash_action_t action, const uint8_t *program, const player_callbacks_t *cb);

/* Short text for a result, in Turkish. */
const char *xflash_error_text(const xflash_result_t *result);

#endif /* XFLASH_H */
