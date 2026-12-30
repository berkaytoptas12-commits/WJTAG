/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tap_sim.h"
#include "xilinx_sim.h"

static xilinx_sim_state_t st;
static uint32_t idcode;

#ifndef SIM_SPI_ELSEWHERE
bool sim_spi_owns_pins;
uint32_t sim_spi_khz, sim_spi_max_khz = 40000, sim_total_us;
uint64_t sim_spi_bits;
#endif

#define PROBLEM(...) do { if (!st.problem[0]) snprintf(st.problem, sizeof(st.problem), __VA_ARGS__); } while (0)

/* --- Configuration packets ------------------------------------------------------ */

static bool synced, started;
static uint32_t window, bit_count, left, reg, answer, byte_now, byte_bits, start_clocks;
static bool reading, booting, boot_armed, is_bridge;
static uint32_t bspi;
static uint64_t boot_at, flash_ready_at; /* us */
static uint32_t crc;
static uint64_t cleared_at;  /* us */
#ifdef SIM_SPI_ELSEWHERE
extern uint32_t sim_total_us;
#endif

/* CRC-32C over 32 data bits and 5 bits of register address, as the FPGA does. */
static uint32_t next_crc(uint32_t address, uint32_t data, uint32_t before)
{
	uint64_t value = (uint64_t)address << 32 | data, c = before;
	for (int i = 0; i < 37; i++, value >>= 1) {
		if ((value ^ c) & 1) c ^= (uint64_t)0x82F63B78 << 1;
		c >>= 1;
	}
	return c;
}

static uint32_t status_word(void)
{
	return (st.done ? 1u << 4 | 1u << 5 | 1u << 6 | 1u << 7 | 1u << 13 | 1u << 14 : 0) | 1u << 11 | (st.crc_error ? 0 : 1u << 12) | (st.id_error ? 1u << 15 : 0) | 5u << 8 | st.crc_error;
}

static void config_word(uint32_t w)
{
	if (left > 0) {
		left--;
		if (st.done) { if (reg == 4 && (w & 31) == 13) synced = false; return; } /* Only the status is read then. */
		if (reg == 0) { if (w == crc) st.crc_checks++; else st.crc_error = true; crc = 0; return; }
		crc = next_crc(reg, w, crc);
		if (reg == 4 && (w & 31) == 7) crc = 0;
		if (reg == 2) st.frame_words++;
		if (reg == 31) bspi = w;
		if (reg == 12 && (w ^ idcode) & 0x0FFFFFFF) st.id_error = true;
		if (reg == 4 && (w & 31) == 5) { started = !st.id_error && !st.crc_error; start_clocks = 0; }
		if (reg == 4 && (w & 31) == 13) synced = false;
		return;
	}
	if (w >> 29 == 1) {
		reg = w >> 13 & 31;
		reading = (w >> 27 & 3) == 1;
		if (reading) { if (reg == 7) answer = status_word(); }
		else if ((w >> 27 & 3) == 2) left = w & 0x7FF;
	} else if (w >> 29 == 2) {
		if ((w >> 27 & 3) == 2) left = w & 0x07FFFFFF;
	} else {
		PROBLEM("bad packet %08x", w);
	}
}

static void config_bit(bool b)
{
	byte_now = byte_now << 1 | b;
	if (++byte_bits == 8) {
		const uint8_t c = byte_now;
		if (!st.done && !booting) { /* Not the status requests that follow. */
			st.hash = (st.hash ^ c) * 1099511628211ull;
			st.bytes++;
		}
		byte_bits = 0;
	}
	window = window << 1 | b;
	if (!synced) {
		if (window == 0xAA995566) { synced = true; bit_count = 0; left = 0; }
	} else if (++bit_count == 32) {
		bit_count = 0;
		config_word(window);
	}
}

/* --- SPI flash: Winbond W25Q32 ------------------------------------------------- */

static uint32_t spi_bits, spi_command, spi_address, spi_in;
static uint8_t spi_page[256];
static unsigned spi_length;
static bool write_enabled;

static bool has_sr2(void) { return st.flash_id[0] == 0xEF || st.flash_id[0] == 0xC8 || st.flash_id[0] == 0x01; }
static bool flash_busy(void) { return sim_total_us < flash_ready_at; }

static bool four_lines_on(void)
{
	return st.flash_id[0] == 0x20 || (has_sr2() ? st.sr2 & 2 : st.sr1 & 0x40);
}

