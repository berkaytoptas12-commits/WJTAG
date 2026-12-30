/*
 * SPDX-License-Identifier: MIT
 *
 * SVF operations. The compiler in the web page (main/web/loader.js) has
 * already merged headers and trailers into the scans and split long ones.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"

enum {
	OP_END = 0,
	OP_SCAN = 1,      /* flags, bits, line delta, TDI, [TDO], [MASK] */
	OP_END_STATE = 2, /* 0 DR / 1 IR, state */
	OP_STATE = 3,     /* state */
	OP_RUN = 4,       /* state, end state, cycles, microseconds */
	OP_FREQUENCY = 5, /* kHz, 0: no limit */
	OP_TRST = 6,      /* level */
	OP_PROGRESS = 7,  /* percent */
};

enum {
	SCAN_IR = 1,
	SCAN_TDO = 2,       /* Compare; the expected data follows. */
	SCAN_TDO_SAME = 4,  /* Compare with the same data as last time. */
	SCAN_MASK = 8,      /* A mask follows. */
	SCAN_MASK_SAME = 16,
	SCAN_FIRST = 32,    /* First segment of a scan. */
	SCAN_LAST = 64,     /* Last segment. */
};

#define MAX_SCAN_BYTES 8192u

typedef struct {
	const player_callbacks_t *cb;
	const uint8_t *code;
	size_t left;
	player_error_t error;
} reader_t;

static bool get(reader_t *r, void *buf, size_t len)
{
	if (r->error != PLAYER_OK)
		return false;
	if (r->code == NULL) {
		if (!r->cb->read(r->cb->ctx, buf, len))
			r->error = r->cb->cancelled(r->cb->ctx) ? PLAYER_CANCELLED : PLAYER_STREAM_LOST;
	} else if (len > r->left) {
		r->error = PLAYER_BAD_PROGRAM;
	} else {
		memcpy(buf, r->code, len);
		r->code += len;
		r->left -= len;
	}
	return r->error == PLAYER_OK;
}

static uint8_t get_byte(reader_t *r)
{
	uint8_t b = 0;
	return get(r, &b, 1) ? b : 0;
}

static uint32_t get_number(reader_t *r)
{
	uint32_t value = 0;
	for (int shift = 0; shift < 35; shift += 7) {
		const uint8_t b = get_byte(r);
		value |= (uint32_t)(b & 0x7f) << shift;
		if (!(b & 0x80))
			break;
	}
	return value;
}

static jtag_state_t get_state(reader_t *r, bool stable)
{
	const uint8_t s = get_byte(r);
	if (s >= JTAG_ST_COUNT || (stable && !jtag_is_stable(s))) {
		if (r->error == PLAYER_OK)
			r->error = PLAYER_BAD_PROGRAM;
		return JTAG_ST_RESET;
	}
	return s;
}

static void report(const player_callbacks_t *cb, uint32_t line, const char *name,
		   const uint8_t *data, uint32_t bytes)
{
	char text[96];
	int n = snprintf(text, sizeof(text), "%s ", name);
	/* Most significant byte first, as in the file. */
	const uint32_t shown = bytes > 32 ? 32 : bytes;
	for (uint32_t i = 0; i < shown; i++)
		n += snprintf(text + n, sizeof(text) - n, "%02X", data[shown - 1 - i]);
	cb->log(cb->ctx, text);
	cb->log(cb->ctx, bytes > shown ? "... \n" : "\n");
}

