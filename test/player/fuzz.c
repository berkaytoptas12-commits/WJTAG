/* SPDX-License-Identifier: MIT
 * Damages compiled programs at random, repairs the checksum, and runs them.
 * Programs come from the network: whatever they contain, the player must not
 * touch memory that is not its own, and must stay cancellable.
 * Build with -fsanitize=address,undefined.  usage: fuzz <runs> <seed> <program>... */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "jtag.h"
#include "jtag_pins.h"
#include "player.h"
#include "tap_sim.h"

static unsigned polls;
static const uint8_t *stream;
static size_t stream_left;
static void on_log(void *ctx, const char *text) { (void)strlen(text); }
static void on_progress(void *ctx, int p) { if (p < 0 || p > 255) abort(); }
static bool on_cancelled(void *ctx) { return ++polls > 6; }
static bool on_read(void *ctx, void *buf, size_t len)
{
	if (len > stream_left) return false;
	memcpy(buf, stream, len);
	stream += len;
	stream_left -= len;
	return true;
}

static uint32_t crc32(const uint8_t *d, size_t n)
{
	uint32_t c = ~0u;
	while (n--) { c ^= *d++; for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xedb88320u : c >> 1; }
	return ~c;
}

int main(int argc, char **argv)
{
	const player_callbacks_t cb = {.log = on_log, .progress = on_progress, .read = on_read, .cancelled = on_cancelled};
	unsigned results[8] = {0}, rejected = 0;
	srand(atoi(argv[2]));
	for (int run = 0; run < atoi(argv[1]); run++) {
		FILE *f = fopen(argv[3 + run % (argc - 3)], "rb");
		fseek(f, 0, SEEK_END);
		const size_t n = ftell(f);
		rewind(f);
		uint8_t *p = malloc(n);
		if (fread(p, 1, n, f) != n) return 1;
		fclose(f);
		player_header_t h;
		memcpy(&h, p, sizeof(h));
		for (int k = 1 + rand() % 6; k > 0; k--) {
			/* Mostly code, sometimes the header. */
			size_t at = rand() % 8 == 0 ? 8 + rand() % 48 : h.code + rand() % h.code_len;
			p[at] = rand() % 3 ? rand() : p[at] ^ 1u << (rand() % 8);
		}
		const sim_config_t cfg = {.connected = true, .idcode = 0x5F8131CF, .fail_at_frame = -1};
		sim_reset(&cfg);
		jtag_speed_t speed = {.spi = run & 1, .khz = 2000};
		jtag_open(&speed);
		polls = 0;
		if (h.kind == PLAYER_SVF && run % 3 == 0) {
			stream = p;
			stream_left = n;
			results[player_run_stream(&cb).error]++;
		} else {
			const uint32_t crc = crc32(p + 16, n - 16);
			size_t size;
			memcpy(p + 12, &crc, 4);
			if (player_check(p, n, &size))
				results[player_run(p, rand() % 3, &cb).error]++;
			else
				rejected++;
		}
		jtag_close();
		free(p);
	}
	printf("rejected=%u", rejected);
	for (int i = 0; i < 8; i++) printf(" error%d=%u", i, results[i]);
	printf("\n");
	return 0;
}