static bool spi_out(void)
{
	if (spi_bits < 8) return true;
	const uint32_t n = spi_bits - 8;
	if (spi_command == 0x9F) return st.flash_id[n / 8 % 3] >> (7 - n % 8) & 1;
	if (spi_command == 0x05) return (st.sr1 | (write_enabled ? 2 : 0) | flash_busy()) >> (7 - n % 8) & 1;
	if (spi_command == 0x35) return st.sr2 >> (7 - n % 8) & 1;
	if (spi_command == 0x03 && n >= 24) return st.flash[(spi_address + (n - 24) / 8) % XILINX_SIM_FLASH] >> (7 - (n - 24) % 8) & 1;
	return true;
}

static void spi_clock(bool mosi)
{
	spi_in = spi_in << 1 | mosi;
	spi_bits++;
	if (spi_bits == 8) {
		spi_command = spi_in & 0xFF;
		if (flash_busy() && spi_command != 0x05) PROBLEM("command %02x while the flash is busy", spi_command);
		if (spi_command == 0x35 && !has_sr2()) PROBLEM("command 35 means something else to this flash");
	}
	if (spi_bits == 32) spi_address = spi_in & 0xFFFFFF;
	if ((spi_command == 0x02 && spi_bits > 32 && spi_bits % 8 == 0) || ((spi_command == 0x01 || spi_command == 0x31) && spi_bits > 8 && spi_bits % 8 == 0))
		spi_page[spi_length++ % 256] = spi_in;
}

static void spi_deselect(void)
{
	const uint32_t a = spi_address % XILINX_SIM_FLASH;
	if (spi_bits == 0) return;
	if (spi_bits % 8) PROBLEM("%u bits are not whole bytes", spi_bits);
	if (spi_command == 0x06) write_enabled = true;
	if (spi_command == 0x02 && spi_length > 0) {
		if (!write_enabled) PROBLEM("page program without write enable");
		if ((a & 255) + spi_length > 256) PROBLEM("page program beyond the page: %x", a);
		for (unsigned i = 0; !(st.sr1 & 0x1C) && i < spi_length && i < 256; i++) {
			uint8_t *c = &st.flash[(a & ~255u) | ((a + i) & 255)];
			if (*c != 0xFF) PROBLEM("cell not erased: %x", a + i);
			*c &= spi_page[i];
			if ((int32_t)(a + i) == st.bad_cell) *c ^= 0x40;
		}
		st.pages++;
		write_enabled = false;
		flash_ready_at = sim_total_us + 400;
	}
	if (spi_command == 0xD8 || spi_command == 0x20 || spi_command == 0xC7) {
		const uint32_t n = spi_command == 0xD8 ? 65536 : spi_command == 0x20 ? 4096 : XILINX_SIM_FLASH;
		if (!write_enabled) PROBLEM("erase without write enable");
		if (!(st.sr1 & 0x1C)) memset(st.flash + (a & ~(n - 1)), 0xFF, n);
		st.erases++;
		write_enabled = false;
		flash_ready_at = sim_total_us + 150000;
	}
	if ((spi_command == 0x01 || spi_command == 0x31) && spi_length > 0) {
		if (!write_enabled) PROBLEM("register write without write enable");
		if (spi_command == 0x31) { if (st.own_sr2_command) st.sr2 = spi_page[0]; else PROBLEM("command 31 is unknown to this flash"); }
		else {
			st.sr1 = spi_page[0] & 0xFC;
			if (spi_length > 1 && !has_sr2()) PROBLEM("second register byte for a flash without one");
			if (spi_length > 1 && !st.own_sr2_command) st.sr2 = spi_page[1];
		}
		write_enabled = false;
		flash_ready_at = sim_total_us + 10000;
	}
	spi_bits = spi_command = spi_address = spi_length = 0;
}

/* The FPGA as master of its flash. */
static void boot(void)
{
	boot_armed = false;
	booting = true;
	bspi = 0;
	for (uint32_t i = 0; i < XILINX_SIM_FLASH && !started && !st.id_error && !st.crc_error; i++) {
		for (int b = 7; b >= 0; b--) config_bit(st.flash[i] >> b & 1);
		if ((bspi & 0xFF) == 0x6B && !four_lines_on()) break; /* Reads nonsense from here on. */
	}
	booting = false;
	if (started) { st.done = st.booted = true; started = is_bridge = false; }
}

/* --- JTAG ------------------------------------------------------------------------ */