player_result_t svf_run(const uint8_t *code, size_t code_len, uint32_t scan_bytes,
			const player_callbacks_t *cb)
{
	reader_t r = {.cb = cb, .code = code, .left = code_len};
	jtag_state_t end_state[2] = {JTAG_ST_IDLE, JTAG_ST_IDLE};
	uint32_t line = 1, count = 0;
	bool in_scan = false;

	if (scan_bytes == 0 || scan_bytes > MAX_SCAN_BYTES)
		return player_result(PLAYER_BAD_PROGRAM, 0);
	uint8_t *buffer = calloc(4, scan_bytes);
	if (buffer == NULL)
		return player_result(PLAYER_NO_MEMORY, 0);
	uint8_t *tdi = buffer, *tdo = tdi + scan_bytes;
	uint8_t *expected = tdo + scan_bytes, *mask = expected + scan_bytes;
	player_result_t result = player_result(PLAYER_OK, 0);

	jtag_goto(JTAG_ST_IDLE);
	while (r.error == PLAYER_OK) {
		if (++count % 256 == 0) {
			jtag_delay_us(0);
			if (cb->cancelled(cb->ctx)) {
				result = player_result(PLAYER_CANCELLED, line);
				break;
			}
		}
		const uint8_t op = get_byte(&r);
		if (in_scan && op != OP_SCAN && op != OP_PROGRESS)
			break; /* Missing segment. */

		if (op == OP_SCAN) {
			const uint8_t flags = get_byte(&r);
			const uint32_t bits = get_number(&r);
			const uint32_t bytes = (bits + 7) / 8;
			const bool ir = flags & SCAN_IR;
			const bool compare = flags & (SCAN_TDO | SCAN_TDO_SAME);
			line += get_number(&r);
			if (r.error != PLAYER_OK || bits == 0 || bits > scan_bytes * 8 ||
			    in_scan != !(flags & SCAN_FIRST))
				break;
			get(&r, tdi, bytes);
			if (flags & SCAN_TDO)
				get(&r, expected, bytes);
			if (flags & SCAN_MASK)
				get(&r, mask, bytes);
			else if (compare && !(flags & SCAN_MASK_SAME))
				memset(mask, 0xff, bytes);
			if (r.error != PLAYER_OK)
				break;

			if (flags & SCAN_FIRST)
				jtag_scan_begin(ir);
			jtag_scan_shift(tdi, compare ? tdo : NULL, bits, flags & SCAN_LAST);
			in_scan = !(flags & SCAN_LAST);
			if (!in_scan)
				jtag_goto(end_state[ir]);

			bool same = true;
			for (uint32_t i = 0; compare && i < bytes; i++) {
				uint8_t used = mask[i];
				if (i == bytes - 1 && bits % 8)
					used &= (1u << (bits % 8)) - 1;
				same &= ((tdo[i] ^ expected[i]) & used) == 0;
			}
			if (!same) {
				char text[64];
				snprintf(text, sizeof(text), "Satır %u: %s farklı\n", (unsigned)line, ir ? "SIR" : "SDR");
				cb->log(cb->ctx, text);
				report(cb, line, "beklenen", expected, bytes);
				report(cb, line, "maske   ", mask, bytes);
				report(cb, line, "okunan  ", tdo, bytes);
				result = player_result(PLAYER_MISMATCH, line);
				break;
			}
		} else if (op == OP_END_STATE) {
			const uint8_t which = get_byte(&r);
			end_state[which & 1] = get_state(&r, true);
		} else if (op == OP_STATE) {
			const jtag_state_t s = get_state(&r, false);
			if (r.error == PLAYER_OK)
				jtag_goto(s);
		} else if (op == OP_RUN) {
			const jtag_state_t run = get_state(&r, true), end = get_state(&r, true);
			const uint32_t cycles = get_number(&r), us = get_number(&r);
			if (r.error == PLAYER_OK) {
				jtag_goto(run);
				jtag_clocks(cycles);
				jtag_delay_us(us);
				jtag_goto(end);
			}
		} else if (op == OP_FREQUENCY) {
			player_limit_khz(cb, get_number(&r));
		} else if (op == OP_TRST) {
			jtag_trst(get_byte(&r) != 0);
		} else if (op == OP_PROGRESS) {
			cb->progress(cb->ctx, get_byte(&r));
		} else if (op == OP_END && r.error == PLAYER_OK) {
			free(buffer);
			return player_result(PLAYER_OK, 0);
		} else {
			break;
		}
	}

	/* Leave the devices in a defined state, whatever happened. */
	jtag_trst(true);
	jtag_goto(JTAG_ST_RESET);
	free(buffer);
	if (result.error != PLAYER_OK)
		return result;
	return player_result(r.error != PLAYER_OK ? r.error : PLAYER_BAD_PROGRAM, line);
}
