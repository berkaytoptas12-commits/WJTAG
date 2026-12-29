/*
 * SPDX-License-Identifier: MIT
 */
#include <string.h>
#include "dap.h"
#include "jtag.h"
#include "stm32_port.h"

/* Instructions of the debug port, 4 bits. */
#define IR_ABORT     0x8
#define IR_DPACC     0xA
#define IR_APACC     0xB
#define IR_NONE      0x100

/* Register addresses */
#define DP_CTRL_STAT 0x4
#define DP_SELECT    0x8
#define DP_RDBUFF    0xC
#define AP_CSW       0x0
#define AP_TAR       0x4
#define AP_DRW       0xC

#define ACK_WAIT     1u          /* Something is still going on. */
#define ACK_OK       2u
#define STICKY       0x32u       /* Overrun, compare, error: written as 1 to clear. */
#define POWER_UP     0x50000000u /* System and debug power. */
#define POWER_READY  0xA0000000u
#define CSW_BASE     0x23000010u /* Privileged data access, increment by size. */
#define CSW_HALFWORD 1u
#define CSW_WORD     2u

#define TAR_BLOCK    1024u       /* The address increments within a block only. */
#define WAIT_US      500000u     /* A flash cell takes far less. */

#define ID_ARM_MASK  0x0FF00FFFu
#define ID_ARM       0x0BA00477u
#define ID_ST        0x041u

static bool failed;
static uint32_t csw, ir_now;
static bool boundary_tap;        /* The second device in the chain of an STM32. */

/* TDI -> boundary scan (IR 5 bits) -> processor (IR 4 bits) -> TDO. What is
 * shifted first ends up in the processor. */
static void set_ir(uint32_t ir)
{
	if (ir == ir_now)
		return;
	const uint32_t bits = ir | 0x1F0; /* BYPASS for the other one */
	const uint8_t out[2] = {bits, bits >> 8};
	jtag_scan(true, out, NULL, boundary_tap ? 9 : 4, JTAG_ST_IDLE);
	ir_now = ir;
}

/* Starts a transaction and returns the result of the one before. While that is
 * not finished, the target answers WAIT and ignores the new one. */
static uint32_t transfer(uint32_t ir, bool read, uint32_t address, uint32_t value)
{
	if (failed)
		return 0;
	set_ir(ir);
	const uint64_t bits = (uint64_t)value << 3 | (address >> 2 & 3) << 1 | read;
	uint8_t out[5], in[5];
	for (int i = 0; i < 5; i++)
		out[i] = bits >> 8 * i;
	uint32_t start = 0;
	for (bool again = false;; again = true) {
		jtag_scan(false, out, in, boundary_tap ? 36 : 35, JTAG_ST_IDLE);
		const uint32_t ack = in[0] & 7;
		if (ack == ACK_OK)
			return (uint32_t)in[0] >> 3 | (uint32_t)in[1] << 5 | (uint32_t)in[2] << 13 |
			       (uint32_t)in[3] << 21 | (uint32_t)(in[4] & 7) << 29;
		if (!again)
			start = port_time_us();
		if (ack != ACK_WAIT || port_time_us() - start > WAIT_US) {
			failed = true;
			return 0;
		}
	}
}

static uint32_t result(void) { return transfer(IR_DPACC, true, DP_RDBUFF, 0); }
static uint32_t dp_read(uint32_t a) { transfer(IR_DPACC, true, a, 0); return result(); }
static void dp_write(uint32_t a, uint32_t v) { transfer(IR_DPACC, false, a, v); }
static uint32_t ap_read(uint32_t a) { return transfer(IR_APACC, true, a, 0); }
static void ap_write(uint32_t a, uint32_t v) { transfer(IR_APACC, false, a, v); }

