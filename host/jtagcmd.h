/*
 * jtagcmd: `machprog jtag ...`: the scan chain and SVF files
 * (docs/jtag.md).
 */

#ifndef JTAGCMD_H
#define JTAGCMD_H

#include "mpclient.h"

struct jtag_opts {
	unsigned khz;       /* --khz, 0: the default */
	int quiet;          /* -q */
	int json;           /* --json (scan) */
};

#define JTAG_KHZ_DEFAULT 1000

int do_jtag(struct mp_client *cl, int argc, char **argv, const struct jtag_opts *o);

#endif
