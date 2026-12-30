/* SPDX-License-Identifier: MIT
 * Runs a .bit file, compiled by main/web/loader.js, against the simulated
 * Xilinx FPGA. usage: play <program> <IDCODE> [stream] ; SPI=<kHz> uses SPI,
 * FLIP=<n> damages one data bit on its way. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "jtag.h"
#include "jtag_pins.h"
#include "player.h"
#include "xilinx_sim.h"

static uint8_t *file;
static size_t length, position;
static int percent = -1, back;
static void on_log(void *ctx, const char *t) { fputs(t, stdout); }
static void on_progress(void *ctx, int p) { back += p < percent; percent = p; }
static bool on_cancelled(void *ctx) { return false; }
static bool on_read(void *ctx, void *b, size_t n)
{
	if (n > length - position) return false;
	memcpy(b, file + position, n);
	position += n;
	return true;
}

int main(int argc, char **argv)
{
	FILE *f = fopen(argv[1], "rb");
	fseek(f, 0, SEEK_END); length = ftell(f); rewind(f);
	file = malloc(length);
	if (fread(file, 1, length, f) != length) return 1;
	fclose(f);
	const player_callbacks_t cb = {.log = on_log, .progress = on_progress, .read = on_read, .cancelled = on_cancelled};
	const bool stream = argc > 3;
	size_t size;
	if (!stream && !player_check(file, length, &size)) { puts("INVALID"); return 2; }
	if (getenv("FLIP")) file[atol(getenv("FLIP"))] ^= 0x10; /* After the check: on the wires. */
	xilinx_sim_reset(strtoul(argv[2], 0, 16), false);
	jtag_speed_t speed = {.spi = getenv("SPI") != NULL, .khz = getenv("SPI") ? atoi(getenv("SPI")) : 2000};
	jtag_open(&speed);
	uint32_t ids[4];
	const unsigned n = jtag_chain(ids, 4);
	const player_result_t r = stream ? player_run_stream(&cb) : player_run(file, 0, &cb);
	jtag_close();
	const xilinx_sim_state_t *s = xilinx_sim_state();
	printf("RESULT error=%d detail=%d percent=%d back=%d chain=%u:%08x\n", r.error, (int)r.detail, percent, back, n, n ? ids[0] : 0);
	printf("SIM done=%d programs=%u bytes=%llu hash=%016llx crc=%u/%d problem='%s' spi=%d\n", s->done, s->programs, (unsigned long long)s->bytes, (unsigned long long)s->hash,
	       s->crc_checks, s->crc_error, s->problem, sim_spi_bits > 0);
	return 0;
}
