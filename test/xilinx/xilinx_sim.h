/* SPDX-License-Identifier: MIT
 * A simulated Xilinx 7 series FPGA: JTAG configuration (UG470) and, once it is
 * configured over JTAG, a "bscan_spi" bridge to a 4 MB SPI flash. After
 * JPROGRAM without JTAG data it starts from that flash. */
#ifndef XILINX_SIM_H
#define XILINX_SIM_H
#include <stdbool.h>
#include <stdint.h>
#ifndef XILINX_SIM_FLASH
#define XILINX_SIM_FLASH (4u << 20) /* Bytes */
#endif
typedef struct {
	bool done, id_error, crc_error;
	uint32_t crc_checks;     /* Passed */
	uint32_t programs;       /* JPROGRAM */
	uint64_t bytes, hash;    /* Everything through CFG_IN since then. */
	uint32_t frame_words;    /* Written to FDRI. */
	uint8_t *flash;          /* NULL without. */
	uint32_t erases, pages;
	char problem[64];
	bool booted;             /* The last start was from the flash. */
	/* Can be changed after xilinx_sim_reset(): */
	uint8_t flash_id[3];     /* W25Q32 */
	uint8_t sr1, sr2;
	bool own_sr2_command;    /* The second register needs the command 0x31. */
	bool jtag_mode_only;     /* Mode pins: does not start from the flash. */
	int32_t bad_cell;        /* Does not hold data, -1: none. */
	uint32_t clear_us;       /* After JPROGRAM. 5 ms is the most that 7 series need. */
} xilinx_sim_state_t;
void xilinx_sim_reset(uint32_t idcode, bool with_flash);
xilinx_sim_state_t *xilinx_sim_state(void);
/* The JTAG pins are sim_pins() and sim_tdo(), see test/fpga/tap_sim.h. */
#endif
