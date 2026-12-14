/*
 * machprog: the Sechs commands (sechscmd.c, docs/sechs.md)
 */

#ifndef SECHSCMD_H
#define SECHSCMD_H

#include <stdint.h>

struct sf_timing;

struct sechs_opts {
	uint8_t addr;           /* -a ADDR; 0: the only module on the bus */
	int restart, console;   /* check: --no-restart, --no-console */
	const char *as;         /* put, verify: --as NAME (default BOOT.BAS) */
	const char *outfile;    /* get: -o FILE */
	int no_verify, run, all, factory_loop;
	int yes, quiet, json, dry_run;
	const struct sf_timing *timing;     /* NULL: sf_timing_default (the tests: faster) */
	unsigned poll_ms;                   /* the factory loop's polling; 0: 300 */
};

int do_sechs(int argc, char **argv, const struct sechs_opts *o);
int sechs_check(uint8_t addr, int restart, int console, const char *module,
                const uint8_t *img, uint32_t img_len);

#endif
