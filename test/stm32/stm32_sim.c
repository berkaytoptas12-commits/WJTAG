/* SPDX-License-Identifier: MIT */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stm32_sim.h"
#include "tap_sim.h"

static stm32_sim_config_t cfg;
static stm32_sim_state_t st;
static uint64_t edges;
extern uint32_t sim_total_us;        /* All delays, see test/fpga/host. */
static uint64_t now(void) { return edges * 200 + sim_total_us * 1000ull; } /* TCK: 5 MHz */

static void violation(const char *format, ...)
{
	if (st.violation)
		return;
	st.violation = true;
	va_list a;
	va_start(a, format);
	vsnprintf(st.problem, sizeof(st.problem), format, a);
	va_end(a);
}

/* --- Chip ------------------------------------------------------------------- */

enum { F1, F4, L4 };
static int family;
static bool f3;
static uint32_t dhcsr, demcr, cr, ar, sr;
static int key_step;
static bool locked, locked_out;
static uint64_t busy_until, stall_until;
static uint32_t half_word_pair;      /* L4: first word of a double word. */
static bool pair_open;
static uint32_t pair_address;
static bool nrst = true;
static void go_to_reset(void);
static bool sticky;
static uint32_t ctrl, dp_select, csw, tar, result;

static bool halted(void) { return dhcsr >> 17 & 1; }

static void system_reset(void)
{
	st.resets++;
	locked = true; locked_out = false; key_step = 0;
	cr = 0; sr = 0; pair_open = false;
	if ((dhcsr & 1) && (demcr & 1))
		dhcsr |= 1u << 17 | 2;
	else
		dhcsr &= ~(1u << 17 | 2);
	st.running = !halted();
}

static uint32_t option_default(void)
{
	switch (family) {
	case F1: return f3 ? 0x03FFFF00 : 0x03FFFFFC;
	case F4: return cfg.dev_id == 0x449 ? 0xC0FFAAFD : cfg.dev_id == 0x451 ? 0xFFFFAAFD : 0x0FFFAAED;
	default: return 0xFFEFF8AA;
	}
}

static uint32_t option(void) { return cfg.option ? cfg.option : option_default(); }

void stm32_sim_reset(const stm32_sim_config_t *c)
{
	cfg = *c;
	free(st.flash);
	memset(&st, 0, sizeof(st));
	st.flash = malloc(cfg.flash_kb * 1024 + 8);
	/* An old program. */
	for (uint32_t i = 0; i < cfg.flash_kb * 1024; i++)
		st.flash[i] = i * 7 ^ i >> 8;
	const uint16_t d = cfg.dev_id;
	f3 = d == 0x422 || d == 0x432 || d == 0x438 || d == 0x439 || d == 0x446;
	family = f3 || d == 0x410 || d == 0x412 || d == 0x414 || d == 0x418 || d == 0x420 || d == 0x428 ? F1 :
		 d == 0x411 || d == 0x413 || d == 0x419 || d == 0x421 || d == 0x423 || d == 0x431 || d == 0x433 || d == 0x434 ||
		 d == 0x441 || d == 0x458 || d == 0x463 || d == 0x449 || d == 0x451 || d == 0x452 ? F4 : L4;
	dhcsr = demcr = 0;
	nrst = true;
	busy_until = stall_until = 0;
	system_reset();
	st.resets = 0;
	sticky = false; ctrl = dp_select = csw = tar = result = 0;
	go_to_reset();
}

stm32_sim_state_t *stm32_sim_state(void) { return &st; }

static bool busy(void) { return now() < busy_until; }
/* An access to the flash during a flash operation holds the bus until that is
 * done. The registers can always be read. */
static void stall(void) { if (busy()) stall_until = busy_until; }
static void start_busy(uint32_t us) { busy_until = (busy() ? busy_until : now()) + us * 1000ull; }

/* Address to offset in the array; the two halves of a small G47x have a gap. */
static bool flash_offset(uint32_t address, uint32_t *offset)
{
	uint32_t o = address - 0x08000000, size = cfg.flash_kb * 1024;
	if (cfg.dev_id == 0x469 && (option() & 1u << 22) && o >= 0x40000)
		o = o - 0x40000 < size / 2 ? o - 0x40000 + size / 2 : size;
	else if (cfg.dev_id == 0x469 && (option() & 1u << 22) && o >= size / 2)
		return false;
	*offset = o;
	return address >= 0x08000000 && o < size;
}

