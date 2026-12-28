/* Stub libgpiod: connects the original DirectC program to the simulated FPGA. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gpiod.h"
/* order of gpiod_chip_get_line() calls: tck tdi tms trst tdo */
static struct gpiod_line L[5]; static struct gpiod_chip C; static int n;
static void done(void){const sim_stats_t*s=sim_stats();printf("\nSIM clocks=%llu trace=%016llx frames=%u data=%016llx mode=%d enabled=%d reset=%d\n",(unsigned long long)s->clocks,(unsigned long long)s->trace,s->frames,(unsigned long long)s->data_hash,s->mode,s->enabled,s->in_reset);}
struct gpiod_chip*gpiod_chip_open(const char*c){sim_config_t k={.connected=atoi(getenv("SIM_CONNECTED")),.idcode=strtoul(getenv("SIM_ID"),0,0),.busy_polls=atoi(getenv("SIM_BUSY")),.fail_at_frame=atol(getenv("SIM_FAIL"))};sim_reset(&k);atexit(done);return &C;}
struct gpiod_line*gpiod_chip_get_line(struct gpiod_chip*c,unsigned o){L[n].off=n;return &L[n++];}
int gpiod_line_set_value(struct gpiod_line*l,int v){switch(l->off){case 0:sim_pins(v,-1,-1,-1);break;case 1:sim_pins(-1,-1,v,-1);break;case 2:sim_pins(-1,v,-1,-1);break;case 3:sim_pins(-1,-1,-1,v);}return 0;}
int gpiod_line_request_output(struct gpiod_line*l,const char*c,int v){return gpiod_line_set_value(l,v);}
int gpiod_line_request_input(struct gpiod_line*l,const char*c){return 0;}
int gpiod_line_get_value(struct gpiod_line*l){return sim_tdo();}