enum { TLR, RTI, SEL_DR, CAP_DR, SH_DR, EX1_DR, PAU_DR, EX2_DR, UPD_DR, SEL_IR, CAP_IR, SH_IR, EX1_IR, PAU_IR, EX2_IR, UPD_IR };
static const uint8_t next[16][2] = {{RTI, TLR}, {RTI, SEL_DR}, {CAP_DR, SEL_IR}, {SH_DR, EX1_DR}, {SH_DR, EX1_DR}, {PAU_DR, UPD_DR}, {PAU_DR, EX2_DR}, {SH_DR, UPD_DR},
	{RTI, SEL_DR}, {CAP_IR, TLR}, {SH_IR, EX1_IR}, {SH_IR, EX1_IR}, {PAU_IR, UPD_IR}, {PAU_IR, EX2_IR}, {SH_IR, UPD_IR}, {RTI, SEL_DR}};
static unsigned state, ir = 9, ir_shift;
static uint32_t dr;
static bool pin_level[4] = {true, true, true, true}, tdo = true, bridge_bit;
static int bridge;           /* -1: waits for the marker, then counts 32 length bits, then data. */
static uint32_t bridge_left;

static uint32_t reversed(uint32_t v)
{
	uint32_t r = 0;
	for (int i = 0; i < 32; i++) r |= (v >> i & 1) << (31 - i);
	return r;
}

void xilinx_sim_reset(uint32_t id, bool with_flash)
{
	free(st.flash);
	memset(&st, 0, sizeof(st));
	idcode = id;
	st.clear_us = 5000;
	st.bad_cell = -1;
	memcpy(st.flash_id, "\xEF\x40\x16", 3);
	flash_ready_at = 0; write_enabled = boot_armed = false;
	if (with_flash) {
		st.flash = malloc(XILINX_SIM_FLASH);
		for (uint32_t i = 0; i < XILINX_SIM_FLASH; i++) st.flash[i] = i * 13;
	}
	state = TLR; ir = 9; synced = started = false;
}

xilinx_sim_state_t *xilinx_sim_state(void) { return &st; }

static void shift_dr(bool tdi)
{
	if (ir == 5) { if (sim_total_us < cleared_at) PROBLEM("data before the FPGA is cleared"); boot_armed = false; config_bit(tdi); dr = 0; return; }
	if (ir == 2 && st.done && is_bridge && st.flash) {
		dr = bridge_bit;
		if (bridge < 0) { if (tdi) { bridge = 0; bridge_left = 0; } }
		else if (bridge < 32) { bridge_left = bridge_left << 1 | tdi; if (++bridge == 32) bridge_left++; }
		else if (bridge_left > 0) { bridge_bit = spi_out(); dr = bridge_bit; spi_clock(tdi); if (--bridge_left == 0) spi_deselect(); }
		return;
	}
	if (ir == 9 || ir == 4) dr = dr >> 1 | (uint32_t)tdi << 31;
	else dr = tdi;                      /* BYPASS */
}

static void rising_edge(void)
{
	const bool tms = pin_level[1], tdi = pin_level[2];
	if (state == SH_DR) shift_dr(tdi);
	if (state == SH_IR) ir_shift = ir_shift >> 1 | (unsigned)tdi << 5;
	if (state == RTI && started && ++start_clocks >= 12) { st.done = is_bridge = true; started = false; }
	if (boot_armed && sim_total_us >= boot_at) boot();
	state = next[state][tms];
	if (state == TLR) ir = 9;
	if (state == CAP_IR) ir_shift = 1 | (sim_total_us >= cleared_at && !st.crc_error ? 1u << 4 : 0) | (unsigned)st.done << 5;
	if (state == CAP_DR) { dr = ir == 9 ? idcode : ir == 4 ? reversed(answer) : 0; bridge = -1; bridge_bit = false; }
	if (state == UPD_IR) {
		ir = ir_shift;
		if (ir == 11) { st.programs++; st.done = st.id_error = st.crc_error = synced = started = false; st.crc_checks = 0; crc = 0; cleared_at = sim_total_us + st.clear_us; st.booted = false; if (flash_busy()) PROBLEM("restart while the flash is busy"); boot_armed = st.flash && !st.jtag_mode_only; boot_at = cleared_at + 700000; st.bytes = st.frame_words = 0; st.hash = 1469598103934665603ull; byte_bits = 0; window = 0; }
	}
}

void sim_pins(int tck, int tms, int tdi, int trst)
{
	if (tms >= 0) pin_level[1] = tms;
	if (tdi >= 0) pin_level[2] = tdi;
	(void)trst;                         /* These chips have no TRST. */
	if (tck < 0 || !!tck == pin_level[0]) return;
	pin_level[0] = tck;
	if (tck) rising_edge();
	else tdo = state == SH_DR ? dr & 1 : state == SH_IR ? ir_shift & 1 : true;
}

bool sim_tdo(void) { return tdo; }
