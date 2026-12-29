/*
 * SPDX-License-Identifier: MIT
 */
#include <string.h>
#include <jtag_pins.h> /* Angle brackets: the tests replace this header. */
#include "jtag.h"

#define GPIO_KHZ     2000u /* Safe speed for bits that do not go through SPI. */
#define GPIO_MAX_KHZ 5000u
#define SPI_MIN_KHZ  1000u
#define SPI_CHUNK    64u   /* Bytes per transfer without DMA. */
#define SPI_MIN      4u    /* Shorter ones are faster with GPIO. */

static jtag_state_t state;
static bool use_spi;
static bool routed_to_spi;
static uint32_t spi_khz;

/* --- Pins ---------------------------------------------------------------- */

static inline void route(bool spi)
{
	if (routed_to_spi != spi) {
		pins_route_spi(spi);
		routed_to_spi = spi;
	}
}

/* TCK idles high. The device samples TMS/TDI on the rising edge and changes
 * TDO on the falling edge; TDO is read at the end of the low phase. SPI mode 3
 * does the same. */
static inline bool clock_bit(void)
{
	pin_tck(0);
	pins_half_period();
	const bool tdo = pin_tdo();
	pin_tck(1);
	pins_half_period();
	return tdo;
}

void jtag_raw_tms(bool tms)
{
	route(false);
	pin_tms(tms);
	clock_bit();
}

void jtag_raw_shift(const uint8_t *tdi, uint32_t first_bit, uint8_t *tdo, uint32_t bits, bool last_tms)
{
	uint32_t pos = 0;

	if (bits == 0)
		return;
	if (tdo != NULL)
		memset(tdo, 0, (bits + 7) / 8);
	pin_tms(0);

	/* Whole bytes, but never the last bit: it may need TMS high. */
	while (use_spi && (bits - 1 - pos) / 8 >= SPI_MIN) {
		uint8_t out[SPI_CHUNK], in[SPI_CHUNK];
		uint32_t bytes = (bits - 1 - pos) / 8;
		if (bytes > SPI_CHUNK)
			bytes = SPI_CHUNK;
		if (tdi == NULL) {
			memset(out, 0, bytes);
		} else {
			const uint8_t *src = tdi + (first_bit + pos) / 8;
			const unsigned shift = (first_bit + pos) % 8;
			if (shift == 0)
				memcpy(out, src, bytes);
			else
				for (uint32_t i = 0; i < bytes; i++)
					out[i] = src[i] >> shift | src[i + 1] << (8 - shift);
		}
		route(true);
		pins_spi_transfer(out, in, bytes);
		if (tdo != NULL)
			memcpy(tdo + pos / 8, in, bytes);
		pos += bytes * 8;
	}

	route(false);
	for (; pos < bits; pos++) {
		const uint32_t bit = first_bit + pos;
		if (last_tms && pos == bits - 1)
			pin_tms(1);
		pin_tdi(tdi != NULL && (tdi[bit / 8] >> (bit % 8) & 1));
		if (clock_bit() && tdo != NULL)
			tdo[pos / 8] |= 1u << (pos % 8);
	}
}

/* --- TAP state ----------------------------------------------------------- */

