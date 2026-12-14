/*
 * The Werkzeug (machdyne/werkzeug, RP2040) as the machprog firmware sees
 * it. See docs/boards/werkzeug.md.
 */

#ifndef BOARD_H
#define BOARD_H

#include "mpproto.h"

#define BOARD_ID        MP_BOARD_WERKZEUG
#define BOARD_NAME      "Werkzeug"
#define MP_FW_VERSION   0x0100      /* 1.0 */

/* the LEDs, active low */
#define PIN_LED         20          /* green */
#define PIN_LED_RED     21          /* red: lit while USB is not set up */

/* The PMOD's top row, the Sechs socket (module pins 1-4), as ldprog -w
 * and Machdyne BASIC use it:
 *   A GPIO19: Sechs SCL, MMOD SS
 *   B GPIO17: Sechs SDA, MMOD MOSI
 *   C GPIO15:            MMOD MISO
 *   D GPIO13:            MMOD SCK */
#define PIN_SCL         19
#define PIN_SDA         17
#define PIN_SS          19
#define PIN_MOSI        17
#define PIN_MISO        15
#define PIN_SCK         13
/* The Sechs bus on the RP2040's internal pull-ups (50-80K): slow, as on
 * the Schnecke; SCK (D) is pulled down during I2C, so an MMOD in the
 * socket sees no clock while SCL toggles its SS */
#define I2C_QUARTER_US  25          /* about 10 kHz */
#define I2C_KHZ         10
#define PIN_I2C_QUIET   13

/* The GPIO header's top row, pins 1-4 (GPIO0-3):
 *   SWIO:  1 SWIO (GPIO0), 3 RESETN (GPIO2, open drain), as Machdyne BASIC
 *   JTAG:  1 TCK, 2 TDI, 3 TDO, 4 TMS, as DirtyJTAG */
#define PIN_SWIO        0
#define PIN_TRESET      2
#define PIN_TCK         0
#define PIN_TDI         1
#define PIN_TDO         2
#define PIN_TMS         3

#define BOARD_CAPS (MP_CAP_TRESET | MP_CAP_SWIO | MP_CAP_I2C | MP_CAP_SPI | MP_CAP_JTAG)

#define MP_SERIAL_CHARS 16

#endif
