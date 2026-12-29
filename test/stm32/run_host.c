/* SPDX-License-Identifier: MIT
 * Runs components/stm32 against the simulated chip. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stm32.h"
#include "stm32_sim.h"

extern uint32_t sim_spi_max_khz;
extern uint64_t sim_spi_bits;

static char text[1 << 16];
static size_t text_length;
static int last_percent, failures;
static bool quiet;
static void on_log(void *ctx, const char *t) { text_length += snprintf(text + text_length, sizeof(text) - text_length, "%s", t); }
static void on_progress(void *ctx, int p) { if (p <= last_percent) { printf("progress goes back\n"); failures++; } last_percent = p; }
static jtag_speed_t used, wanted = {.spi = true, .khz = 5000};
static void on_speed(void *ctx, jtag_speed_t speed) { used = speed; }
static const stm32_callbacks_t cb = {.log = on_log, .progress = on_progress, .speed = on_speed};

static uint8_t data[2 << 20];
static stm32_segment_t segments[8];
static stm32_image_t image = {.segments = segments, .data = data, .data_length = sizeof(data)};

static void make_image(const uint32_t (*parts)[2], uint32_t count)
{
	uint32_t at = 0;
	for (uint32_t i = 0; i < count; at += parts[i++][1])
		segments[i] = (stm32_segment_t){0x08000000 + parts[i][0], parts[i][1], at};
	image.count = count;
	for (uint32_t i = 0; i < at; i++)
		data[i] = rand() >> 5;
}

static stm32_result_t run(stm32_action_t action)
{
	text_length = 0; text[0] = 0; last_percent = -1;
	return stm32_run(action, &image, wanted, &cb);
}

static void check(const char *name, bool ok)
{
	const stm32_sim_state_t *s = stm32_sim_state();
	if (ok && !s->violation) { printf("ok    %s\n", name); return; }
	printf("FAIL  %s%s%s\n%s", name, s->violation ? ": " : "", s->problem, text);
	failures++;
}

/* Address to index in the simulated flash. */
static uint32_t at(uint32_t offset, uint32_t gap, uint32_t size) { return gap && offset >= gap ? offset - gap + size / 2 : offset; }

/* The file is in the flash, only pages in use were erased, the rest is the old program. */
static bool flash_is_right(uint32_t gap, uint32_t size)
{
	const stm32_sim_state_t *s = stm32_sim_state();
	static uint8_t used[2 << 20];
	memset(used, 0, sizeof(used));
	for (uint32_t i = 0; i < image.count; i++)
		for (uint32_t k = 0; k < segments[i].length; k++) {
			const uint32_t o = at(segments[i].address - 0x08000000 + k, gap, size);
			if (s->flash[o] != data[segments[i].offset + k]) { if (!quiet) printf("wrong byte at %x\n", o); return false; }
			used[o] = 1;
		}
	for (uint32_t e = 0; e < s->erases && e < STM32_SIM_ERASES; e++) {
		const uint32_t o = s->erased[e].offset, n = s->erased[e].length;
		if (!memchr(used + o, 1, n)) { printf("erased for nothing: %x\n", o); return false; }
		for (uint32_t k = o; k < o + n; k++) {
			if (!used[k] && s->flash[k] != 0xFF) { printf("not erased: %x\n", k); return false; }
			used[k] = 1;
		}
	}
	for (uint32_t k = 0; k < size; k++)
		if (!used[k] && s->flash[k] != (uint8_t)(k * 7 ^ k >> 8)) { printf("old program damaged at %x\n", k); return false; }
	return true;
}

static stm32_sim_config_t config(uint16_t id, uint32_t kb, uint32_t option)
{
	return (stm32_sim_config_t){.dev_id = id, .flash_kb = kb, .option = option, .protected_at = -1, .bad_cell = -1, .noise_after = -1,
		.tar_block = id % 2 ? 1024 : 4096};
}