static const uint8_t next_state[JTAG_ST_COUNT][2] = {
	[JTAG_ST_RESET]     = {JTAG_ST_IDLE, JTAG_ST_RESET},
	[JTAG_ST_IDLE]      = {JTAG_ST_IDLE, JTAG_ST_DRSELECT},
	[JTAG_ST_DRSELECT]  = {JTAG_ST_DRCAPTURE, JTAG_ST_IRSELECT},
	[JTAG_ST_DRCAPTURE] = {JTAG_ST_DRSHIFT, JTAG_ST_DREXIT1},
	[JTAG_ST_DRSHIFT]   = {JTAG_ST_DRSHIFT, JTAG_ST_DREXIT1},
	[JTAG_ST_DREXIT1]   = {JTAG_ST_DRPAUSE, JTAG_ST_DRUPDATE},
	[JTAG_ST_DRPAUSE]   = {JTAG_ST_DRPAUSE, JTAG_ST_DREXIT2},
	[JTAG_ST_DREXIT2]   = {JTAG_ST_DRSHIFT, JTAG_ST_DRUPDATE},
	[JTAG_ST_DRUPDATE]  = {JTAG_ST_IDLE, JTAG_ST_DRSELECT},
	[JTAG_ST_IRSELECT]  = {JTAG_ST_IRCAPTURE, JTAG_ST_RESET},
	[JTAG_ST_IRCAPTURE] = {JTAG_ST_IRSHIFT, JTAG_ST_IREXIT1},
	[JTAG_ST_IRSHIFT]   = {JTAG_ST_IRSHIFT, JTAG_ST_IREXIT1},
	[JTAG_ST_IREXIT1]   = {JTAG_ST_IRPAUSE, JTAG_ST_IRUPDATE},
	[JTAG_ST_IRPAUSE]   = {JTAG_ST_IRPAUSE, JTAG_ST_IREXIT2},
	[JTAG_ST_IREXIT2]   = {JTAG_ST_IRSHIFT, JTAG_ST_IRUPDATE},
	[JTAG_ST_IRUPDATE]  = {JTAG_ST_IDLE, JTAG_ST_DRSELECT},
};

/* For each target, the TMS level that starts the shortest path from each
 * state. Computed once. */
static uint16_t first_tms[JTAG_ST_COUNT];
static bool paths_ready;

static void find_paths(void)
{
	for (int target = 0; target < JTAG_ST_COUNT; target++) {
		uint8_t distance[JTAG_ST_COUNT];
		memset(distance, 0xff, sizeof(distance));
		distance[target] = 0;
		for (int d = 0; d < JTAG_ST_COUNT; d++)
			for (int s = 0; s < JTAG_ST_COUNT; s++)
				for (int tms = 0; tms < 2; tms++)
					if (distance[s] == 0xff && distance[next_state[s][tms]] == d) {
						distance[s] = d + 1;
						if (tms)
							first_tms[target] |= 1u << s;
					}
	}
	paths_ready = true;
}

static void step(bool tms)
{
	jtag_raw_tms(tms);
	state = next_state[state][tms];
}

void jtag_goto(jtag_state_t target)
{
	if (target == JTAG_ST_RESET && state != JTAG_ST_RESET) {
		/* Also works if the device lost track of the state. */
		for (int i = 0; i < 5; i++)
			jtag_raw_tms(1);
		state = JTAG_ST_RESET;
	}
	while (state != target)
		step(first_tms[target] >> state & 1);
}

bool jtag_is_stable(jtag_state_t s)
{
	return s == JTAG_ST_RESET || s == JTAG_ST_IDLE || s == JTAG_ST_DRPAUSE || s == JTAG_ST_IRPAUSE;
}

void jtag_clocks(uint32_t count)
{
	const bool tms = state == JTAG_ST_RESET;
	for (uint32_t i = 0; i < count; i++) {
		jtag_raw_tms(tms);
		if (i % 4096 == 4095)
			pins_delay_us(0); /* Long runs must not starve other tasks. */
	}
}

void jtag_delay_us(uint32_t us)
{
	pins_delay_us(us);
}

void jtag_trst(bool level)
{
	pin_trst(level);
	if (!level)
		state = JTAG_ST_RESET;
}

/* --- Scans --------------------------------------------------------------- */

void jtag_scan_begin(bool ir)
{
	/* Through Capture: the shortest way from Pause to Shift would skip it. */
	jtag_goto(ir ? JTAG_ST_IRCAPTURE : JTAG_ST_DRCAPTURE);
	step(0);
}

void jtag_scan_shift(const uint8_t *tdi, uint8_t *tdo, uint32_t bits, bool last)
{
	jtag_raw_shift(tdi, 0, tdo, bits, last);
	if (last && bits > 0)
		state = next_state[state][1];
}

void jtag_scan(bool ir, const uint8_t *tdi, uint8_t *tdo, uint32_t bits, jtag_state_t end_state)
{
	if (bits > 0) {
		jtag_scan_begin(ir);
		jtag_scan_shift(tdi, tdo, bits, true);
	}
	jtag_goto(end_state);
}

