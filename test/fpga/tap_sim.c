/* SPDX-License-Identifier: MIT */
#include <string.h>
#include "tap_sim.h"

enum { TLR, RTI, SEL_DR, CAP_DR, SH_DR, EX1_DR, PA_DR, EX2_DR, UP_DR,
       SEL_IR, CAP_IR, SH_IR, EX1_IR, PA_IR, EX2_IR, UP_IR };
static const uint8_t next_state[16][2] = {
	[TLR] = {RTI, TLR}, [RTI] = {RTI, SEL_DR},
	[SEL_DR] = {CAP_DR, SEL_IR}, [CAP_DR] = {SH_DR, EX1_DR}, [SH_DR] = {SH_DR, EX1_DR},
	[EX1_DR] = {PA_DR, UP_DR}, [PA_DR] = {PA_DR, EX2_DR}, [EX2_DR] = {SH_DR, UP_DR},
	[UP_DR] = {RTI, SEL_DR},
	[SEL_IR] = {CAP_IR, TLR}, [CAP_IR] = {SH_IR, EX1_IR}, [SH_IR] = {SH_IR, EX1_IR},
	[EX1_IR] = {PA_IR, UP_IR}, [PA_IR] = {PA_IR, EX2_IR}, [EX2_IR] = {SH_IR, UP_IR},
	[UP_IR] = {RTI, SEL_DR},
};

bool sim_spi_owns_pins;
uint32_t sim_spi_khz, sim_spi_max_khz = 40000, sim_total_us;
uint64_t sim_spi_bits;

static sim_config_t cfg;
static sim_stats_t st;
static int pin[4] = {1, 1, 1, 1}; /* TCK TMS TDI TRST */
static int state;
static uint8_t ir, ir_shift;
static uint8_t dr[17];
static unsigned dr_len;
static bool tdo, was_busy;
static unsigned busy_left;

uint64_t sim_hash(uint64_t h, const uint8_t *data, size_t len)
{
	while (len--)
		h = (h ^ *data++) * 0x100000001b3ull;
	return h;
}

void sim_reset(const sim_config_t *config)
{
	cfg = *config;
	memset(&st, 0, sizeof(st));
	st.trace = st.data_hash = SIM_HASH_INIT;
	memset(dr, 0, sizeof(dr));
	dr_len = 0;
	pin[0] = pin[1] = pin[2] = pin[3] = 1;
	state = SH_DR; /* Unknown state after power-up: the driver must reset it. */
	ir = 0xff;
	busy_left = 0;
	tdo = true;
}

const sim_stats_t *sim_stats(void)
{
	st.in_reset = state == TLR;
	return &st;
}

static unsigned busy_bit(void)
{
	switch (ir) {
	case 0xee: case 0xe7: case 0xe1: case 0xb8: case 0xa6: case 0xa3:
	case 0xa2: case 0xf0: case 0xa8: case 0xeb: case 0xec: return 127;
	case 0xf2: return 128;
	case 0x0b: case 0x0c: return 31;
	case 0xd8: return 63;
	case 0xbc: return 15;
	default: return 7;
	}
}

static void capture_dr(void)
{
	memset(dr, 0, sizeof(dr));
	was_busy = false;
	if (ir == 0x0f) { /* IDCODE */
		for (int i = 0; i < 4; i++)
			dr[i] = cfg.idcode >> (8 * i);
		dr_len = 32;
		return;
	}
	const unsigned bit = busy_bit();
	dr_len = bit + 1;
	if (busy_left > 0) {
		busy_left--;
		was_busy = true;
		dr[bit / 8] |= 1u << (bit % 8);
	} else if (ir == 0xee && cfg.fail_at_frame >= 0 && st.frames >= (uint32_t)cfg.fail_at_frame) {
		dr[0] |= 0x08; /* Data error; details in FRAME_STATUS. */
	} else if (ir == 0xd8) {
		dr[0] |= 0x04;
		dr[1] = 1;     /* Corrupted or noisy bitstream. */
	}
}

/* A command runs when the TAP goes from Update-DR to Run-Test/Idle. The driver
 * polls through Update-DR to Select-DR instead, which only reads the status. */
static void execute(void)
{
	if (was_busy)
		return; /* The controller ignores data while it is busy. */
	switch (ir) {
	case 0xee:
		if (!st.enabled)
			return;
		st.frames++;
		st.data_hash = sim_hash(st.data_hash, dr, 16);
		busy_left = cfg.busy_polls;
		break;
	case 0xae:
		st.mode = dr[0];
		break;
	case 0x0b:
		st.enabled = true;
		break;
	case 0xe6:
		st.zeroized = true;
		break;
	}
}

static void rising_edge(void)
{
	const int tms = pin[1], tdi = pin[2];
	/* TDI only matters while shifting. */
	const bool shifting = state == SH_DR || state == SH_IR;
	const uint8_t sample = tms | (shifting ? tdi : 0) << 1 | sim_tdo() << 2 | state << 3;
	st.clocks++;
	st.trace = sim_hash(st.trace, &sample, 1);
	if (state == SH_IR) {
		ir_shift = ir_shift >> 1 | tdi << 7;
	} else if (state == SH_DR && dr_len > 0) {
		for (unsigned i = 0; i < 16; i++)
			dr[i] = dr[i] >> 1 | dr[i + 1] << 7;
		dr[16] >>= 1;
		const unsigned top = dr_len - 1;
		dr[top / 8] = (dr[top / 8] & ~(1u << (top % 8))) | tdi << (top % 8);
	}
	const int previous = state;
	state = next_state[state][tms];
	if (state == TLR)
		ir = 0x0f;
	else if (state == CAP_IR)
		ir_shift = 0x81; /* Bit 7: the fabric is programmed. */
	else if (state == CAP_DR)
		capture_dr();
	else if (state == RTI && previous == UP_DR)
		execute();
	else if (state == UP_IR) {
		ir = ir_shift;
		if (ir == 0x0c)
			st.enabled = false;
	}
}

void sim_pins(int tck, int tms, int tdi, int trst)
{
	if (tms >= 0) pin[1] = !!tms;
	if (tdi >= 0) pin[2] = !!tdi;
	if (trst >= 0) pin[3] = !!trst;
	if (!pin[3]) {
		state = TLR;
		ir = 0x0f;
	}
	if (tck >= 0 && !!tck != pin[0]) {
		pin[0] = !!tck;
		if (pin[0])
			rising_edge();
		else
			tdo = state == SH_IR ? ir_shift & 1 : state == SH_DR ? dr[0] & 1 : true;
	}
}

bool sim_tdo(void) { return cfg.connected ? tdo : true; }
