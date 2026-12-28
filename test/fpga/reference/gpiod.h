/* Stub libgpiod: connects the original DirectC program to the simulated FPGA. */
#pragma once
#include <strings.h>
#include <time.h>
#include "tap_sim.h"
struct gpiod_chip { int x; }; struct gpiod_line { int off; };
#define GPIOD_LINE_ACTIVE_STATE_HIGH 1
struct gpiod_chip *gpiod_chip_open(const char *n);
struct gpiod_line *gpiod_chip_get_line(struct gpiod_chip *c, unsigned o);
int gpiod_line_request_output(struct gpiod_line *l, const char *c, int v);
int gpiod_line_request_input(struct gpiod_line *l, const char *c);
int gpiod_line_set_value(struct gpiod_line *l, int v);
int gpiod_line_get_value(struct gpiod_line *l);
