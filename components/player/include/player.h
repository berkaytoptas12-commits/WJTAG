/*
 * SPDX-License-Identifier: MIT
 *
 * Plays JTAG programs that the web page compiles from SVF and STAPL files.
 *
 * A program starts with this header (little endian). The rest is described in
 * docs/program-format.md. Programs come over the network, so everything in
 * them is checked before use.
 */
#ifndef PLAYER_H
#define PLAYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PLAYER_MAGIC    0x47544A57u /* "WJTG" */
#define PLAYER_VERSION  1
#define PLAYER_MAX_ACTIONS 32

typedef enum {
	PLAYER_STAPL = 1, /* Byte code for the virtual machine in vm.c. */
	PLAYER_SVF = 2,   /* A list of operations; can be streamed. */
	PLAYER_FIRMWARE = 3, /* For components/stm32. Not for player_run(). */
	PLAYER_XFLASH = 4,   /* For components/xflash. player_run() loads the bridge. */
} player_kind_t;

typedef struct {
	uint32_t magic;
	uint8_t version;
	uint8_t kind;
	uint16_t action_count; /* STAPL */
	uint32_t size;         /* Of the whole program, 0: streamed. */
	uint32_t crc;          /* CRC-32 of everything behind this field. */
	uint32_t code, code_len;
	uint32_t data, data_len;       /* STAPL: constant bits. */
	uint32_t info, info_len;       /* JSON for the web page. */
	uint32_t actions;              /* STAPL: uint32_t code offsets. */
	uint32_t ram_bits;             /* STAPL: Boolean variables. XFLASH: 1 if the
	                                * design reads the flash with four lines. */
	uint32_t int_vars;             /* STAPL: integer variables. */
	uint32_t scan_bytes;           /* SVF: longest scan segment. */
} player_header_t;

_Static_assert(sizeof(player_header_t) == 56, "player_header_t layout");

typedef struct {
	/* All called from the task that runs the program. */
	void (*log)(void *ctx, const char *text);
	void (*progress)(void *ctx, int percent);
	/* Streamed programs: exactly len bytes, false on timeout or end. */
	bool (*read)(void *ctx, void *buf, size_t len);
	/* Polled now and then; true stops the program. */
	bool (*cancelled)(void *ctx);
	void *ctx;
} player_callbacks_t;

typedef enum {
	PLAYER_OK = 0,
	PLAYER_BAD_PROGRAM,  /* Damaged or from an incompatible version. */
	PLAYER_NO_MEMORY,
	PLAYER_MISMATCH,     /* SVF: TDO is not as expected. detail: line. */
	PLAYER_EXIT_CODE,    /* STAPL: EXIT with a code. detail: the code. */
	PLAYER_CANCELLED,
	PLAYER_STREAM_LOST,
	PLAYER_RUNTIME,      /* STAPL: index out of range, division by 0, ... */
} player_error_t;

typedef struct {
	player_error_t error;
	int32_t detail;
} player_result_t;

/* Checks the header, the section bounds and the CRC of a stored program. */
bool player_check(const uint8_t *program, size_t available, size_t *size);

/* Runs a stored program. jtag_open() must have been called. */
player_result_t player_run(const uint8_t *program, uint32_t action, const player_callbacks_t *cb);

/* Runs an SVF program that arrives through cb->read, header included. */
player_result_t player_run_stream(const player_callbacks_t *cb);

/* Short text for a result, in Turkish. */
const char *player_error_text(const player_result_t *result);

#endif /* PLAYER_H */
