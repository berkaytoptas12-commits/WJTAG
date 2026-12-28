/*
 * SPDX-License-Identifier: MIT
 *
 * Programs PolarFire devices over JTAG from a Libero .dat file in memory,
 * using Microchip's DirectC.
 */
#ifndef DIRECTC_H
#define DIRECTC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The vendor's zeroize actions are left out on purpose: they destroy keys,
 * and one of them the device. */
typedef enum {
	DIRECTC_IDENTIFY,    /* Reads the IDCODE; needs no image. */
	DIRECTC_DEVICE_INFO,
	DIRECTC_PROGRAM,
	DIRECTC_VERIFY,
	DIRECTC_ERASE,
} directc_action_t;

typedef struct {
	/* All called from the task that runs directc_run(). */
	void (*log)(void *ctx, const char *text);
	void (*progress)(void *ctx, int percent);
	void *ctx;
} directc_callbacks_t;

typedef struct {
	int error;           /* DirectC DPE_* code, 0: success. */
	unsigned detail;     /* Libero-style exit code, 0 if none. */
	uint32_t idcode;     /* Raw IDCODE, 0 if not read. */
} directc_result_t;

/* Checks size, magic and CRC of a .dat file. *size is the length stored in
 * the header. Independent of the vendor globals: safe from any task. */
bool directc_check_image(const uint8_t *image, size_t available, size_t *size);

/* The IDCODE that the image is made for, and the mask to compare it with. */
void directc_image_idcode(const uint8_t *image, uint32_t *idcode, uint32_t *mask);

/* Blocks until done, minutes for a program action. Not reentrant. The caller
 * must have called jtag_open() and validated the image (NULL to identify). */
directc_result_t directc_run(directc_action_t action, const uint8_t *image, size_t size,
			     const directc_callbacks_t *callbacks);

/* Short text for a result, in Turkish. */
const char *directc_error_text(const directc_result_t *result);

#endif /* DIRECTC_H */
