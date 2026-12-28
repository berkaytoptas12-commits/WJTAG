/* SPDX-License-Identifier: MIT
 * Simulated PolarFire JTAG port, driven pin by pin. */
#ifndef TAP_SIM_H
#define TAP_SIM_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
	bool connected;          /* false: TDO stays high, like an open wire. */
	uint32_t idcode;
	unsigned busy_polls;     /* Answers "busy" this many times per command. */
	long fail_at_frame;      /* Reports a data error at this frame, -1: never. */
} sim_config_t;

typedef struct {
	uint64_t clocks;
	uint64_t trace;          /* Hash of TMS, TDI, TDO and state at every clock. */
	uint32_t frames;         /* Accepted 128-bit data frames. */
	uint64_t data_hash;      /* Hash of these frames. */
	int mode;                /* Last FRAME_INIT mode: 1 program, 2 verify. */
	bool enabled;            /* In programming mode (ISC_ENABLE..ISC_DISABLE). */
	bool zeroized;           /* Must never happen. */
	bool in_reset;           /* TAP is in Test-Logic-Reset. */
} sim_stats_t;

void sim_reset(const sim_config_t *config);
void sim_pins(int tck, int tms, int tdi, int trst); /* -1: unchanged */
bool sim_tdo(void);
const sim_stats_t *sim_stats(void);
uint64_t sim_hash(uint64_t hash, const uint8_t *data, size_t len);
#define SIM_HASH_INIT 0xcbf29ce484222325ull
#endif
