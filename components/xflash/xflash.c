/*
 * SPDX-License-Identifier: MIT
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "jtag.h"
#include "xflash.h"

/* Instructions of 7 series FPGAs, 6 bits. */
#define IR_USER1     0x02 /* The bridge */
#define IR_JPROGRAM  0x0B
#define IR_NOOP      0x14
#define IR_DONE      0x20 /* In what an instruction scan returns. */

/* Commands that all serial flashes share. */
#define CMD_WRITE_SR   0x01
#define CMD_PROGRAM    0x02
#define CMD_READ       0x03
#define CMD_READ_SR    0x05
#define CMD_WRITE_ON   0x06
#define CMD_WRITE_SR2  0x31
#define CMD_READ_SR2   0x35 /* Configuration register of Spansion */
#define CMD_READ_ID    0x9F
#define CMD_WAKE_UP    0xAB
#define CMD_ERASE_64K  0xD8

#define SR_BUSY      0x01
#define SR_PROTECT   0x1C /* Block protection */
#define BLOCK        0x10000u
#define PAGE         256u
#define CHUNK        1024u
#define MAX_KHZ      10000u /* The way through the FPGA and back takes time. */

typedef struct {
	const player_callbacks_t *cb;
	xflash_result_t result;
	uint32_t work, done;
	int percent;
} job_t;

#define LOG(j, ...) \
	do { \
		char text_[112]; \
		snprintf(text_, sizeof(text_), __VA_ARGS__); \
		(j)->cb->log((j)->cb->ctx, text_); \
	} while (0)

static bool fail(job_t *j, xflash_error_t error, uint32_t detail)
{
	if (j->result.error == XFLASH_OK)
		j->result = (xflash_result_t){error, detail};
	return false;
}

/* False when cancelled. */
static bool advance(job_t *j, uint32_t work)
{
	j->done += work;
	const int percent = (int)((uint64_t)j->done * 99 / j->work);
	if (percent != j->percent) {
		j->percent = percent;
		j->cb->progress(j->cb->ctx, percent);
	}
	jtag_delay_us(0);
	return !j->cb->cancelled(j->cb->ctx) || fail(j, XFLASH_CANCELLED, 0);
}

/* --- Flash commands through the bridge --------------------------------------- */

static uint8_t reversed(uint8_t b)
{
	b = b >> 4 | b << 4;
	b = (b & 0xCC) >> 2 | (b & 0x33) << 2;
	return (b & 0xAA) >> 1 | (b & 0x55) << 1;
}

/* One transaction: a 1, the number of SPI clocks less one in 32 bits, and what
 * goes to the flash, most significant bits first. Answers come back a clock
 * later. out and in are for length bytes after the command; one of them is
 * NULL. */
static void spi(const uint8_t *command, uint32_t count, const uint8_t *out, uint8_t *in, uint32_t length)
{
	static const uint8_t marker = 1;
	const uint32_t clocks = (count + length) * 8 - 1;
	uint8_t head[8], buffer[64];

	for (int i = 0; i < 4; i++)
		head[i] = reversed(clocks >> (24 - 8 * i));
	for (uint32_t i = 0; i < count; i++)
		head[4 + i] = reversed(command[i]);
	jtag_scan_begin(false);
	jtag_scan_shift(&marker, NULL, 1, false);
	jtag_scan_shift(head, NULL, 32 + count * 8, length == 0);
	if (in != NULL)
		jtag_scan_shift(NULL, NULL, 1, false);
	for (uint32_t at = 0, n; at < length; at += n) {
		n = length - at < sizeof(buffer) ? length - at : sizeof(buffer);
		if (in != NULL) {
			jtag_scan_shift(NULL, buffer, n * 8, at + n == length);
			for (uint32_t i = 0; i < n; i++)
				in[at + i] = reversed(buffer[i]);
		} else {
			for (uint32_t i = 0; i < n; i++)
				buffer[i] = reversed(out[at + i]);
			jtag_scan_shift(buffer, NULL, n * 8, at + n == length);
		}
	}
	jtag_goto(JTAG_ST_IDLE);
}

static uint8_t read_register(uint8_t command)
{
	uint8_t value;
	spi(&command, 1, NULL, &value, 1);
	return value;
}

static void command_at(uint8_t command, uint32_t address, const uint8_t *out, uint8_t *in, uint32_t length)
{
	const uint8_t c[4] = {command, address >> 16, address >> 8, address};
	spi(c, 4, out, in, length);
}

static void write_enable(void)
{
	const uint8_t c = CMD_WRITE_ON;
	spi(&c, 1, NULL, NULL, 0);
}