static void everything(uint16_t id, uint32_t kb, uint32_t option, uint32_t gap, const char *note)
{
	stm32_sim_config_t c = config(id, kb, option);
	const uint32_t size = kb * 1024, end = gap ? gap + size / 2 : size;
	char name[80];
	stm32_sim_reset(&c);
	/* Start, a piece in the middle that begins inside a page, both sides of the bank border, the end. */
	const uint32_t parts[][2] = {{0, 5000}, {(size / 4 + 1000) & ~7u, 3000}, {gap ? size / 2 - 2048 : size / 2 - 4096, gap ? 2048 : 8192}, {end - 1024, 1024}};
	make_image(parts, 4);
	stm32_result_t p = run(STM32_PROGRAM);
	const bool programmed = p.error == STM32_OK && last_percent == 100 && flash_is_right(gap, size) && stm32_sim_state()->running;
	const stm32_result_t v = run(STM32_VERIFY);
	snprintf(name, sizeof(name), "%03X %s%s", id, p.chip, note);
	check(name, programmed && v.error == STM32_OK && last_percent == 100 && stm32_sim_state()->running && !stm32_sim_state()->option_touched);

	const stm32_result_t e = run(STM32_ERASE);
	uint32_t left = 0;
	for (uint32_t i = 0; i < size; i++) left += stm32_sim_state()->flash[i] != 0xFF;
	if (e.error != STM32_OK || left || run(STM32_VERIFY).error != STM32_MISMATCH) { printf("FAIL  %s: erase\n%s", name, text); failures++; }
}

static bool one(stm32_sim_config_t c, stm32_action_t a, stm32_error_t want)
{
	stm32_sim_reset(&c);
	const stm32_result_t r = run(a);
	if (r.error != want) printf("got %d %08x: %s\n", r.error, (unsigned)r.detail, stm32_error_text(&r));
	return r.error == want;
}

static bool untouched(void)
{
	return stm32_sim_state()->erases == 0 && stm32_sim_state()->writes == 0;
}