bool dap_connect(uint32_t *idcode)
{
	/* In case somebody left the port in SWD mode. A JTAG port only passes
	 * through its reset state. */
	jtag_goto(JTAG_ST_RESET);
	for (int i = 0; i < 56; i++)
		jtag_raw_tms(1);
	for (uint32_t bits = 0xE73C, i = 0; i < 16; i++, bits >>= 1)
		jtag_raw_tms(bits & 1);
	for (int i = 0; i < 8; i++)
		jtag_raw_tms(1);

	uint32_t ids[4];
	const unsigned count = jtag_chain(ids, 4);
	*idcode = count > 0 ? ids[0] : 0;
	ir_now = IR_NONE;
	csw = 0;
	boundary_tap = count == 2;
	failed = count < 1 || count > 2 || (ids[0] & ID_ARM_MASK) != ID_ARM ||
		 (count == 2 && (ids[1] & 0xFFF) != ID_ST);
	if (failed)
		return false;

	dp_write(DP_CTRL_STAT, POWER_UP | STICKY);
	dp_write(DP_SELECT, 0);
	const uint32_t start = port_time_us();
	while (!failed && (dp_read(DP_CTRL_STAT) & POWER_READY) != POWER_READY) {
		if (port_time_us() - start > 100000)
			failed = true;
	}
	return !failed;
}

void dap_disconnect(void)
{
	dap_clear();
	dp_write(DP_CTRL_STAT, 0);
	jtag_goto(JTAG_ST_RESET);
}

bool dap_failed(void) { return failed; }

void dap_clear(void)
{
	if (failed) {
		/* Gives up an access that never ends. */
		const uint8_t abort[5] = {1 << 3};
		ir_now = IR_NONE;
		set_ir(IR_ABORT);
		jtag_scan(false, abort, NULL, boundary_tap ? 36 : 35, JTAG_ST_IDLE);
	}
	failed = false;
	csw = 0;
	dp_write(DP_CTRL_STAT, POWER_UP | STICKY);
}

/* --- Memory ----------------------------------------------------------------- */

static void set_csw(uint32_t size)
{
	if (csw != CSW_BASE + size) {
		csw = CSW_BASE + size;
		ap_write(AP_CSW, csw);
	}
}

static void check(void)
{
	if (dp_read(DP_CTRL_STAT) & STICKY)
		failed = true;
}

uint32_t mem_read32(uint32_t address)
{
	set_csw(CSW_WORD);
	ap_write(AP_TAR, address);
	ap_read(AP_DRW); /* The value comes with the next transaction. */
	const uint32_t value = result();
	check();
	return failed ? 0 : value;
}

void mem_write32(uint32_t address, uint32_t value)
{
	set_csw(CSW_WORD);
	ap_write(AP_TAR, address);
	ap_write(AP_DRW, value);
	check();
}

void mem_read(uint32_t address, uint8_t *data, size_t length)
{
	set_csw(CSW_WORD);
	while (length >= 4 && !failed) {
		size_t words = (TAR_BLOCK - address % TAR_BLOCK) / 4;
		if (words > length / 4)
			words = length / 4;
		ap_write(AP_TAR, address);
		ap_read(AP_DRW);
		for (size_t i = 1; i <= words; i++) {
			const uint32_t value = i < words ? ap_read(AP_DRW) : result();
			memcpy(data, &value, 4);
			data += 4;
		}
		address += words * 4;
		length -= words * 4;
	}
	check();
}

void mem_write(uint32_t address, const uint8_t *data, size_t length, unsigned unit)
{
	set_csw(unit == 2 ? CSW_HALFWORD : CSW_WORD);
	bool first = true;
	for (; length >= unit && !failed; address += unit, data += unit, length -= unit) {
		if (first || address % TAR_BLOCK == 0)
			ap_write(AP_TAR, address);
		first = false;
		uint32_t value = 0;
		memcpy(&value, data, unit);
		/* Half words travel in the half of the bus they belong to. */
		ap_write(AP_DRW, value << address % 4 * 8);
	}
	check();
}
