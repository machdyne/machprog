/*
 * jtagcmds: JTAG by bit-banging (JTAG_CONFIG, JTAG_SHIFT, JTAG_CLOCK;
 * proto/mpproto.h, docs/jtag.md). Hardware-independent: the firmware
 * gives it the pin hooks below; the host tests give it a simulated chain.
 */

#ifndef JTAGCMDS_H
#define JTAGCMDS_H

#include <stdint.h>

/* ---- hooks, provided by the caller ---- */

/* on: TCK, TMS and TDI driven (TCK low, TMS and TDI high), TDO an input;
 * *khz: asked, set to the clock chosen (the fastest not above it; 0 asks
 * for the slowest). off: every JTAG pin an input. */
void jtagh_enable(int on, uint16_t *khz);
/* one TCK cycle: TMS and TDI set, TDO read, TCK high, TCK low; TDO */
int jtagh_cycle(int tms, int tdi);
/* called every few thousand cycles in long runs (the watchdog, the LED) */
void jtagh_tick(void);

/* the caller: may JTAG have its pins now? (frees them from other uses) */
int jtagcmd_claim(void);

/* ---- for the caller ---- */

/* 1 if cmd is one of these commands (and ran: *status is set), 0 if not */
int jtagcmd_handle(uint8_t cmd, const uint8_t *in, uint8_t inlen,
                   uint8_t *out, uint8_t *outlen, uint8_t *status);

int jtagcmd_is_on(void);
void jtagcmd_off(void);

#endif
