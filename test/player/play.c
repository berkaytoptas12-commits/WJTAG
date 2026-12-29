/* SPDX-License-Identifier: MIT
 * Runs a compiled SVF/STAPL program against the simulated FPGA.
 * usage: play <program> <action number | stream>
 * SIM_ID, SIM_BUSY, SIM_FAIL, SIM_CONNECTED configure the FPGA, SPI=<kHz> uses
 * SPI, CANCEL=1 cancels, CANCEL=late once the stream has run dry. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "jtag.h"
#include "jtag_pins.h"
#include "player.h"
#include "tap_sim.h"

static uint8_t *file;
static size_t file_len, file_pos;
static int percent = -1;

static void on_log(void *ctx, const char *text) { fputs(text, stdout); }
static void on_progress(void *ctx, int p) { percent = p; if (getenv("PROGRESS")) printf("[%d%%]", p); }
static bool dry;
static bool on_cancelled(void *ctx)
{
	const char *c = getenv("CANCEL");
	return c != NULL && (dry || strcmp(c, "late") != 0);
}
static bool on_read(void *ctx, void *buf, size_t len)
{
	if (len > file_len - file_pos) {
		dry = true;
		return false;
	}
	memcpy(buf, file + file_pos, len);
	file_pos += len;
	return true;
}
static long env(const char *name, long otherwise) { return getenv(name) ? strtol(getenv(name), NULL, 0) : otherwise; }

int main(int argc, char **argv)
{
	FILE *f = fopen(argv[1], "rb");
	fseek(f, 0, SEEK_END);
	file_len = ftell(f);
	rewind(f);
	file = malloc(file_len); /* Exactly the size, so that ASan sees overruns. */
	if (fread(file, 1, file_len, f) != file_len) return 1;
	fclose(f);

	const player_callbacks_t cb = {.log = on_log, .progress = on_progress, .read = on_read, .cancelled = on_cancelled};
	const bool stream = strcmp(argv[2], "stream") == 0;
	size_t size;
	if (!stream && !player_check(file, file_len, &size)) { puts("INVALID"); free(file); return 2; }

	const sim_config_t cfg = {.connected = env("SIM_CONNECTED", 1), .idcode = env("SIM_ID", 0x5F8131CF),
		.busy_polls = env("SIM_BUSY", 0), .fail_at_frame = env("SIM_FAIL", -1)};
	sim_reset(&cfg);
	jtag_speed_t speed = {.spi = getenv("SPI") != NULL, .khz = env("SPI", 2000)};
	jtag_open(&speed);
	sim_reset(&cfg);
	sim_total_us = 0;
	jtag_goto(JTAG_ST_IDLE);
	jtag_goto(JTAG_ST_RESET);
	const player_result_t r = stream ? player_run_stream(&cb) : player_run(file, atoi(argv[2]), &cb);
	jtag_close();
	const sim_stats_t *s = sim_stats();
	printf("\nRESULT error=%d detail=%d percent=%d text=%s\n", r.error, (int)r.detail, percent, player_error_text(&r));
	printf("SIM clocks=%llu trace=%016llx frames=%u data=%016llx mode=%d enabled=%d zeroized=%d us=%u spi=%llu\n",
	       (unsigned long long)s->clocks, (unsigned long long)s->trace, s->frames,
	       (unsigned long long)s->data_hash, s->mode, s->enabled, s->zeroized, sim_total_us, (unsigned long long)sim_spi_bits);
	free(file);
	return 0;
}
