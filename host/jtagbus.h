/*
 * jtagbus: bus/mp_jtag.h over a USB programmer's JTAG commands
 * (JTAG_CONFIG, JTAG_SHIFT, JTAG_CLOCK; proto/mpproto.h). Long shifts
 * are split into requests of up to 936 bits (464 with TMS and TDI).
 */

#ifndef JTAGBUS_H
#define JTAGBUS_H

#include "mp_jtag.h"
#include "mpclient.h"

struct jtagbus {
	struct mp_client *cl;
	unsigned khz;           /* the clock JTAG_CONFIG chose (the CLOCK timeouts) */
	int last_status;        /* the last protocol status that failed (MP_ST_*, MP_E_*) */
	int last_result;        /* the last JTAG result that failed (MP_JT_*) */
	uint32_t shifts, clocks;
	uint64_t bits;
};

/* the bus, at the clock jtagbus_on chose */
void jtagbus_init(struct jtagbus *jb, struct mp_jtag *bus, struct mp_client *cl, unsigned khz);

/* JTAG on at khz (0: the slowest); *got the clock chosen. MP_ST_* */
int jtagbus_on(struct mp_client *cl, unsigned khz, unsigned *got);
int jtagbus_off(struct mp_client *cl);

#endif
