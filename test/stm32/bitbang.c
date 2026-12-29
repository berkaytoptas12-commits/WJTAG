/* SPDX-License-Identifier: MIT
 * Puts the simulated STM32 behind OpenOCD's remote_bitbang adapter, to check
 * the simulation itself with drivers that somebody else wrote.
 * usage: bitbang <port> <device id> <flash KB> <file for the flash at exit> */
#include "../bitbang.h"
#include "stm32_sim.h"

int main(int argc, char **argv)
{
	const stm32_sim_config_t cfg = {.dev_id = strtol(argv[2], 0, 16), .flash_kb = atoi(argv[3]), .protected_at = -1, .bad_cell = -1, .noise_after = -1};
	stm32_sim_reset(&cfg);
	if (argc < 5 || bitbang_serve(atoi(argv[1]), stm32_sim_nrst))
		return 1;
	const stm32_sim_state_t *t = stm32_sim_state();
	printf("sim: erases %u, writes %u, waits %u, %s %s\n", t->erases, t->writes, t->waits, t->violation ? "VIOLATION" : "no violation", t->problem);
	FILE *o = fopen(argv[4], "wb");
	fwrite(t->flash, 1024, cfg.flash_kb, o);
	fclose(o);
	return 0;
}
