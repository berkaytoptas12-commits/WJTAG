/* SPDX-License-Identifier: MIT
 * Puts the simulated STM32 behind OpenOCD's remote_bitbang adapter, to check
 * the simulation itself with drivers that somebody else wrote.
 * usage: bitbang <port> <device id> <flash KB> <file for the flash at exit> */
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>

static uint64_t us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000ull + t.tv_nsec / 1000; }
#include "stm32_sim.h"
int main(int c, char **v)
{
	const stm32_sim_config_t cfg = {.dev_id = strtol(v[2], 0, 16), .flash_kb = atoi(v[3]), .protected_at = -1, .bad_cell = -1, .noise_after = -1};
	stm32_sim_reset(&cfg);
	int s = socket(AF_INET, SOCK_STREAM, 0), on = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, 4);
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(atoi(v[1])), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	if (bind(s, (void *)&a, sizeof(a)) || listen(s, 1)) return 1;
	int f = accept(s, 0, 0); setsockopt(f, IPPROTO_TCP, TCP_NODELAY, &on, 4);
	char in[65536], out[65536]; int n; uint64_t before = us();
	while ((n = read(f, in, sizeof(in))) > 0) {
		int m = 0; const uint64_t now = us(); sim_swd_wait_us(now - before); before = now;
		for (int i = 0; i < n; i++) switch (in[i]) {
			case 'd': case 'e': case 'f': case 'g': sim_swd_level(in[i] - 'd' & 1); sim_swd_clock((in[i] - 'd') >> 1); break;
			case 'O': sim_swd_drive(true); break;
			case 'o': sim_swd_drive(false); break;
			case 'c': out[m++] = sim_swd_read() ? '1' : '0'; break;
			case 'r': case 't': sim_swd_nrst(true); break;
			case 's': case 'u': sim_swd_nrst(false); break;
			case 'Q': goto end;
			case 'Z': sim_swd_wait_us(1000); break; case 'z': sim_swd_wait_us(1); break;
			case 'B': case 'b': break;
			default: printf("unknown %c\n", in[i]);
		}
		if (m && write(f, out, m) != m) break;
	}
end:;
	const stm32_sim_state_t *t = stm32_sim_state();
	printf("sim: erases %u, writes %u, waits %u, %s %s\n", t->erases, t->writes, t->waits, t->violation ? "VIOLATION" : "no violation", t->problem);
	FILE *o = fopen(v[4], "wb"); fwrite(t->flash, 1024, cfg.flash_kb, o); fclose(o);
}
