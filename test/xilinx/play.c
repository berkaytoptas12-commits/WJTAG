/* SPDX-License-Identifier: MIT
 * Runs a .bit file, compiled by main/web/loader.js, against the simulated
 * Xilinx FPGA. usage: play <program> <IDCODE> [stream] ; SPI=<kHz> uses SPI,
 * FLIP=<n> damages one data bit on its way. For the flash: VERIFY=1 only
 * compares; ID, SR1, SR2, OWN31, NOBOOT, BAD, NOFLASH, STOP=<percent> set up the
 * simulation, TWICE=1 runs it again afterwards. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "jtag.h"
#include "jtag_pins.h"
#include "player.h"
#include "xflash.h"
#include "xilinx_sim.h"

static uint8_t *file;
static size_t length, position;
static int percent = -1, back;
static void on_log(void *ctx, const char *t) { fputs(t, stdout); }
static void on_progress(void *ctx, int p) { back += p < percent; percent = p; }
static long env(const char *name, long otherwise) { return getenv(name) ? strtol(getenv(name), NULL, 0) : otherwise; }
static bool on_cancelled(void *ctx) { return percent >= env("STOP", 1000); }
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
	player_header_t h;
	memcpy(&h, file, sizeof(h));
	const bool flash = h.kind == PLAYER_XFLASH;
	xilinx_sim_reset(strtoul(argv[2], 0, 16), flash && !getenv("NOFLASH"));
	xilinx_sim_state_t *m = xilinx_sim_state();
	const uint32_t id = env("ID", 0xEF4016);
	m->flash_id[0] = id >> 16; m->flash_id[1] = id >> 8; m->flash_id[2] = id;
	m->sr1 = env("SR1", 0); m->sr2 = env("SR2", 0); m->own_sr2_command = env("OWN31", 0);
	m->jtag_mode_only = env("NOBOOT", 0); m->bad_cell = env("BAD", -1);
	jtag_speed_t speed = {.spi = getenv("SPI") != NULL, .khz = getenv("SPI") ? atoi(getenv("SPI")) : 2000};
	jtag_open(&speed);
	uint32_t ids[4];
	const unsigned n = jtag_chain(ids, 4);
	if (flash) {
		xflash_result_t x = xflash_run(env("VERIFY", 0) ? XFLASH_VERIFY : XFLASH_PROGRAM, file, &cb);
		if (getenv("TWICE")) { percent = -1; x = xflash_run(XFLASH_VERIFY, file, &cb); }
		jtag_close();
		/* The file, blank to the end of its last block, then what was there. */
		uint32_t wrong = 0, end = (h.data_len + 0xFFFF) & ~0xFFFFu;
		for (uint32_t i = 0; m->flash && i < XILINX_SIM_FLASH; i++)
			wrong += m->flash[i] != (i < h.data_len ? file[h.data + i] : i < end ? 0xFF : (uint8_t)(i * 13));
		printf("RESULT error=%d detail=%x text=%s percent=%d back=%d\n", x.error, (unsigned)x.detail, xflash_error_text(&x), percent, back);
		printf("SIM done=%d booted=%d erases=%u pages=%u wrong=%u sr=%02x,%02x problem='%s' spi=%d ms=%u\n", m->done, m->booted, m->erases, m->pages, wrong, m->sr1, m->sr2, m->problem, sim_spi_bits > 0, sim_total_us / 1000);
		return 0;
	}
	const player_result_t r = stream ? player_run_stream(&cb) : player_run(file, 0, &cb);
	jtag_close();
	const xilinx_sim_state_t *s = xilinx_sim_state();
	printf("RESULT error=%d detail=%d percent=%d back=%d chain=%u:%08x\n", r.error, (int)r.detail, percent, back, n, n ? ids[0] : 0);
	printf("SIM done=%d programs=%u bytes=%llu hash=%016llx crc=%u/%d problem='%s' spi=%d\n", s->done, s->programs, (unsigned long long)s->bytes, (unsigned long long)s->hash,
	       s->crc_checks, s->crc_error, s->problem, sim_spi_bits > 0);
	return 0;
}