static void erase(uint32_t offset, uint32_t length)
{
	const uint32_t size = cfg.flash_kb * 1024;
	if (offset >= size || length > size - offset) {
		violation("erase outside the flash: %x, %x", offset, length);
		return;
	}
	if (cfg.protected_at >= 0 && (uint32_t)cfg.protected_at >= offset && (uint32_t)cfg.protected_at < offset + length) {
		sr |= 1u << 4;
		return;
	}
	memset(st.flash + offset, 0xFF, length);
	if (st.erases < STM32_SIM_ERASES) { st.erased[st.erases].offset = offset; st.erased[st.erases].length = length; }
	st.erases++;
	start_busy(length >= 65536 ? 400000 : 20000);
}

static void start_erase(void)
{
	const uint32_t size = cfg.flash_kb * 1024;
	if (family == F1) {
		const uint16_t d = cfg.dev_id;
		const uint32_t page = d == 0x410 || d == 0x412 || d == 0x420 ? 1024 : 2048;
		if ((cr & 6) == 2) erase((ar - 0x08000000) & ~(page - 1), page);
		else if ((cr & 6) == 4) erase(0, size);
		else violation("F1: STRT without PER or MER");
	} else if (family == F4) {
		const uint32_t unit = cfg.dev_id == 0x449 || cfg.dev_id == 0x451 ? 32768 : 16384;
		uint32_t n = cr >> 3 & 31, bank = 0;
		if (cr & 4) { erase(0, size); if (cfg.flash_kb == 2048 && unit == 16384 && !(cr & 1u << 15)) violation("F4: MER without MER1"); return; }
		if (!(cr & 2)) { violation("F4: STRT without SER"); return; }
		if (n >= 16) { bank = 1 << 20; n -= 16; if (cfg.flash_kb != 2048 || unit != 16384) violation("F4: no such sector"); }
		static const uint16_t at[] = {0, 1, 2, 3, 4, 8}, len[] = {1, 1, 1, 1, 4, 8};
		if (n < 5) erase(bank + at[n] * unit, len[n] * unit);
		else erase(bank + (n - 4) * 8 * unit, 8 * unit);
	} else {
		const uint32_t o = option(), d = cfg.dev_id;
		const bool dual = ((d == 0x415 || d == 0x461) && (cfg.flash_kb == 1024 || o >> 21 & 1)) || (d == 0x469 && o >> 22 & 1);
		const uint32_t page = d == 0x469 && !dual ? 4096 : 2048;
		if (cr & (1u << 2 | 1u << 15)) {
			if (dual && (cr & (1u << 2 | 1u << 15)) != (1u << 2 | 1u << 15)) violation("L4: only one bank erased");
			erase(0, size);
			return;
		}
		if (!(cr & 2)) { violation("L4: STRT without PER"); return; }
		const uint32_t n = cr >> 3 & 0xFF, second = cr >> 11 & 1;
		if (second && !dual) violation("L4: BKER with one bank");
		if (dual && n >= size / 2 / page) violation("L4: page %u beyond its bank", n);
		erase(second * size / 2 + n * page, page);
	}
}

static void program(uint32_t address, uint32_t value, unsigned bytes)
{
	uint32_t o;
	if (!flash_offset(address, &o)) { violation("write outside the flash: %08x", address); return; }
	if (locked || !(cr & 1)) { violation("write without PG: %08x", address); return; }
	if (cfg.protected_at >= 0 && (uint32_t)cfg.protected_at / 2048 == o / 2048) { sr |= 1u << 4; return; }
	st.writes++;
	if (family == F1) {
		if (bytes != 2 || address & 1) { violation("F1: not a half word"); return; }
		if (st.flash[o] != 0xFF || st.flash[o + 1] != 0xFF) { sr |= 1u << 2; violation("F1: cell not erased: %08x", address); return; }
		memcpy(st.flash + o, &value, 2);
		start_busy(52);
	} else if (family == F4) {
		if (bytes != 1u << (cr >> 8 & 3)) { sr |= 1u << 6; violation("F4: size and PSIZE differ"); return; }
		for (unsigned i = 0; i < bytes; i++) { const uint8_t b = value >> 8 * i; if (b & ~st.flash[o + i]) violation("F4: cell not erased: %08x", address); st.flash[o + i] &= b; }
		start_busy(16);
	} else {
		if (bytes != 4) { sr |= 1u << 6; violation("L4: not a word"); return; }
		if (!pair_open) {
			if (address & 7) { sr |= 1u << 5; violation("L4: double word starts at %08x", address); return; }
			half_word_pair = value; pair_address = address; pair_open = true;
			return;
		}
		pair_open = false;
		if (address != pair_address + 4) { sr |= 1u << 5; violation("L4: second word at %08x", address); return; }
		for (int i = -4; i < 4; i++) if (st.flash[(int)o + i] != 0xFF) { sr |= 1u << 3; violation("L4: cell not erased: %08x", address); return; }
		memcpy(st.flash + o - 4, &half_word_pair, 4);
		memcpy(st.flash + o, &value, 4);
		start_busy(85);
	}
	if (cfg.bad_cell >= 0 && (uint32_t)cfg.bad_cell / 8 == o / 8) st.flash[cfg.bad_cell] |= 0x10;
}

