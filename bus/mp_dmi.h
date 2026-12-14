/*
 * mp_dmi: the debug link to a CH32 microcontroller (SWIO) as the core
 * sees it.
 *
 * Status: draft interface (phase 0). Today the host's flash.c talks to
 * the programmer's debug and page commands directly (proto/mpproto.h);
 * phase 4 moves the policy (which chip, which image, the failsafe rules
 * of docs/programming.md) into core/ch32 behind this interface, so the
 * same core runs on the host with a USB programmer and on Werkzeug with
 * its own SWIO. See docs/architecture.md.
 *
 * Portable C99, freestanding: no allocation, no stdio.
 */

#ifndef MP_DMI_H
#define MP_DMI_H

#include <stdint.h>

#define MP_DMI_R_OK      0
#define MP_DMI_R_NOREPLY -1     /* a packet came back incomplete */
#define MP_DMI_R_IO      -2     /* the link to the programmer failed */

/* one debug register operation */
struct mp_dmi_op {
	uint8_t write;          /* 1 write, 0 read */
	uint8_t reg;            /* debug module register */
	uint32_t value;         /* written, or read back */
};

struct mp_dmi {
	void *ctx;

	/* n operations in order; stops at the first failure. Writes may be
	 * queued and sent with the next read, so a slow link carries them in
	 * one round trip. Returns how many completed, or a negative result. */
	int (*ops)(void *ctx, struct mp_dmi_op *op, int n);

	/* optional: hold (1) or release (0) the target's reset */
	void (*reset_line)(void *ctx, int hold);

	/* optional: switch the target's power */
	int (*power)(void *ctx, int on);

	void (*delay_us)(void *ctx, uint32_t us);

	/* optional: the programmer's page engine (proto: FLASH_BEGIN,
	 * PAGE_WRITE, VERIFY_PAGES): writes one page next to the target,
	 * behind the programmer's own write gate. NULL: the core writes
	 * pages through ops(). */
	int (*page_write)(void *ctx, uint32_t addr, const uint8_t *data,
	                  uint32_t n, uint32_t crc, int *written);
};

#endif
