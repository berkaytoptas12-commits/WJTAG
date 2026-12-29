/* SPDX-License-Identifier: MIT */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stm32_sim.h"

static stm32_sim_config_t cfg;
static stm32_sim_state_t st;
static uint64_t now_ns;              /* One clock edge pair is 500 ns: 2 MHz. */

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
static bool m0, f0f3;
static uint32_t dhcsr, demcr, cr, ar, sr;
static int key_step;
static bool locked, locked_out;
static uint64_t busy_until, stall_until;
static uint32_t half_word_pair;      /* L4: first word of a double word. */
static bool pair_open;
static uint32_t pair_address;
static bool nrst = true;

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
	case F1: return f0f3 ? 0x03FFFF00 : 0x03FFFFFC;
	case F4: return cfg.dev_id == 0x449 ? 0xC0FFAAFD : cfg.dev_id == 0x451 ? 0xFFFFAAFD : 0x0FFFAAED;
	default: return cfg.dev_id == 0x467 ? 0xDFFFE1AA : 0xFFEFF8AA;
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
	m0 = d == 0x444 || d == 0x445 || d == 0x440 || d == 0x448 || d == 0x442 || d == 0x456 || d == 0x460 || d == 0x466 || d == 0x467;
	f0f3 = d == 0x444 || d == 0x445 || d == 0x440 || d == 0x448 || d == 0x442 || d == 0x422 || d == 0x432 || d == 0x438 || d == 0x439 || d == 0x446;
	family = f0f3 || d == 0x410 || d == 0x412 || d == 0x414 || d == 0x418 || d == 0x420 || d == 0x428 ? F1 :
		 d == 0x411 || d == 0x413 || d == 0x419 || d == 0x421 || d == 0x423 || d == 0x431 || d == 0x433 || d == 0x434 ||
		 d == 0x441 || d == 0x458 || d == 0x463 || d == 0x449 || d == 0x451 || d == 0x452 ? F4 : L4;
	dhcsr = demcr = 0;
	nrst = true;
	busy_until = stall_until = 0;
	system_reset();
	st.resets = 0;
}

stm32_sim_state_t *stm32_sim_state(void) { return &st; }

static bool busy(void) { return now_ns < busy_until; }
/* An access to the flash during a flash operation holds the bus until that is
 * done. The registers can always be read. */
static void stall(void) { if (busy()) stall_until = busy_until; }
static void start_busy(uint32_t us) { busy_until = (busy() ? busy_until : now_ns) + us * 1000ull; }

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
		const uint32_t page = d == 0x410 || d == 0x412 || d == 0x420 || d == 0x444 || d == 0x445 || d == 0x440 ? 1024 : 2048;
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
		const bool dual = ((d == 0x415 || d == 0x461) && (cfg.flash_kb == 1024 || o >> 21 & 1)) || (d == 0x467 && o >> 21 & 1) || (d == 0x469 && o >> 22 & 1);
		const uint32_t page = d == 0x469 && !dual ? 4096 : 2048, bker = d == 0x467 ? 13 : 11;
		if (cr & (1u << 2 | 1u << 15)) {
			if (dual && (cr & (1u << 2 | 1u << 15)) != (1u << 2 | 1u << 15)) violation("L4: only one bank erased");
			erase(0, size);
			return;
		}
		if (!(cr & 2)) { violation("L4: STRT without PER"); return; }
		const uint32_t n = cr >> 3 & (d == 0x467 ? 0x3FF : 0xFF), second = cr >> bker & 1;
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
	const bool readout = family == F1 ? !(option() & (f0f3 ? 6 : 2)) : (family == F4 ? option() >> 8 & 0xFF : option() & 0xFF) == 0xAA;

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
		const uint32_t busy_bit = family == F1 ? 1 : cfg.dev_id == 0x467 ? 1u << 17 : 1u << 16;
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
	const uint32_t size_at = family == L4 ? 0x1FFF75E0 : family == F1 ? (f0f3 ? 0x1FFFF7CC : 0x1FFFF7E0) :
		cfg.dev_id == 0x452 ? 0x1FF07A22 : f7 ? 0x1FF0F442 : 0x1FFF7A22;
	*v = 0;
	a &= ~3u; /* The reader picks its part of the word. */
	if (a == 0xE000ED00) *v = m0 ? (family == L4 ? 0x410CC601 : 0x410CC200) : f7 ? 0x411FC271 :
		family == F1 && !f0f3 ? 0x411FC231 : cfg.dev_id == 0x411 ? 0x412FC230 : 0x410FC241;
	else if (a == (m0 ? 0x40015800 : 0xE0042000)) *v = 0x10000000 | cfg.dev_id;
	else if (a == (size_at & ~3u)) *v = size_at & 2 ? cfg.flash_kb << 16 | 0x5555 : 0x55550000 | cfg.flash_kb;
	else if (a >= 0x20000000 && a < 0x20001000) memcpy(v, ram + (a & 0xFFC), 4);
	else return a >= 0xE0000000 || (a >= 0x40000000 && a < 0x60000000) || (a >= 0x1FF00000 && a < 0x20000000);
	return true;
}