static void unlock(uint32_t v)
{
	if (locked_out || !locked) return;
	if (key_step == 0 && v == 0x45670123) key_step = 1;
	else if (key_step == 1 && v == 0xCDEF89AB) { locked = false; key_step = 0; }
	else { locked_out = true; violation("wrong flash key %08x", v); }
}

/* Returns false for a bus error. */
static bool bus(bool write, uint32_t a, unsigned bytes, uint32_t *v)
{
	static const uint32_t base[] = {0x40022000, 0x40023C00, 0x40022000};
	static const uint8_t keyr[] = {4, 4, 8}, srr[] = {0xC, 0xC, 0x10}, crr[] = {0x10, 0x10, 0x14}, opt[] = {0x1C, 0x14, 0x20};
	static uint8_t ram[4096];
	const uint32_t r = a - base[family];
	const bool halt = halted();
	const bool readout = family == F1 ? !(option() & (f3 ? 6 : 2)) : (family == F4 ? option() >> 8 & 0xFF : option() & 0xFF) == 0xAA;

	if (a >= 0x08000000 && a < 0x08000000 + 0x200000) {
		uint32_t o;
		if (!readout) return false;
		stall();
		if (write) {
			if (!halt) violation("write while the program runs");
			program(a, bytes == 2 ? *v >> (a & 2) * 8 & 0xFFFF : *v, bytes);
			return true;
		}
		if (!flash_offset(a, &o)) return false;
		memcpy(v, st.flash + (o & ~3u), 4);
		return true;
	}
	if (r < 0x80) {
		const uint32_t lock = family == F1 ? 1u << 7 : 1u << 31, start = family == F1 ? 1u << 6 : 1u << 16;
		const uint32_t busy_bit = family == F1 ? 1 : 1u << 16;
		if (!write) {
			*v = r == srr[family] ? sr | (busy() ? busy_bit : 0) : r == crr[family] ? cr | (locked ? lock : 0) : r == opt[family] ? option() : 0;
			return true;
		}
		if (r == keyr[family]) unlock(*v);
		else if (r == srr[family]) sr &= ~*v;
		else if (r == crr[family]) {
			if (locked) { if (!(*v & lock)) violation("CR written while locked"); return true; }
			if (busy()) violation("CR written while busy");
			if (*v & lock) { locked = true; cr = 0; return true; }
			cr = *v & ~start;
			if (*v & start) start_erase();
		} else if (family == F1 && r == 0x14) { if (locked || !(cr & 2)) violation("AR before PER"); ar = *v; }
		else if (r == opt[family] || r == 8 || r == 0xC) { st.option_touched = true; violation("option bytes touched"); }
		return true;
	}
	if (a == 0xE000EDF0) {
		if (!write) { *v = (dhcsr & 0x20003) | 1u << 16; return true; } /* Register transfers take no time. */
		if (*v >> 16 != 0xA05F) return true;
		dhcsr = (dhcsr & ~15u) | (*v & 15);
		if (!(dhcsr & 1)) dhcsr &= ~2u;
		if (dhcsr & 2) dhcsr |= 1u << 17; else dhcsr &= ~(1u << 17);
		if (st.running && halted()) st.running = false;
		else if (!halted()) st.running = true;
		return true;
	}
	if (a == 0xE000EDFC) { if (write) demcr = *v; else *v = demcr; return true; }
	if (a == 0xE000ED0C) { if (!write) *v = 0xFA050000; else if (*v >> 16 == 0x5FA && *v & 4) system_reset(); return true; }
	static uint32_t fp_ctrl;       /* Breakpoint unit: OpenOCD checks it. */
	if (a == 0xE0002000) { if (!write) *v = fp_ctrl | 0x260; else if (*v & 2) fp_ctrl = *v & 1; return true; }
	if (write) {
		if (a >= 0x20000000 && a < 0x20001000) { memcpy(ram + (a & 0xFFC), v, 4); return true; }
		return a >= 0xE0000000 || (a >= 0x40000000 && a < 0x60000000);
	}
	const bool f7 = cfg.dev_id == 0x449 || cfg.dev_id == 0x451 || cfg.dev_id == 0x452;
	const uint32_t size_at = family == L4 ? 0x1FFF75E0 : family == F1 ? (f3 ? 0x1FFFF7CC : 0x1FFFF7E0) :
		cfg.dev_id == 0x452 ? 0x1FF07A22 : f7 ? 0x1FF0F442 : 0x1FFF7A22;
	*v = 0;
	a &= ~3u; /* The reader picks its part of the word. */
	if (a == 0xE000ED00) *v = f7 ? 0x411FC271 :
		family == F1 && !f3 ? 0x411FC231 : cfg.dev_id == 0x411 ? 0x412FC230 : 0x410FC241;
	else if (a == 0xE0042000) *v = 0x10000000 | cfg.dev_id;
	else if (a == (size_at & ~3u)) *v = size_at & 2 ? cfg.flash_kb << 16 | 0x5555 : 0x55550000 | cfg.flash_kb;
	else if (a >= 0x20000000 && a < 0x20001000) memcpy(v, ram + (a & 0xFFC), 4);
	else return a >= 0xE0000000 || (a >= 0x40000000 && a < 0x60000000) || (a >= 0x1FF00000 && a < 0x20000000);
	return true;
}

