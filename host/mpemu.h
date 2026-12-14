/*
 * mpemu: the programmer in an emulator, over TCP (fw/rp2040/test/emu):
 * MACHPROG_EMU=HOST:PORT. The emulator answers SET_REPORT and
 * GET_REPORT as the USB device would, and keeps the time: machprog's
 * waits run the emulated chip, so its timeouts are in emulated time.
 */

#ifndef MPEMU_H
#define MPEMU_H

#include "mphid.h"

/* 0, or -1 with a message in err; h->path becomes "emu:HOST:PORT" */
int mpemu_open(struct mphid *h, const char *addr, char *err, int errlen);
void mpemu_transport(struct mphid *h, struct mp_transport *t);

#endif
