/*
 * SPDX-License-Identifier: MIT
 */
#include <string.h>
#include "swd.h"
#include "swd_pins.h"

/* Register addresses, bits 3:2. */
#define DP_IDR       0x0 /* Read */
#define DP_ABORT     0x0 /* Write */
#define DP_CTRL_STAT 0x4
#define DP_SELECT    0x8 /* Write */
#define DP_RDBUFF    0xC /* Read */
#define AP_CSW       0x0
#define AP_TAR       0x4
#define AP_DRW       0xC

#define ABORT_CLEAR  0x1Eu       /* All sticky errors. */
#define POWER_UP     0x50000000u /* System and debug power. */
#define POWER_READY  0xA0000000u
#define CSW_BASE     0x23000010u /* Privileged data access, increment by size. */
#define CSW_HALFWORD 1u
#define CSW_WORD     2u

#define ACK_OK    1u
#define ACK_WAIT  2u
#define ACK_FAULT 4u

#define TAR_BLOCK 1024u   /* The address increments within a block only. */
#define WAIT_US   500000u /* A flash cell takes far less. */

static bool failed;
static uint32_t csw;

/* --- Bits: the target samples on the rising edge ---------------------------- */

static void put(uint32_t bits, unsigned count)
{
	while (count--) {
		pin_swdio(bits & 1);
		pin_swclk(0);
		swd_half_period();
		pin_swclk(1);
		swd_half_period();
		bits >>= 1;
	}
}

static uint32_t get(unsigned count)
{
	uint32_t bits = 0;
	for (unsigned i = 0; i < count; i++) {
		pin_swclk(0);
		swd_half_period();
		bits |= (uint32_t)pin_swdio_in() << i;
		pin_swclk(1);
		swd_half_period();
	}
	return bits;
}

static void turn(bool drive)
{
	if (!drive)
		pin_swdio_drive(false);
	pin_swclk(0);
	swd_half_period();
	pin_swclk(1);
	swd_half_period();
	if (drive)
		pin_swdio_drive(true);
}

/* --- Transactions ----------------------------------------------------------- */

static uint32_t transfer(bool ap, bool read, uint32_t address, uint32_t *value)
{
	const uint32_t body = ap | read << 1 | (address >> 2 & 3) << 2;
	put(1 | body << 1 | (uint32_t)__builtin_parity(body) << 5 | 1u << 7, 8);
	turn(false);
	const uint32_t ack = get(3);
	if (ack == ACK_OK && read) {
		const uint32_t data = get(32), parity = get(1);
		turn(true);
		if ((uint32_t)__builtin_parity(data) != parity)
			return 0;
		*value = data;
		return ack;
	}
	if (ack == ACK_OK) {
		turn(true);
		put(*value, 32);
		put(__builtin_parity(*value), 1);
		return ack;
	}
	if (ack != ACK_WAIT && ack != ACK_FAULT) {
		get(32); /* Nobody, or a lost bit: let a data phase pass. */
		get(1);
	}
	turn(true);
	return ack;
}

static uint32_t access(bool ap, bool read, uint32_t address, uint32_t value)
{
	if (failed)
		return 0;
	uint32_t ack = transfer(ap, read, address, &value);
	if (ack == ACK_WAIT) {
		const uint32_t start = swd_time_us();
		do {
			ack = transfer(ap, read, address, &value);
		} while (ack == ACK_WAIT && swd_time_us() - start < WAIT_US);
	}
	failed = ack != ACK_OK;
	return failed ? 0 : value;
}

static uint32_t dp_read(uint32_t a) { return access(false, true, a, 0); }
static void dp_write(uint32_t a, uint32_t v) { access(false, false, a, v); }
static uint32_t ap_read(uint32_t a) { return access(true, true, a, 0); }
static void ap_write(uint32_t a, uint32_t v) { access(true, false, a, v); }

bool swd_connect(uint32_t *dpidr)
{
	pin_swdio_drive(true);
	put(~0u, 32);
	put(~0u, 28);
	put(0xE79E, 16); /* From JTAG to SWD. */
	put(~0u, 32);
	put(~0u, 28);
	put(0, 8);
	failed = false;
	csw = 0;
	*dpidr = dp_read(DP_IDR);
	if (failed || *dpidr == 0 || *dpidr == ~0u) {
		failed = true;
		return false;
	}
	dp_write(DP_ABORT, ABORT_CLEAR);
	dp_write(DP_SELECT, 0);
	dp_write(DP_CTRL_STAT, POWER_UP);
	const uint32_t start = swd_time_us();
	while (!failed && (dp_read(DP_CTRL_STAT) & POWER_READY) != POWER_READY) {
		if (swd_time_us() - start > 100000)
			failed = true;
	}
	return !failed;
}

void swd_disconnect(void)
{
	swd_clear();
	dp_write(DP_CTRL_STAT, 0);
	put(0, 8);
}

bool swd_failed(void) { return failed; }

void swd_clear(void)
{
	failed = false;
	csw = 0;
	dp_write(DP_ABORT, ABORT_CLEAR);
}

/* --- Memory ----------------------------------------------------------------- */

static void set_csw(uint32_t size)
{
	if (csw != CSW_BASE + size) {
		csw = CSW_BASE + size;
		ap_write(AP_CSW, csw);
	}
}

/* Waits until the last write has really happened, and notices its errors. */
static void flush(void)
{
	dp_read(DP_RDBUFF);
	if (dp_read(DP_CTRL_STAT) & 0xB2) /* STICKYORUN, CMP, ERR, WDATAERR */
		failed = true;
}

uint32_t mem_read32(uint32_t address)
{
	set_csw(CSW_WORD);
	ap_write(AP_TAR, address);
	ap_read(AP_DRW); /* The value comes with the next read. */
	const uint32_t value = dp_read(DP_RDBUFF);
	if (dp_read(DP_CTRL_STAT) & 0xB2)
		failed = true;
	return failed ? 0 : value;
}

void mem_write32(uint32_t address, uint32_t value)
{
	set_csw(CSW_WORD);
	ap_write(AP_TAR, address);
	ap_write(AP_DRW, value);
	flush();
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
			const uint32_t value = i < words ? ap_read(AP_DRW) : dp_read(DP_RDBUFF);
			memcpy(data, &value, 4);
			data += 4;
		}
		address += words * 4;
		length -= words * 4;
	}
	if (dp_read(DP_CTRL_STAT) & 0xB2)
		failed = true;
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
	flush();
}