static bool wait_ready(job_t *j, uint32_t address, uint32_t step_us, uint32_t limit_us)
{
	for (uint32_t us = 0; read_register(CMD_READ_SR) & SR_BUSY; us += step_us) {
		if (us > limit_us)
			return fail(j, XFLASH_TIMEOUT, address);
		jtag_delay_us(step_us);
	}
	return true;
}

/* --- Steps ------------------------------------------------------------------- */

static uint8_t instruction(uint8_t code)
{
	uint8_t status = 0;
	jtag_scan(true, &code, &status, 6, JTAG_ST_IDLE);
	return status;
}

static void no_progress(void *ctx, int percent) {}

static bool load_bridge(job_t *j, const uint8_t *program)
{
	player_callbacks_t quiet = *j->cb;
	quiet.progress = no_progress;
	LOG(j, "Köprü yükleniyor\n");
	const player_result_t r = player_run(program, 0, &quiet);
	if (r.error == PLAYER_CANCELLED)
		return fail(j, XFLASH_CANCELLED, 0);
	if (r.error != PLAYER_OK)
		return fail(j, XFLASH_BRIDGE, r.detail);
	jtag_limit_khz(MAX_KHZ);
	instruction(IR_USER1);
	return true;
}

static const char *maker_name(uint8_t maker)
{
	switch (maker) {
	case 0x01: return "Spansion/Infineon";
	case 0x20: return "Micron";
	case 0x9D: return "ISSI";
	case 0xC2: return "Macronix";
	case 0xC8: return "GigaDevice";
	case 0xEF: return "Winbond";
	default: return "bilinmeyen üretici";
	}
}

static bool find_flash(job_t *j, uint32_t length, uint8_t id[3])
{
	const uint8_t wake = CMD_WAKE_UP, read = CMD_READ_ID;
	uint32_t code = 0;
	bool found = false;
	/* The FPGA swallows the first clocks. */
	for (int i = 0; i < 5 && !found; i++) {
		uint8_t again[3];
		spi(&wake, 1, NULL, NULL, 0);
		jtag_delay_us(200);
		spi(&read, 1, NULL, id, 3);
		spi(&read, 1, NULL, again, 3);
		code = (uint32_t)id[0] << 16 | (uint32_t)id[1] << 8 | id[2];
		found = memcmp(id, again, 3) == 0 && id[0] != 0 && id[0] != 0xFF && id[2] != 0 && id[2] != 0xFF;
	}
	if (!found)
		return fail(j, XFLASH_NOT_FOUND, code);
	/* The third byte is the size: 0x18 is 16 MB; above 32 MB it goes on with 0x20. */
	const uint8_t c = id[2];
	const uint32_t size = c >= 0x10 && c <= 0x19 ? 1u << c : c >= 0x20 && c <= 0x22 ? 1u << (c - 6) : 0;
	LOG(j, "Flash: %s, kimlik %06lX", maker_name(id[0]), (unsigned long)code);
	if (size)
		LOG(j, ", %lu MB", (unsigned long)(size >> 20));
	LOG(j, "\n");
	if (length > 1u << 24 || (size && length > size))
		return fail(j, XFLASH_TOO_LARGE, size);
	return true;
}

static bool erase(job_t *j, uint32_t length)
{
	const uint8_t status = read_register(CMD_READ_SR);
	if (status & SR_PROTECT)
		return fail(j, XFLASH_PROTECTED, status);
	LOG(j, "%lu KB siliniyor\n", (unsigned long)((length + BLOCK - 1) / BLOCK * 64));
	for (uint32_t a = 0; a < length; a += BLOCK) {
		write_enable();
		command_at(CMD_ERASE_64K, a, NULL, NULL, 0);
		if (!wait_ready(j, a, 2000, 10000000) || !advance(j, 3 * BLOCK))
			return false;
	}
	return true;
}

static bool write(job_t *j, const uint8_t *data, uint32_t length)
{
	LOG(j, "%lu bayt yazılıyor\n", (unsigned long)length);
	for (uint32_t a = 0; a < length; a += PAGE) {
		const uint32_t n = length - a < PAGE ? length - a : PAGE;
		uint32_t i = 0;
		while (i < n && data[a + i] == 0xFF)
			i++;
		if (i < n) { /* An erased cell is 0xFF already. */
			write_enable();
			command_at(CMD_PROGRAM, a, data + a, NULL, n);
			if (!wait_ready(j, a, 50, 1000000))
				return false;
		}
		if (!advance(j, 3 * n))
			return false;
	}
	return true;
}

static bool compare(job_t *j, const uint8_t *data, uint32_t length)
{
	uint8_t block[CHUNK];
	LOG(j, "Karşılaştırılıyor\n");
	for (uint32_t a = 0; a < length; a += CHUNK) {
		const uint32_t n = length - a < CHUNK ? length - a : CHUNK;
		command_at(CMD_READ, a, NULL, block, n);
		for (uint32_t i = 0; i < n; i++) {
			if (block[i] == data[a + i])
				continue;
			LOG(j, "Fark: adres %06lX, dosyada %02X, flash'ta %02X\n", (unsigned long)(a + i), data[a + i], block[i]);
			return fail(j, XFLASH_MISMATCH, a + i);
		}
		if (!advance(j, n))
			return false;
	}
	return true;
}

