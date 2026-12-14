/*
 * spicmd: `expert spi ...` and `expert i2c speed` (docs/machprog.md).
 */

#ifndef SPICMD_H
#define SPICMD_H

struct spi_opts {
	int mode;           /* --mode 0-3 */
	unsigned khz;       /* --khz, 0: the default */
	int dev;            /* --dev 0|1 */
	int keep;           /* --keep */
	int pulldown;       /* --pulldown */
	int rlen;           /* -r N */
};

int do_spi(int argc, char **argv, const struct spi_opts *o);
int do_i2c_speed(int argc, char **argv);

#endif
