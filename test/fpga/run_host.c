/* SPDX-License-Identifier: MIT
 * Runs one or more actions of the ESP32 port against the simulated FPGA. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "directc.h"
#include "jtag.h"
#include "jtag_pins.h"
#include "tap_sim.h"

static int last_percent = -1, quiet;
static void on_log(void *ctx, const char *text) { if (!quiet) fputs(text, stdout); }
static void on_progress(void *ctx, int percent)
{
	if (percent < last_percent)
		printf("\nPROGRESS WENT BACK %d -> %d\n", last_percent, percent);
	last_percent = percent;
}

int main(int argc, char **argv)
{
	/* run_host <file.dat> <idcode> <busy> <fail_at> <connected> <quiet> <action>... */
	FILE *f = fopen(argv[1], "rb");
	fseek(f, 0, SEEK_END);
	const size_t len = ftell(f);
	rewind(f);
	uint8_t *image = malloc(len);
	if (fread(image, 1, len, f) != len) return 1;
	size_t size;
	if (!directc_check_image(image, len, &size)) { puts("IMAGE INVALID"); return 2; }
	quiet = atoi(argv[6]);
	const directc_callbacks_t cb = {.log = on_log, .progress = on_progress};
	for (int i = 7; i < argc; i++) {
		static const char *names[] = {"identify", "device_info", "program", "verify", "erase"};
		int a = 0;
		while (a < 5 && strcmp(argv[i], names[a])) a++;
		const sim_config_t cfg = {.connected = atoi(argv[5]), .idcode = strtoul(argv[2], 0, 0),
			.busy_polls = atoi(argv[3]), .fail_at_frame = atol(argv[4])};
		sim_reset(&cfg);
		last_percent = -1;
		/* SPI=<kHz> uses the SPI path, SPI_OK=<kHz> is what the wires can do. */
		jtag_speed_t speed = {.spi = getenv("SPI") != NULL, .khz = getenv("SPI") ? atoi(getenv("SPI")) : 2000};
		if (getenv("SPI_OK"))
			sim_spi_max_khz = atoi(getenv("SPI_OK"));
		jtag_open(&speed);
		sim_reset(&cfg); /* Count and hash only the action itself. */
		sim_spi_bits = 0;
		const directc_result_t r = directc_run(a, image, size, &cb);
		jtag_close();
		const sim_stats_t *s = sim_stats();
		if (getenv("SPI"))
			printf("\nSPI used=%d khz=%u bits=%llu of %llu\n", speed.spi, speed.khz, (unsigned long long)sim_spi_bits, (unsigned long long)s->clocks);
		printf("\nRESULT %s error=%d detail=%u id=%08X percent=%d text=%s\n", argv[i], r.error,
		       r.detail, r.idcode, last_percent, directc_error_text(&r));
		printf("SIM clocks=%llu trace=%016llx frames=%u data=%016llx mode=%d enabled=%d reset=%d\n",
		       (unsigned long long)s->clocks, (unsigned long long)s->trace, s->frames,
		       (unsigned long long)s->data_hash, s->mode, s->enabled, s->in_reset);
		if (s->zeroized) puts("ZEROIZED!");
	}
	return 0;
}
