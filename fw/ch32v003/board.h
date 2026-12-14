/*
 * The boards this firmware runs on, as the firmware sees them.
 * See docs/boards/wolfskralle.md and docs/boards/schnecke.md.
 *
 *   make BOARD=wolfskralle      (the default; Wolfskralle v0)
 *   make BOARD=wolfskralle-v1
 *   make BOARD=schnecke
 *
 * Each board sets its pins and HAVE_* switches; the rest of the firmware
 * only looks at those, never at the board's name.
 */

#ifndef BOARD_H
#define BOARD_H

#include "mpproto.h"

/* ------------------------------------------------------------------ */
#if defined(BOARD_SCHNECKE)

#define BOARD_ID        MP_BOARD_SCHNECKE
#define BOARD_NAME      "Schnecke"
#define STR_PRODUCT     u"Schnecke"

#define PIN_LED         PD2     /* D1 through R1 1K5, high = on */
#define PIN_BUTTON      PD7     /* SW3 to GND (NRST must be off: docs/boards/schnecke.md) */

/* The 6-pin socket (MMOD / Sechs): pin 1 PC0, 2 PC6, 3 PC7, 4 PC5.
 * Sechs: A = SCL on PC0, B = SDA on PC6. No external pull-ups: the
 * internal ones (tens of kilohms) hold the lines up, so the bus is slow. */
#define PIN_SCL         PC0
#define PIN_SDA         PC6
#define I2C_PULLUP_INTERNAL 1
#define I2C_QUARTER_US  25      /* a quarter bit: about 10 kHz */
#define I2C_KHZ         10
/* An MMOD in the socket sees Sechs traffic too: SCL is its SS. During
 * I2C, its SCK (pin 4, Sechs D) is held low by the internal pull-down,
 * so the selected memory sees no clock edge; a Sechs module only sees a
 * weak pull on a line it may transmit on, as the Sechs spec allows. */
#define PIN_I2C_QUIET   PC5

/* MMOD: SPI1 on its default pins, SS a GPIO */
#define PIN_SS          PC0
#define PIN_SCK         PC5
#define PIN_MOSI        PC6
#define PIN_MISO        PC7

#define HAVE_TPOWER     0       /* the socket's 3V3 is always on */
#define HAVE_TRESET     0
#define HAVE_SWIO       0       /* phase 4: single-pin SWIO on PC0 (docs/roadmap.md) */
#define HAVE_BUTTON     1
#define HAVE_SPI        1

/* ------------------------------------------------------------------ */
#else /* the Wolfskralle */

#if defined(BOARD_WOLFSKRALLE_V1)
#define BOARD_ID        MP_BOARD_WOLFSKRALLE_V1
#else
#define BOARD_WOLFSKRALLE_V0 1
#define BOARD_ID        MP_BOARD_WOLFSKRALLE_V0
#endif
#define BOARD_NAME      "Wolfskralle"
#define STR_PRODUCT     u"Wolfskralle"

#define PIN_LED         PD0     /* white LED D3, high = on */
#define PIN_TPWRON      PD2     /* target power, high = on (R9 pulls it high) */
#define PIN_TSWO        PC1     /* 100R to TSWIO (Zwölf pin 10) */
#define PIN_TSWI        PC2     /* 100R to TSWIO */

/* SWIO uses both, through TIM2 (partial remap 1), whose channels fix the
 * roles; the schematic's names TSWO/TSWI are the other way round, which
 * does not matter, as the two 100R make the network symmetric */
#define PIN_SWIO_OUT    PC2     /* TIM2 CH2: pulses, open drain */
#define PIN_SWIO_IN     PC1     /* TIM2 CH4: input capture */

/* Zwölf pins 1 (A, Sechs SCL) and 2 (B, SDA), 10K pull-ups to TPWR */
#define PIN_SCL         PC5
#define PIN_SDA         PC6
#define I2C_PULLUP_INTERNAL 0
#define I2C_QUARTER_US  6       /* about 40 kHz */
#define I2C_KHZ         40

#define HAVE_TPOWER     1
#define HAVE_SWIO       1
#define HAVE_BUTTON     0
#define HAVE_SPI        0

#if defined(BOARD_WOLFSKRALLE_V1)
/* v1 connects TRESET (Zwölf pin 11) to the MCU: set the pin here when the
 * v1 schematic is final (PC0, PC3, PC4 or PC7 are free on v0). */
#ifndef PIN_TRESET
#error "BOARD_WOLFSKRALLE_V1: define PIN_TRESET in board.h"
#endif
#define HAVE_TRESET     1
#else
#define HAVE_TRESET     0       /* v0: TRESET is not connected (hardware bug) */
#endif

#endif /* boards */

/* ------------------------------------------------------------------ */

/* USB (rv003usb), the same on every board: PD3 D+, PD4 D-, PD5 the 1K5
 * pull-up on D- (usb_config.h) */

/* the watchdog: fed by the main loop, every SWIO packet and long waits */
#define WDT_FEED()      (IWDG->CTLR = 0xAAAA)

#define BOARD_CAPS ( \
	(HAVE_TPOWER ? MP_CAP_TPOWER : 0) | \
	(HAVE_TRESET ? MP_CAP_TRESET : 0) | \
	(HAVE_SWIO   ? MP_CAP_SWIO   : 0) | \
	(HAVE_BUTTON ? MP_CAP_BUTTON : 0) | \
	(HAVE_SPI    ? MP_CAP_SPI    : 0) | \
	MP_CAP_I2C)

#endif
