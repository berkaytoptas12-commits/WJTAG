/* SPDX-License-Identifier: MIT
 * The simulated Xilinx FPGA behind OpenOCD's remote_bitbang adapter.
 * usage: bitbang <port> <IDCODE> <file for the SPI flash at exit> */
#include "../bitbang.h"
#include "xilinx_sim.h"

int main(int argc, char **argv)
{
	xilinx_sim_reset(strtoul(argv[2], 0, 16), true);
	/* OpenOCD waits for 1 ms. With the real board, two round trips over Wi-Fi
	 * come on top. */
	xilinx_sim_state()->clear_us = 900;
	if (argc < 4 || bitbang_serve(atoi(argv[1]), NULL))
		return 1;
	const xilinx_sim_state_t *t = xilinx_sim_state();
	printf("sim: done %d, id error %d, programs %u, bytes=%llu hash=%016llx, frame words %u, erases %u, pages %u, problem '%s'\n", t->done, t->id_error, t->programs,
	       (unsigned long long)t->bytes, (unsigned long long)t->hash, t->frame_words, t->erases, t->pages, t->problem);
	FILE *o = fopen(argv[3], "wb");
	fwrite(t->flash, 1, XILINX_SIM_FLASH, o);
	fclose(o);
	return 0;
}