/* A design that reads its flash with four lines needs the two extra ones
 * switched on in the flash. The setting is permanent, as with Vivado. */
static void enable_four_lines(job_t *j, uint8_t maker)
{
	const bool in_status = maker == 0xC2 || maker == 0x9D; /* Bit 6 of the status register */
	const bool in_second = maker == 0xEF || maker == 0xC8 || maker == 0x01; /* Bit 1 of the next one */
	const uint8_t where = in_status ? CMD_READ_SR : CMD_READ_SR2, bit = in_status ? 0x40 : 0x02;
	if (!in_status && !in_second) {
		if (maker != 0x20) /* Micron has no such setting. */
			LOG(j, "Uyarı: tasarım flash'ı 4 hattan okuyor, bu flash'ta ayarı denetlenemedi\n");
		return;
	}
	for (int way = 0; way < 2 && !(read_register(where) & bit); way++) {
		uint8_t c[3] = {CMD_WRITE_SR, read_register(CMD_READ_SR) & ~0x03, 0};
		uint32_t count = 2;
		if (in_status) {
			c[1] |= bit;
		} else if (way == 0) {
			c[2] = read_register(CMD_READ_SR2) | bit;
			count = 3;
		} else { /* Newer ones write the second register with its own command. */
			c[0] = CMD_WRITE_SR2;
			c[1] = read_register(CMD_READ_SR2) | bit;
		}
		write_enable();
		spi(c, count, NULL, NULL, 0);
		if (!wait_ready(j, 0, 1000, 2000000))
			return;
		LOG(j, "Flash'ın 4 hatlı okuması açıldı\n");
	}
}

/* JPROGRAM makes the FPGA read its flash again. At its slowest it does so with
 * one line and half of the nominal 3 MHz. */
static bool start_from_flash(job_t *j, uint32_t length)
{
	const uint32_t limit_ms = 3000 + length / 1024 * 8 * 1024 / 1500;
	LOG(j, "FPGA flash'tan başlatılıyor\n");
	instruction(IR_JPROGRAM);
	instruction(IR_NOOP);
	for (uint32_t ms = 0; ms < limit_ms; ms += 50) {
		jtag_delay_us(50000);
		if (instruction(IR_NOOP) & IR_DONE)
			return true;
	}
	return fail(j, XFLASH_NO_START, 0);
}

static bool work(job_t *j, xflash_action_t action, const uint8_t *program)
{
	player_header_t h;
	uint8_t id[3];
	memcpy(&h, program, sizeof(h));
	if (h.kind != PLAYER_XFLASH || h.data_len == 0)
		return fail(j, XFLASH_BAD_FILE, 0);
	const uint8_t *data = program + h.data;
	const uint32_t length = h.data_len, blocks = (length + BLOCK - 1) / BLOCK;
	j->work = length + (action == XFLASH_PROGRAM ? 3 * length + 3 * blocks * BLOCK : 0);

	if (!load_bridge(j, program) || !find_flash(j, length, id))
		return false;
	if (action == XFLASH_PROGRAM && (!erase(j, length) || !write(j, data, length)))
		return false;
	if (!compare(j, data, length))
		return false;
	if (h.ram_bits & 1)
		enable_four_lines(j, id[0]);
	return start_from_flash(j, length);
}

xflash_result_t xflash_run(xflash_action_t action, const uint8_t *program, const player_callbacks_t *cb)
{
	job_t j = {.cb = cb, .percent = -1};
	work(&j, action, program);
	jtag_goto(JTAG_ST_RESET);
	return j.result;
}

const char *xflash_error_text(const xflash_result_t *r)
{
	switch (r->error) {
	case XFLASH_OK: return "Başarılı";
	case XFLASH_BAD_FILE: return "Dosya bozuk";
	case XFLASH_BRIDGE: return "Köprü yüklenemedi";
	case XFLASH_NOT_FOUND: return "Flash bulunamadı";
	case XFLASH_TOO_LARGE: return "Dosya flash'a sığmıyor";
	case XFLASH_PROTECTED: return "Flash yazma korumalı";
	case XFLASH_TIMEOUT: return "Flash yanıt vermiyor";
	case XFLASH_MISMATCH: return "Doğrulama başarısız";
	case XFLASH_CANCELLED: return "İptal edildi";
	case XFLASH_NO_START: return "FPGA flash'tan başlamadı";
	}
	return "Bilinmeyen hata";
}
