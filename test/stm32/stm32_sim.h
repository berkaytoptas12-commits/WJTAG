/* SPDX-License-Identifier: MIT
 * A simulated STM32 at the level of its JTAG pins: both devices of its chain,
 * debug port, memory port, core debug registers and flash controller. It is stricter than a real one:
 * whatever the reference manual forbids is an error here. */
#ifndef STM32_SIM_H
#define STM32_SIM_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
	uint16_t dev_id;       /* 0: nothing connected. */
	uint32_t flash_kb;
	uint32_t option;       /* 0: a chip as delivered. */
	int32_t protected_at;  /* Offset of a write protected page, -1: none. */
	int32_t bad_cell;      /* Offset of a byte that does not hold data, -1. */
	bool jtag_off;         /* The program switches the JTAG pins off. */
	bool swd_mode;         /* The port was left in SWD mode. */
	bool nrst_open;        /* NRST is not connected. */
	uint32_t tar_block;    /* Addresses increment within this many bytes, 0: 4096 as in Cortex-M3 to M7. */
	int32_t noise_after;   /* Transactions until one is damaged, -1: never. */
	bool noise_in_data;    /* Then a data bit, else the acknowledge bits. */
} stm32_sim_config_t;

#define STM32_SIM_ERASES 1024
typedef struct {
	uint8_t *flash;
	struct { uint32_t offset, length; } erased[STM32_SIM_ERASES];
	uint32_t erases, writes, resets, transactions, waits;
	bool running, violation, option_touched;
	char problem[96];      /* The first violation. */
} stm32_sim_state_t;

void stm32_sim_reset(const stm32_sim_config_t *config);
stm32_sim_state_t *stm32_sim_state(void);

/* The JTAG pins are sim_pins() and sim_tdo(), see test/fpga/tap_sim.h. */
void stm32_sim_nrst(bool level);
uint32_t stm32_sim_time_us(void);
#endif
