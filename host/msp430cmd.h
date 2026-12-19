/*
 * machprog: MSP430 chips through their ROM BSL on the Sechs bus
 * (msp430cmd.c, docs/msp430.md): the LS30 (MSP430FR2433)
 */

#ifndef MSP430CMD_H
#define MSP430CMD_H

#include <stdint.h>
#include "mp_i2c.h"

struct msp430_opts {
	uint8_t addr;           /* -a ADDR; 0: 0x48 */
	const char *password;   /* --password IMAGE: the vectors of what is on the chip */
	int blank;              /* --blank: the password of a blank chip */
	int run;                /* flash: --run (start it through LOAD PC) */
	int no_verify;
	int force;              /* write outside the FR2433's FRAM */
	int yes, quiet;
	const char *outfile;    /* read: -o FILE */
	const char *read_mode;  /* --read-mode one|ack|bytes|combined; NULL: one */
	int settle_ms;          /* --settle MS: before reading an answer; < 0: 2 */
	int wait_s;             /* --wait SEC: for a BSL to answer; < 0: 10 */
};

/* an image: up to 1 MB of address space, which bytes it sets */
struct msp_img {
	uint8_t *d, *set;
	uint32_t lo, hi;        /* the bytes set lie in [lo, hi); lo == hi: none */
	uint32_t count;
};

int msp_img_load(struct msp_img *im, const char *path, char *err, int errlen);
int msp_img_parse(struct msp_img *im, const char *text, char *err, int errlen);
void msp_img_free(struct msp_img *im);
/* the password: the image's bytes 0xFFE0-0xFFFF, 0xFF where it sets none */
void msp_img_password(const struct msp_img *im, uint8_t pw[32]);

int do_msp430(struct mp_i2c *bus, int argc, char **argv, const struct msp430_opts *o);

#endif
