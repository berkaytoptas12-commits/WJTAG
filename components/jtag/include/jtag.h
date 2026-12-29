/*
 * SPDX-License-Identifier: MIT
 *
 * JTAG master. TMS is always a GPIO. TCK, TDI and TDO are GPIOs too, or, for
 * whole bytes inside a shift state, driven by the SPI3 controller.
 *
 * One user at a time; see main/jtag_bus.h.
 */
#ifndef JTAG_H
#define JTAG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
	JTAG_ST_RESET, JTAG_ST_IDLE,
	JTAG_ST_DRSELECT, JTAG_ST_DRCAPTURE, JTAG_ST_DRSHIFT, JTAG_ST_DREXIT1,
	JTAG_ST_DRPAUSE, JTAG_ST_DREXIT2, JTAG_ST_DRUPDATE,
	JTAG_ST_IRSELECT, JTAG_ST_IRCAPTURE, JTAG_ST_IRSHIFT, JTAG_ST_IREXIT1,
	JTAG_ST_IRPAUSE, JTAG_ST_IREXIT2, JTAG_ST_IRUPDATE,
	JTAG_ST_COUNT,
} jtag_state_t;

typedef struct {
	bool spi;        /* Use SPI3 for the data bytes. */
	uint32_t khz;    /* TCK limit. */
} jtag_speed_t;

/* Claims the pins, drives TRST high and resets the TAP. With SPI, first
 * compares it with slow GPIO access on the connected chain and lowers the
 * speed, or gives up on SPI, until both agree. The speed that is really used
 * is returned in *speed. Never fails: GPIO always works. */
void jtag_open(jtag_speed_t *speed);
/* Releases the pins. */
void jtag_close(void);

/* A lower limit asked for by a program (SVF/STAPL FREQUENCY). 0: none. */
void jtag_limit_khz(uint32_t khz);

/* By the shortest path. Does nothing if already there. */
void jtag_goto(jtag_state_t state);
/* TCK cycles in the current, stable state. */
void jtag_clocks(uint32_t count);
/* At least this long. Other tasks can run. */
void jtag_delay_us(uint32_t us);
void jtag_trst(bool level);
/* TAP states where TCK may run or stop. */
bool jtag_is_stable(jtag_state_t state);

/* A complete scan: capture, shift, update; ends in end_state. tdi NULL sends
 * zeros. tdo may be NULL, else it receives (bits + 7) / 8 bytes. The bit
 * order in memory is the shift order, bit 0 of byte 0 first. */
void jtag_scan(bool ir, const uint8_t *tdi, uint8_t *tdo, uint32_t bits, jtag_state_t end_state);
/* The same in parts: begin, shift any number of times, end. */
void jtag_scan_begin(bool ir);
void jtag_scan_shift(const uint8_t *tdi, uint8_t *tdo, uint32_t bits, bool last);

/* Resets the TAPs and reads their IDCODEs, the device next to TDO first; 0 for
 * one without. Returns their number, 0 if TDO does not move. */
unsigned jtag_chain(uint32_t *ids, unsigned max);

/* For code that tracks the TAP state itself (DirectC). */
void jtag_raw_tms(bool tms);
void jtag_raw_shift(const uint8_t *tdi, uint32_t first_bit, uint8_t *tdo, uint32_t bits, bool last_tms);

#endif /* JTAG_H */
