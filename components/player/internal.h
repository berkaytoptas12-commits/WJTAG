/* SPDX-License-Identifier: MIT */
#ifndef PLAYER_INTERNAL_H
#define PLAYER_INTERNAL_H

#include "jtag.h"
#include "player.h"

player_result_t vm_run(const uint8_t *program, uint32_t action, const player_callbacks_t *cb);
/* code NULL: read everything through cb->read. */
player_result_t svf_run(const uint8_t *code, size_t code_len, uint32_t scan_bytes,
			const player_callbacks_t *cb);

static inline player_result_t player_result(player_error_t error, int32_t detail)
{
	return (player_result_t){.error = error, .detail = detail};
}

/* FREQUENCY of a file. Tells the user why the chosen speed is not reached. */
void player_limit_khz(const player_callbacks_t *cb, uint32_t khz);

/* Bits are numbered from bit 0 of byte 0. */
static inline bool bit_get(const uint8_t *data, uint32_t bit)
{
	return data[bit / 8] >> (bit % 8) & 1;
}

static inline void bit_set(uint8_t *data, uint32_t bit, bool value)
{
	if (value)
		data[bit / 8] |= 1u << (bit % 8);
	else
		data[bit / 8] &= ~(1u << (bit % 8));
}

#endif
