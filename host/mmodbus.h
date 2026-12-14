/*
 * mmodbus: bus/mp_spi.h over a USB programmer's SPI commands
 * (docs/protocol.md section 8): SPI_XFER for transfers; with the MMOD
 * engine (firmware 0.12), SPI_LOAD/SPI_OP for programs and erases and
 * SPI_CRC for CRCs, so the link carries only data and results.
 */

#ifndef MMODBUS_H
#define MMODBUS_H

#include "mp_spi.h"
#include "mpclient.h"

struct mmodbus {
	struct mp_client *cl;
	unsigned khz;           /* the SPI clock: the CRC timeouts scale with it */
	int last_status;        /* the last protocol status that failed (MP_ST_*, MP_E_*) */
	int last_result;        /* the last SPI result that failed (MP_SPI_*) */
	uint32_t ops, loads, crcs, xfers;
};

/* the bus; engine 0: transfers only (the core's fallbacks) */
void mmodbus_init(struct mmodbus *mb, struct mp_spi *bus, struct mp_client *cl,
                  unsigned khz, int engine);

/* SPI on (mode 0) at khz; *got the clock chosen. MP_ST_* */
int mmodbus_on(struct mp_client *cl, unsigned khz, unsigned *got);
int mmodbus_off(struct mp_client *cl);

#endif