/* --- Debug port --------------------------------------------------------------- */

static bool selected, sticky, need_idr;
static uint32_t ctrl, dp_select, csw, tar, posted;

static void ap_access(bool write, uint32_t reg, uint32_t *v)
{
	uint32_t data = 0;
	if (dp_select >> 24) { if (!write) { *v = posted; posted = 0; } return; }   /* Only one memory port. */
	if ((dp_select & 0xF0) == 0xF0) { if (!write) { *v = posted; posted = reg == 0xC ? (m0 ? 0x04770031 : 0x24770011) : reg == 8 ? 0xE00FF003 : 0; } return; }
	if ((dp_select & 0xF0) == 0x10) { /* Banked data */
		const uint32_t a = (tar & ~15u) + reg;
		if (write) data = *v;
		if (!bus(write, a, 4, &data)) sticky = true;
		if (!write) { *v = posted; posted = data; }
		return;
	}
	/* No packed transfers. The debugger finds out by reading CSW back. */
	if (reg == 0) { if (write) csw = (*v >> 4 & 3) == 2 ? *v & ~0x30u : *v; else { *v = posted; posted = csw | 0x40; } return; }
	if (reg == 4) { if (write) tar = *v; else { *v = posted; posted = tar; } return; }
	if (reg != 0xC) return;
	const unsigned bytes = 1u << (csw & 7);
	if (bytes > 4 || tar % bytes) { violation("bad access size or address"); sticky = true; return; }
	if (write) data = *v;
	if (!bus(write, tar, bytes, &data)) sticky = true;
	if (!write) { *v = posted; posted = data; }
	if ((csw >> 4 & 3) == 1) tar = (tar & ~1023u) | ((tar + bytes) & 1023);
}

static uint32_t request;
static uint32_t value;

/* Returns the acknowledge bits. For reads, value is ready afterwards. */
static uint32_t transaction_start(void)
{
	const bool ap = request >> 1 & 1, read = request >> 2 & 1;
	const uint32_t reg = (request >> 3 & 3) << 2;
	st.transactions++;
	if (cfg.noise_after >= 0 && st.transactions == (uint32_t)cfg.noise_after) return 5;
	if (need_idr && !(read && !ap && reg == 0)) { violation("first access is not DPIDR"); return 7; }
	need_idr = false;
	if (ap && (ctrl & 0x50000000) != 0x50000000) { violation("AP access without power"); sticky = true; }
	if (sticky && (ap || (read && reg == 0xC))) return 4;
	if (now_ns < stall_until && (ap || (read && reg == 0xC))) { st.waits++; return 2; }
	if (read) {
		if (ap) ap_access(false, reg, &value);
		else value = reg == 0 ? (m0 ? 0x0BB11477 : 0x2BA01477) : reg == 4 ? (ctrl | (ctrl & 0x50000000) << 1 | (sticky ? 0x20 : 0)) : reg == 0xC ? posted : 0;
	}
	return 1;
}