unsigned jtag_chain(uint32_t *ids, unsigned max)
{
	/* A reset selects the IDCODE, which starts with a 1, or BYPASS, a single
	 * 0. Behind the last device come the ones that go in here. */
	static const uint8_t ones[4] = {0xff, 0xff, 0xff, 0xff};
	unsigned count = 0;
	bool end = false, any = false;
	jtag_goto(JTAG_ST_RESET);
	jtag_scan_begin(false);
	while (count < max && !end) {
		uint8_t in[4] = {0};
		uint32_t id = 0;
		jtag_scan_shift(ones, in, 1, false);
		if (in[0] & 1) {
			jtag_scan_shift(ones, in, 31, false);
			id = 1 | ((uint32_t)in[0] | (uint32_t)in[1] << 8 | (uint32_t)in[2] << 16 | (uint32_t)in[3] << 24) << 1;
			any = true;
		}
		end = id == 0xffffffff;
		if (!end)
			ids[count++] = id;
	}
	jtag_scan_shift(ones, NULL, 1, true);
	jtag_goto(JTAG_ST_RESET);
	return any ? count : 0;
}

/* --- Speed --------------------------------------------------------------- */

static uint32_t limit(uint32_t khz, uint32_t max)
{
	return khz < max ? khz : max;
}

#define TEST_BYTES 126u

/* After a TAP reset the data register holds the IDCODE or BYPASS of every
 * device. Shifting through it changes nothing, and brings the test pattern
 * back on TDO behind the IDCODEs. */
static void test_shift(uint32_t seed, uint8_t *tdo)
{
	uint8_t pattern[TEST_BYTES];
	for (uint32_t i = 0; i < TEST_BYTES; i++) {
		seed = seed * 1664525u + 1013904223u;
		pattern[i] = seed >> 24;
	}
	jtag_goto(JTAG_ST_RESET);
	jtag_scan(false, pattern, tdo, TEST_BYTES * 8, JTAG_ST_IDLE);
}

static bool spi_agrees(void)
{
	for (uint32_t round = 0; round < 16; round++) {
		uint8_t slow[TEST_BYTES], fast[TEST_BYTES];
		use_spi = false;
		pins_set_khz(limit(GPIO_KHZ, spi_khz));
		test_shift(round, slow);
		use_spi = true;
		pins_set_khz(limit(GPIO_MAX_KHZ, spi_khz));
		test_shift(round, fast);
		if (memcmp(slow, fast, TEST_BYTES) != 0)
			return false;
	}
	return true;
}

static jtag_speed_t chosen;

void jtag_limit_khz(uint32_t khz)
{
	const uint32_t gpio = use_spi ? limit(GPIO_MAX_KHZ, chosen.khz) : chosen.khz;
	if (khz == 0)
		khz = chosen.khz;
	pins_set_khz(limit(gpio, khz));
	if (use_spi && limit(chosen.khz, khz) != spi_khz) {
		route(false);
		spi_khz = limit(chosen.khz, khz);
		if (!pins_spi_set_khz(spi_khz))
			use_spi = false;
	}
}

void jtag_open(jtag_speed_t *speed)
{
	if (!paths_ready)
		find_paths();
	use_spi = false;
	routed_to_spi = false;
	pins_start(speed->spi);
	pins_set_khz(limit(GPIO_KHZ, speed->khz));
	state = JTAG_ST_IDLE; /* Unknown: forces the five clocks. */
	jtag_goto(JTAG_ST_RESET);

	if (speed->spi) {
		bool ok = false;
		for (spi_khz = speed->khz; !ok && spi_khz >= SPI_MIN_KHZ; spi_khz = ok ? spi_khz : spi_khz / 2)
			ok = pins_spi_set_khz(spi_khz) && spi_agrees();
		use_spi = ok;
		speed->spi = ok;
		speed->khz = ok ? spi_khz : limit(GPIO_KHZ, speed->khz);
	}
	chosen = *speed;
	if (!use_spi)
		chosen.khz = speed->khz = limit(speed->khz, GPIO_MAX_KHZ);
	pins_set_khz(limit(chosen.khz, GPIO_MAX_KHZ));
	jtag_goto(JTAG_ST_RESET);
}

void jtag_close(void)
{
	route(false);
	pins_stop();
	use_spi = false;
}
