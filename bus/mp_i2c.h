/*
 * mp_i2c: the I2C bus as the target cores see it (the Sechs master).
 *
 * Status: in use (phase 3): core/sechs connects it to the Sechs master of
 * machdyne/sechs (sechsm, in ext/sechs), and the host implements it over
 * a programmer's I2C commands (host/sechsi2c.c). Linux i2c-dev, Werkzeug
 * and Zeitlos would implement the same few functions. See
 * docs/architecture.md.
 *
 * Portable C99, freestanding: no allocation, no stdio.
 */

#ifndef MP_I2C_H
#define MP_I2C_H

#include <stdint.h>

/* results: the same values as the protocol's MP_I2C_* (proto/mpproto.h) */
#define MP_I2C_R_OK          0
#define MP_I2C_R_NAK_ADDR    1  /* nobody answered at that address */
#define MP_I2C_R_NAK_DATA    2  /* a written byte was not acknowledged */
#define MP_I2C_R_STUCK       3  /* a line stays low: no free bus */
#define MP_I2C_R_STRETCH     4  /* SCL held low for too long */
#define MP_I2C_R_IO         -1  /* the link to the bus failed */
#define MP_I2C_R_POWER      -2  /* the bus has no power (target power off) */

struct mp_i2c {
	void *ctx;

	/* one transaction with a 7-bit address: write wn bytes, then (with a
	 * repeated start) read rn bytes; both 0: an address-only probe.
	 * MP_I2C_R_* */
	int (*xfer)(void *ctx, uint8_t addr, const uint8_t *w, uint32_t wn,
	            uint8_t *r, uint32_t rn);

	/* optional: which addresses (0x08-0x77) acknowledge; bit a%8 of
	 * map[a/8]. MP_I2C_R_* */
	int (*scan)(void *ctx, uint8_t map[16]);

	/* a millisecond clock, and a pause of about a millisecond between
	 * polls (both needed by the Sechs console) */
	uint32_t (*now_ms)(void *ctx);
	void (*idle)(void *ctx);

	uint32_t max_xfer;      /* the most bytes in one direction per call */
	uint16_t khz;           /* about how fast the bus runs (for timeouts) */
};

#endif
