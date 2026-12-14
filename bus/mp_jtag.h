/*
 * mp_jtag: a JTAG port as the target cores see it (core/jtag).
 *
 * Status: in use: core/jtag runs on it; the host implements it over a
 * USB programmer's JTAG commands (host/jtagbus.c); a Werkzeug running
 * the core itself, or a Linux GPIO port, would implement shift alone.
 *
 * Bit vectors are LSB first: bit i is (v[i / 8] >> (i % 8)) & 1, and bit
 * 0 is clocked first. Each bit: TMS and TDI set, TDO read, one TCK cycle.
 *
 * Portable C99, freestanding: no allocation, no stdio.
 */

#ifndef MP_JTAG_H
#define MP_JTAG_H

#include <stdint.h>

/* results */
#define MP_JTAG_OK       0
#define MP_JTAG_E_IO     -1     /* the port or the link failed */
#define MP_JTAG_E_OFF    -2     /* the port is not on */
#define MP_JTAG_E_RANGE  -3     /* an argument the port cannot do */

struct mp_jtag {
	void *ctx;

	/* n bits (any n >= 1): TMS from tms (NULL: all 0), but 1 on the last
	 * bit if last_tms; TDI from tdi (NULL: all tdi_level); TDO into tdo
	 * (NULL: not wanted) */
	int (*shift)(void *ctx, const uint8_t *tms, const uint8_t *tdi, int tdi_level,
	             uint8_t *tdo, uint32_t n, int last_tms);

	/* optional (NULL: the core shifts instead): count cycles with TMS and
	 * TDI fixed */
	int (*clock)(void *ctx, int tms, int tdi, uint32_t count);

	uint32_t khz;           /* the TCK clock (RUNTEST times); 0: unknown */
};

#endif
