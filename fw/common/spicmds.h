/*
 * spicmds: SPI on the 6-pin socket (SPI_CONFIG, SPI_XFER, and the MMOD
 * engine: SPI_LOAD, SPI_OP, SPI_CRC), with the chip
 * select rules of MMOD and MMOD-D (bus/mp_spi.h, docs/protocol.md
 * section 8). Hardware-independent: the firmware gives it the pin and
 * peripheral hooks below; the host tests give it a simulated MMOD-D.
 */

#ifndef SPICMDS_H
#define SPICMDS_H

#include <stdint.h>

/* ---- hooks, provided by the caller ---- */

/* on: claim the socket pins for SPI (SCK and MOSI driven, SCK at its idle
 * level for mode; MISO an input; SS driven) at the fastest clock not
 * above *khz, which it sets to the clock chosen. off: every socket pin an
 * input. */
void spih_enable(int on, uint8_t mode, uint16_t *khz);
void spih_ss(int level);                /* drive SS: 0 low, 1 high */
void spih_miso_pull(int down);          /* MISO: pulled down, or floating */
/* n bytes in both directions: w NULL sends 0xFF, r NULL discards */
void spih_xfer(const uint8_t *w, uint8_t *r, int n);
void spih_delay_us(uint32_t us);
/* milliseconds since start; called in every long loop (busy polls, CRCs),
 * so it also feeds the watchdog and shows activity on the LED */
uint32_t spih_ms(void);

/* the caller: may SPI have the socket now? (frees it from other uses) */
int spicmd_claim(void);

/* ---- for the caller ---- */

/* 1 if cmd is one of these commands (and ran: *status is set), 0 if not */
int spicmd_handle(uint8_t cmd, const uint8_t *in, uint8_t inlen,
                  uint8_t *out, uint8_t *outlen, uint8_t *status);

int spicmd_is_on(void);
void spicmd_off(void);                  /* ends any transaction, releases the pins */

#endif
