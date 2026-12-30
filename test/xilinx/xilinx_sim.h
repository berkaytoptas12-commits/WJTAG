/* SPDX-License-Identifier: MIT
 * A simulated Xilinx 7 series FPGA: JTAG configuration (UG470) and, once it is
 * configured, a "bscan_spi" bridge to a 4 MB SPI flash. */
#ifndef XILINX_SIM_H
#define XILINX_SIM_H
#include <stdbool.h>
#include <stdint.h>
#define XILINX_SIM_FLASH (4u << 20)
typedef struct {
	bool done, id_error, crc_error;
	uint32_t crc_checks;     /* Passed */
	uint32_t programs;       /* JPROGRAM */
	uint64_t bytes, hash;    /* Everything through CFG_IN since then. */
	uint32_t frame_words;    /* Written to FDRI. */
	uint8_t *flash;          /* NULL without. */
	uint32_t erases, pages;
	char problem[64];
	uint32_t clear_us;       /* After JPROGRAM. 5 ms is the most that 7 series need. */
} xilinx_sim_state_t;
void xilinx_sim_reset(uint32_t idcode, bool with_flash);
xilinx_sim_state_t *xilinx_sim_state(void);
/* The JTAG pins are sim_pins() and sim_tdo(), see test/fpga/tap_sim.h. */
#endif