/* A file compiled by main/web/loader.js, and what the flash must contain. */
static int program_file(const char *compiled, const char *expected)
{
	static uint8_t file[1 << 20] __attribute__((aligned(4)));
	FILE *f = fopen(compiled, "rb");
	const size_t n = f ? fread(file, 1, sizeof(file), f) : 0;
	uint32_t h[14];
	if (n < sizeof(h)) return 1;
	fclose(f);
	memcpy(h, file, sizeof(h)); /* player_header_t */
	if (h[0] != 0x47544A57 || (h[1] >> 8 & 0xFF) != 3 || h[2] != n || h[5] % 12) return 1;
	image = (stm32_image_t){(const stm32_segment_t *)(file + h[4]), h[5] / 12, file + h[6], h[7]};
	const stm32_sim_config_t c = config(0x410, 64, 0);
	stm32_sim_reset(&c);
	if (run(STM32_PROGRAM).error != STM32_OK || run(STM32_VERIFY).error != STM32_OK || stm32_sim_state()->violation) { puts(text); return 1; }
	f = fopen(expected, "r");
	for (int i = 0, want; f && fscanf(f, "%d", &want) == 1; i++) {
		const uint8_t got = stm32_sim_state()->flash[i], old = i * 7 ^ i >> 8;
		if (want < 256 ? got != want : got != 0xFF && got != old) { printf("%x: %02x, not %02x\n", i, got, want); return 1; }
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 3) return program_file(argv[1], argv[2]);
	static const uint16_t all[][2] = {
		{0x412, 32}, {0x410, 64}, {0x410, 128}, {0x414, 512}, {0x418, 256}, {0x420, 128}, {0x428, 512},
		{0x422, 256}, {0x432, 256}, {0x438, 64}, {0x439, 64}, {0x446, 512},
		{0x411, 1024}, {0x413, 1024}, {0x413, 512}, {0x419, 1024}, {0x419, 2048}, {0x421, 512}, {0x423, 256}, {0x431, 512},
		{0x433, 512}, {0x434, 2048}, {0x441, 1024}, {0x458, 128}, {0x463, 1536},
		{0x449, 1024}, {0x451, 2048}, {0x452, 512},
		{0x415, 1024}, {0x435, 256}, {0x461, 1024}, {0x462, 512}, {0x464, 128},
		{0x468, 128}, {0x469, 512}, {0x479, 512},
	};
	for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		wanted.spi = i % 4 != 3; /* Most of them with SPI. */
		everything(all[i][0], all[i][1], 0, 0, wanted.spi ? ", SPI" : ", GPIO");
	}
	wanted.spi = true;
	everything(0x469, 512, 0xFFAFF8AA, 0, ", one bank");
	everything(0x469, 256, 0, 256 * 1024, ", two banks with a gap");
	everything(0x415, 512, 0xFFCFF8AA, 0, ", one bank");
	everything(0x415, 512, 0, 0, ", two banks");

	const uint32_t small[][2] = {{0, 4096}};
	make_image(small, 1);
	const stm32_sim_config_t f1 = config(0x410, 64, 0), f4 = config(0x413, 1024, 0), l4 = config(0x435, 256, 0);
	stm32_sim_config_t c;

	check("identify leaves the program running", one(f4, STM32_IDENTIFY, STM32_OK) && stm32_sim_state()->resets == 0 && stm32_sim_state()->running && untouched());
	check("nothing connected", one(config(0, 64, 0), STM32_PROGRAM, STM32_NOT_FOUND));
	check("unknown chip", one(config(0x450, 1024, 0), STM32_PROGRAM, STM32_UNSUPPORTED) && untouched() && stm32_sim_state()->running);
	c = f1; c.jtag_off = true;
	check("program without JTAG pins: identify", one(c, STM32_IDENTIFY, STM32_OK) && stm32_sim_state()->running && strstr(text, "NRST"));
	check("program without JTAG pins: program", one(c, STM32_PROGRAM, STM32_OK) && flash_is_right(0, 65536));
	c.nrst_open = true;
	check("program without JTAG pins, NRST open", one(c, STM32_PROGRAM, STM32_NOT_FOUND) && untouched());
	c = f4; c.nrst_open = true;
	check("NRST open", one(c, STM32_PROGRAM, STM32_OK) && flash_is_right(0, 1 << 20));
	check("readout protection F1", one(config(0x410, 64, 0x03FFFFFE), STM32_PROGRAM, STM32_PROTECTED) && untouched());
	check("readout protection F3", one(config(0x422, 256, 0x03FFFF02), STM32_ERASE, STM32_PROTECTED) && untouched());
	check("readout protection F4", one(config(0x413, 1024, 0x0FFF55ED), STM32_PROGRAM, STM32_PROTECTED) && untouched());
	check("readout protection L4", one(config(0x435, 256, 0xFFEFF8BB), STM32_VERIFY, STM32_PROTECTED) && untouched());
	check("F42x with split 1 MB refused", one(config(0x419, 1024, 0x4FFFAAED), STM32_PROGRAM, STM32_UNSUPPORTED) && untouched());
	check("F76x with two banks refused", one(config(0x451, 2048, 0xDFFFAAFD), STM32_PROGRAM, STM32_UNSUPPORTED) && untouched());
	const stm32_sim_config_t each[] = {f1, f4, l4};
	for (int i = 0; i < 3; i++) {
		static const char *const names[] = {"F1", "F4", "L4"};
		char name[64];
		c = each[i]; c.protected_at = 2048;
		snprintf(name, sizeof(name), "write protection %s", names[i]);
		check(name, one(c, STM32_PROGRAM, STM32_WRITE_PROTECTED) && stm32_sim_state()->running);
		c = each[i]; c.bad_cell = 3001; data[3001] = 0;
		stm32_sim_reset(&c);
		snprintf(name, sizeof(name), "bad cell found by verify %s", names[i]);
		check(name, run(STM32_PROGRAM).error == STM32_OK && run(STM32_VERIFY).error == STM32_MISMATCH && strstr(text, "08000BB9"));
	}

	c = f4; c.swd_mode = true;
	check("port left in SWD mode", one(c, STM32_PROGRAM, STM32_OK) && flash_is_right(0, 1 << 20));
	sim_spi_max_khz = 2000;
	check("SPI too fast: slower", one(f1, STM32_PROGRAM, STM32_OK) && flash_is_right(0, 65536) && used.spi && used.khz <= 2000);
	sim_spi_max_khz = 0;
	check("SPI does not work: GPIO", one(f1, STM32_PROGRAM, STM32_OK) && flash_is_right(0, 65536) && !used.spi);
	sim_spi_max_khz = 40000;

	/* One damaged transaction anywhere: an error, the right result, or a
	 * difference that the verification finds. */
	for (int data_bit = 0; data_bit < 2; data_bit++) {
		int errors = 0, good = 0, found = 0, wrong = 0;
		quiet = true;
		for (int n = 0; n < 5000; n += 41) {
			c = f1; c.noise_after = n; c.noise_in_data = data_bit;
			stm32_sim_reset(&c);
			if (run(STM32_PROGRAM).error != STM32_OK) errors++;
			else if (stm32_sim_state()->violation) errors++;
			else if (flash_is_right(0, 65536)) good++;
			else if (run(STM32_VERIFY).error == STM32_MISMATCH) found++;
			else wrong++;
		}
		printf("      %d errors, %d right, %d found by verify, %d missed\n", errors, good, found, wrong);
		quiet = false;
		stm32_sim_state()->violation = false;
		check(data_bit ? "damaged data" : "damaged replies", wrong == 0 && errors + found > 40);
	}

	const uint32_t past[][2] = {{0, 1024}, {65536 - 1024, 2048}}, whole[][2] = {{0, 65536}}, gap[][2] = {{0, 1024}, {130 * 1024, 1024}};
	make_image(past, 2);
	check("file larger than the flash", one(f1, STM32_PROGRAM, STM32_RANGE) && untouched() && run(STM32_PROGRAM).detail == 0x08010000);
	make_image(gap, 2);
	check("file in the gap between the banks", one(config(0x469, 256, 0), STM32_PROGRAM, STM32_RANGE) && untouched() && run(STM32_PROGRAM).detail == 0x08020800);
	make_image(whole, 1);
	const uint32_t start = stm32_sim_time_us();
	check("whole flash", one(f1, STM32_PROGRAM, STM32_OK) && flash_is_right(0, 65536));
	printf("      F1, 64 KB: %.1f s at 5 MHz\n", (stm32_sim_time_us() - start) / 1e6);
	segments[0].address = 0x20000000;
	check("file for RAM", one(f1, STM32_PROGRAM, STM32_RANGE) && untouched());
	segments[0] = (stm32_segment_t){0x08000000, 1024, sizeof(data) - 512};
	check("damaged segment table: data", one(f1, STM32_PROGRAM, STM32_BAD_FILE) && untouched());
	segments[0] = (stm32_segment_t){0x08000004, 1024, 0};
	check("damaged segment table: alignment", one(f1, STM32_PROGRAM, STM32_BAD_FILE) && untouched());
	segments[0] = (stm32_segment_t){0xFFFFFFF8, 0xFFFFFFF8, 0};
	check("damaged segment table: overflow", one(f1, STM32_PROGRAM, STM32_BAD_FILE) && untouched());
	segments[0] = (stm32_segment_t){0x08000400, 1024, 0}; segments[1] = (stm32_segment_t){0x08000000, 1024, 0}; image.count = 2;
	check("damaged segment table: order", one(f1, STM32_PROGRAM, STM32_BAD_FILE) && untouched());
	puts(failures ? "FAILED" : "ALL OK");
	return failures != 0;
}
