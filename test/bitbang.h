/* SPDX-License-Identifier: MIT
 * Server side of OpenOCD's remote_bitbang adapter for a simulated target. */
#ifndef BITBANG_H
#define BITBANG_H
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include "tap_sim.h"

extern uint32_t sim_total_us;

static uint64_t clock_us(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000ull + t.tv_nsec / 1000;
}

/* Serves one connection. nrst may be NULL. */
static int bitbang_serve(int port, void (*nrst)(bool))
{
	const int s = socket(AF_INET, SOCK_STREAM, 0), on = 1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	const struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	if (bind(s, (const void *)&a, sizeof(a)) || listen(s, 1))
		return 1;
	alarm(120); /* OpenOCD may fail before it connects. */
	const int f = accept(s, NULL, NULL);
	setsockopt(f, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
	static char in[65536], out[65536];
	uint64_t before = clock_us();
	int n;
	while ((n = read(f, in, sizeof(in))) > 0) {
		const uint64_t now = clock_us();
		int m = 0;
		sim_total_us += now - before;
		before = now;
		for (int i = 0; i < n; i++) {
			const char c = in[i];
			if (c >= '0' && c <= '7') {
				sim_pins((c - '0') >> 2 & 1, (c - '0') >> 1 & 1, c & 1, -1);
			} else if (c == 'R') {
				out[m++] = sim_tdo() ? '1' : '0';
			} else if (c >= 'r' && c <= 'u') {
				sim_pins(-1, -1, -1, !((c - 'r') >> 1 & 1));
				if (nrst)
					nrst(!((c - 'r') & 1));
			} else if (c == 'Z' || c == 'z') {
				sim_total_us += c == 'Z' ? 1000 : 1;
			} else if (c == 'Q') {
				return 0;
			}
		}
		if (m && write(f, out, m) != m)
			break;
	}
	return 0;
}
#endif