/* --- Debug port --------------------------------------------------------------- */

static uint32_t ap_access(bool write, uint32_t reg, uint32_t v)
{
	if (dp_select >> 24) return 0;   /* Only one memory port. */
	if ((dp_select & 0xF0) == 0xF0) return reg == 0xC ? 0x24770011 : reg == 8 ? 0xE00FF003 : 0;
	if ((dp_select & 0xF0) == 0x10) { /* Banked data */
		if (!bus(write, (tar & ~15u) + reg, 4, &v)) sticky = true;
		return v;
	}
	/* No packed transfers. The debugger finds out by reading CSW back. */
	if (reg == 0) { if (write) csw = (v >> 4 & 3) == 2 ? v & ~0x30u : v; return csw | 0x40; }
	if (reg == 4) { if (write) tar = v; return tar; }
	if (reg != 0xC) return 0;
	const unsigned bytes = 1u << (csw & 7);
	if (bytes > 4 || tar % bytes) { violation("bad access size or address"); sticky = true; return 0; }
	if (!bus(write, tar, bytes, &v)) sticky = true;
	const uint32_t block = cfg.tar_block ? cfg.tar_block : 4096;
	if ((csw >> 4 & 3) == 1) tar = (tar & ~(block - 1)) | ((tar + bytes) & (block - 1));
	return v;
}

static void transaction(bool ap, uint64_t bits)
{
	const bool read = bits & 1;
	const uint32_t reg = (bits >> 1 & 3) << 2;
	uint32_t v = bits >> 3;
	st.transactions++;
	if (cfg.noise_in_data && st.transactions == (uint32_t)cfg.noise_after) v ^= 0x00200020;
	if (ap) {
		if ((ctrl & 0x50000000) != 0x50000000) { violation("AP access without power"); sticky = true; }
		result = sticky ? 0 : ap_access(!read, reg, v);
	} else if (read) {
		if (reg != 0xC) result = reg == 4 ? ctrl | (ctrl & 0x50000000) << 1 | (sticky ? 0x20 : 0) : reg == 8 ? dp_select : 0;
	} else if (reg == 4) {
		if (v & 0x20) sticky = false;
		ctrl = v & 0x50000F00;
	} else if (reg == 8) {
		dp_select = v;
	}
}

/* --- Pins: TDI -> boundary scan -> processor -> TDO ------------------------------ */

enum { TLR, RTI, SEL_DR, CAP_DR, SH_DR, EX1_DR, PAU_DR, EX2_DR, UPD_DR, SEL_IR, CAP_IR, SH_IR, EX1_IR, PAU_IR, EX2_IR, UPD_IR };
static const uint8_t next[16][2] = {{RTI, TLR}, {RTI, SEL_DR}, {CAP_DR, SEL_IR}, {SH_DR, EX1_DR}, {SH_DR, EX1_DR}, {PAU_DR, UPD_DR}, {PAU_DR, EX2_DR}, {SH_DR, UPD_DR},
	{RTI, SEL_DR}, {CAP_IR, TLR}, {SH_IR, EX1_IR}, {SH_IR, EX1_IR}, {PAU_IR, UPD_IR}, {PAU_IR, EX2_IR}, {SH_IR, UPD_IR}, {RTI, SEL_DR}};
