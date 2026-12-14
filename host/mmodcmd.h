/*
 * mmodcmd: `machprog mmod ...` (docs/mmod.md, docs/machprog.md).
 */

#ifndef MMODCMD_H
#define MMODCMD_H

#include <stdint.h>

struct mmod_opts {
	int dev;                /* --dev 0|1; -1: not given */
	unsigned khz;           /* --khz; 0: the default (6000) */
	const char *outfile;    /* -o */
	int full, no_verify, no_preserve, all, destructive, factory_loop;
	int type;               /* -t: MMOD_NOR, ...; 0: not given */
	uint32_t size, page, sector;    /* --size, --page, --sector; 0: not given */
	int addr_bytes;         /* --addr-bytes; 0: not given */
	int yes, quiet, json, dry_run;
	int no_engine;          /* --no-engine: transfers only (expert) */
};

/* engine: the programmer has the MMOD engine (firmware 0.12 or later) */
int do_mmod(int argc, char **argv, const struct mmod_opts *o, int engine);

/* "nor", "fram", "eeprom" -> MMOD_*; 0 if unknown */
int mmod_type_arg(const char *s);
/* 123, 0x1000, 64K, 2M: 0 ok, -1 not a number */
int parse_num(const char *s, uint32_t *v);

#endif
