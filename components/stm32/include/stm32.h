/*
 * SPDX-License-Identifier: MIT
 *
 * Programs the internal flash of STM32 microcontrollers over JTAG: F1, F2,
 * F3, F4, F7, G4 and L4. (F0, G0, L0 and C0 have no JTAG.) Never touches the
 * option bytes, so protection can neither be set nor removed here.
 */
#ifndef STM32_H
#define STM32_H

#include <stdint.h>
#include "jtag.h"

typedef enum {
	STM32_IDENTIFY, /* Reads only. Does not stop the program if it can. */
	STM32_PROGRAM,  /* Erases the pages in use and writes. */
	STM32_VERIFY,
	STM32_ERASE,    /* All of the flash. */
} stm32_action_t;

typedef enum {
	STM32_OK = 0,
	STM32_NOT_FOUND,   /* No STM32 in the JTAG chain. */
	STM32_UNSUPPORTED, /* detail: DBGMCU_IDCODE or CPUID. */
	STM32_NO_HALT,
	STM32_LINK,        /* JTAG errors after a good start. */
	STM32_PROTECTED,   /* Readout protection. */
	STM32_BAD_FILE,
	STM32_RANGE,       /* detail: first address outside the flash. */
	STM32_WRITE_PROTECTED, /* detail: address. */
	STM32_ERASE_FAILED,    /* detail: address. */
	STM32_WRITE_FAILED,    /* detail: address. */
	STM32_MISMATCH,        /* detail: address. */
} stm32_error_t;

typedef struct {
	stm32_error_t error;
	uint32_t detail;
	uint32_t idcode; /* DBGMCU_IDCODE, 0 if unknown. */
	char chip[48];   /* "STM32F411, 512 KB", or empty. */
} stm32_result_t;

typedef struct {
	/* Called from the task that runs the action. */
	void (*log)(void *ctx, const char *text);
	void (*progress)(void *ctx, int percent);
	/* The speed that is really used. */
	void (*speed)(void *ctx, jtag_speed_t speed);
	void *ctx;
} stm32_callbacks_t;

/* The first bytes of a segment table; see docs/program-format.md. */
typedef struct {
	uint32_t address, length; /* Multiples of 8, ascending, no overlap. */
	uint32_t offset;          /* In data. */
} stm32_segment_t;

typedef struct {
	const stm32_segment_t *segments;
	uint32_t count;
	const uint8_t *data;
	uint32_t data_length;
} stm32_image_t;

/* Opens and closes the JTAG port itself. image: for PROGRAM and VERIFY. The
 * target is reset and runs afterwards, except after an undisturbed IDENTIFY. */
stm32_result_t stm32_run(stm32_action_t action, const stm32_image_t *image, jtag_speed_t speed,
			 const stm32_callbacks_t *cb);

/* Short text for a result, in Turkish. */
const char *stm32_error_text(const stm32_result_t *result);

#endif /* STM32_H */