static unsigned state = TLR, cpu_ir = 0xE, bs_ir = 1, ir_shift, cpu_length, bs_length;
static uint64_t cpu_dr, bs_dr;
static uint32_t tms_history;
static bool pin_level[4] = {true, true, true, true}, tdo = true, waiting;

#ifndef SIM_SPI_ELSEWHERE
bool sim_spi_owns_pins;
uint32_t sim_spi_khz, sim_spi_max_khz = 40000, sim_total_us;
uint64_t sim_spi_bits;
#endif

static bool jtag_on(void) { return cfg.dev_id != 0 && !cfg.swd_mode && !(cfg.jtag_off && nrst && st.running); }

static void go_to_reset(void) { state = TLR; cpu_ir = 0xE; bs_ir = 1; }

static void capture_dr(void)
{
	const bool f7 = cfg.dev_id == 0x449 || cfg.dev_id == 0x451 || cfg.dev_id == 0x452;
	cpu_length = 1; cpu_dr = 0; waiting = false;
	if (cpu_ir == 0xE) { cpu_length = 32; cpu_dr = f7 ? 0x5BA02477 : family == F1 && !f3 ? 0x3BA00477 : 0x4BA00477; }
	if (cpu_ir == 0xA || cpu_ir == 0xB) {
		cpu_length = 35;
		waiting = now() < stall_until; /* A flash cell in progress holds the bus. */
		if (waiting) st.waits++;
		cpu_dr = waiting ? 1 : (uint64_t)result << 3 | 2;
		if (!cfg.noise_in_data && cfg.noise_after >= 0 && st.transactions == (uint32_t)cfg.noise_after) { cpu_dr ^= 5; st.transactions++; }
	}
	if (cpu_ir == 0x8) cpu_length = 35;
	bs_length = bs_ir == 1 ? 32 : 1;
	bs_dr = bs_ir == 1 ? 0x06000041 | (uint32_t)cfg.dev_id << 12 : 0;
}

static void rising_edge(void)
{
	const bool tms = pin_level[1], tdi = pin_level[2];
	edges++;
	tms_history = tms_history << 1 | tms;
	if (cfg.swd_mode) {     /* 0xE73C, bit 0 first, after a line reset. */
		uint32_t w = 0;
		for (int i = 0; i < 16; i++) w |= (tms_history >> i & 1) << (15 - i);
		if (w == 0xE73C && tms_history >> 16 == 0xFFFF) { cfg.swd_mode = false; go_to_reset(); }
		return;
	}
	if (!jtag_on()) return;
	if (state == SH_DR) {
		cpu_dr = cpu_dr >> 1 | (bs_dr & 1) << (cpu_length - 1);
		bs_dr = bs_dr >> 1 | (uint64_t)tdi << (bs_length - 1);
	} else if (state == SH_IR) {
		ir_shift = ir_shift >> 1 | (unsigned)tdi << 8;
	}
	state = next[state][tms];
	switch (state) {
	case TLR: go_to_reset(); break;
	case CAP_DR: capture_dr(); break;
	case CAP_IR: ir_shift = 1 << 4 | 1; break;
	case UPD_IR: cpu_ir = ir_shift & 15; bs_ir = ir_shift >> 4 & 31; if (bs_ir != 31 && bs_ir != 1) violation("boundary scan instruction %x", bs_ir); break;
	case UPD_DR:
		if ((cpu_ir == 0xA || cpu_ir == 0xB) && !waiting) transaction(cpu_ir == 0xB, cpu_dr);
		if (cpu_ir == 0x8 && cpu_dr >> 3 & 1) stall_until = 0;
		break;
	default: break;
	}
}

void sim_pins(int tck, int tms, int tdi, int trst)
{
	if (tms >= 0) pin_level[1] = tms;
	if (tdi >= 0) pin_level[2] = tdi;
	if (trst >= 0) pin_level[3] = trst;
	if (!pin_level[3] && jtag_on()) go_to_reset();
	if (tck < 0 || !!tck == pin_level[0]) return;
	pin_level[0] = tck;
	if (tck) rising_edge();
	else tdo = state == SH_DR ? cpu_dr & 1 : state == SH_IR ? ir_shift & 1 : true;
}

bool sim_tdo(void) { return jtag_on() ? tdo : true; }

void stm32_sim_nrst(bool level)
{
	if (cfg.nrst_open || level == nrst) return;
	nrst = level;
	if (level) system_reset();
	else { st.running = false; dhcsr &= ~(1u << 17); }
	if (!level && cfg.jtag_off) go_to_reset();   /* The pins belong to JTAG again. */
}

uint32_t stm32_sim_time_us(void) { return now() / 1000; }