static void transaction_write(void)
{
	const bool ap = request >> 1 & 1;
	const uint32_t reg = (request >> 3 & 3) << 2;
	if (ap) ap_access(true, reg, &value);
	else if (reg == 0) { if (value & 0x1E) sticky = false; }
	else if (reg == 4) ctrl = value & 0x50000F00;
	else if (reg == 8) dp_select = value;
}

/* --- Pins ----------------------------------------------------------------------- */

static enum { IDLE, REQUEST, ACK, DATA_OUT, TURN_IN, DATA_IN, TURN_END, LOST } phase = LOST;
static unsigned count, ones;
static uint32_t ack, history;
static bool clock_level = true, host_drives = true, host_level = true, target_drives, target_level;

static bool powered(void) { return cfg.dev_id != 0 && !(cfg.swd_off && nrst && st.running); }

bool sim_swd_read(void) { return host_drives ? host_level : target_drives ? target_level : true; }
void sim_swd_level(bool l) { host_level = l; }
void sim_swd_drive(bool d) { host_drives = d; }
uint32_t sim_swd_time_us(void) { return now_ns / 1000; }
void sim_swd_wait_us(uint32_t us) { now_ns += us * 1000ull; }

void sim_swd_nrst(bool level)
{
	if (cfg.nrst_open || level == nrst) return;
	nrst = level;
	if (level) system_reset();
	else { st.running = false; dhcsr &= ~(1u << 17); }
}

static void rising_edge(void)
{
	const bool in = sim_swd_read();
	if (host_drives && target_drives) violation("both sides drive SWDIO");
	history = history << 1 | in;
	if (!powered()) { phase = LOST; selected = false; target_drives = false; ones = 0; return; }
	ones = in && !target_drives ? ones + 1 : 0;
	if (ones >= 50) { phase = LOST; if (selected) { phase = IDLE; need_idr = true; } return; }
	if (!selected && host_drives) {   /* 0xE79E, first bit sent is bit 0. */
		uint32_t w = 0;
		for (int i = 0; i < 16; i++) w |= (history >> i & 1) << (15 - i);
		if (w == 0xE79E) selected = true;
		return;
	}
	switch (phase) {
	case IDLE:
		if (in) { request = 1; count = 1; phase = REQUEST; }
		break;
	case REQUEST:
		request |= in << count++;
		if (count < 8) break;
		if ((request >> 6 & 3) != 2 || (unsigned)__builtin_parity(request >> 1 & 15) != (request >> 5 & 1)) { phase = LOST; break; }
		phase = ACK; count = 0;
		break;
	case ACK:
		if (count == 0) {
			if (host_drives) violation("no turnaround after a request");
			ack = transaction_start();
			if (ack == 7) { phase = LOST; break; }
			target_drives = true;
		}
		if (count < 3) { target_level = ack >> count++ & 1; break; }
		count = 0;
		if (ack == 1 && (request & 4)) { phase = DATA_OUT; target_level = value & 1; count = 1; }
		else if (ack == 1) { phase = DATA_IN; value = 0; target_drives = false; count = 100; }
		else { target_drives = false; phase = ack == 5 ? LOST : TURN_END; }
		break;
	case DATA_OUT:
		if (count < 32) target_level = value >> count++ & 1;
		else if (count++ == 32) target_level = __builtin_parity(value);
		else { target_drives = false; phase = TURN_END; }
		break;
	case DATA_IN:
		if (count == 100) { count = 0; break; }  /* Turnaround */
		if (!host_drives) violation("host does not drive its data");
		if (count < 32) { value |= (uint32_t)in << count++; break; }
		if ((unsigned)__builtin_parity(value) != in) violation("bad parity");
		else transaction_write();
		phase = IDLE;
		break;
	case TURN_END:
		phase = IDLE;
		break;
	default:
		break;
	}
}

void sim_swd_clock(bool level)
{
	if (level && !clock_level) { now_ns += 500; rising_edge(); }
	clock_level = level;
}
