/*
 * machprog firmware for the Werkzeug (RP2040). See docs/boards/werkzeug.md
 * and docs/protocol.md.
 *
 * Core 0 runs USB (TinyUSB, usb.c): the protocol's feature reports go
 * into mpdev.c under a lock, so the host always gets an answer (BUSY
 * while a command runs). Core 1 runs the commands (mpdev_poll) and the
 * LEDs:
 *   the Sechs bus (i2cm.c, i2ccmds.c) and SPI with the MMOD engine
 *     (spicmds.c) on the PMOD's top row;
 *   SWIO (swio.c), the CH32 debug module and programming (ch32dbg.c,
 *     dbgcmds.c), and JTAG (jtagcmds.c) on the GPIO header's pins 1-4.
 * Every pin a command does not use stays a floating input (the Sechs pins
 * pulled up while I2C has them), and pins shared by two functions are
 * released by one before the other takes them.
 */

#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/binary_info.h"
#include "hardware/watchdog.h"
#include "hardware/clocks.h"
#include "hardware/structs/vreg_and_chip_reset.h"
#include "tusb.h"

#include "mpproto.h"
#include "mpdev.h"
#include "board.h"

/* how to use it, for Toolbelt's about page and picotool info, one fact a
 * line; GCC lists one file's features last first, so bottom up */
bi_decl(bi_program_feature("machprog bootloader: back to the Toolbelt menu"));
bi_decl(bi_program_feature("JTAG: GPIO header pins 1-4 (TCK, TDI, TDO, TMS)"));
bi_decl(bi_program_feature("CH32V003 SWIO: GPIO header pin 1, RESETN on pin 3"));
bi_decl(bi_program_feature("MMOD and Sechs: the Pmod top row (pins 1-4)"));
bi_decl(bi_program_feature("Host tool: machprog (USB HID, no driver needed)"));
#include "swio.h"
#include "ch32dbg.h"
#include "dbgcmds.h"
#include "i2cm.h"
#include "i2ccmds.h"
#include "spicmds.h"
#include "jtagcmds.h"

void usb_lock_init(void);
void mpdev_port_lock(void);
void mpdev_port_unlock(void);
void usb_serial_init(void);
int usb_reboot_pending(void);
void usb_reboot_now(void);

static inline uint32_t ms_now(void) { return to_ms_since_boot(get_absolute_time()); }

/* the watchdog: fed by core 1's loop and every long wait; 4 s */
#define WDT_FEED()  watchdog_update()

/* ---- LEDs (active low) ---- */

static volatile uint8_t led_mode = MP_LED_AUTO;
static uint32_t led_dark_until;

static void led_put(int pin, int on) { gpio_put(pin, !on); }

static void led_update(void)
{
	uint32_t now = ms_now();
	int on;
	if (led_mode == MP_LED_ON) on = 1;
	else if (led_mode == MP_LED_OFF) on = 0;
	else if (led_mode == MP_LED_BLINK) on = (now / 63) & 1;
	else if (!tud_mounted()) on = (now / 500) & 1;
	else on = (int32_t)(now - led_dark_until) >= 0;
	led_put(PIN_LED, on);
	led_put(PIN_LED_RED, !tud_mounted());
}

/* ---- why it started ---- */

static uint8_t reset_cause;

static void reset_cause_init(void)
{
	uint32_t r = vreg_and_chip_reset_hw->chip_reset;
	if (watchdog_enable_caused_reboot()) reset_cause = MP_RESET_WATCHDOG;
	else if (watchdog_caused_reboot()) reset_cause = MP_RESET_SOFTWARE;   /* Toolbelt, a reboot */
	else if (r & VREG_AND_CHIP_RESET_CHIP_RESET_HAD_POR_BITS) reset_cause = MP_RESET_POWER;
	else if (r & VREG_AND_CHIP_RESET_CHIP_RESET_HAD_RUN_BITS) reset_cause = MP_RESET_PIN;
	else reset_cause = MP_RESET_OTHER;
}

/* ---- commands ---- */

static uint8_t cmd_info(uint8_t *out, uint8_t *outlen)
{
	memset(out, 0, MP_INFO_LEN);
	out[MP_INFO_PROTO] = MP_PROTO_VERSION;
	out[MP_INFO_BOARD] = BOARD_ID;
	mp_put16(out + MP_INFO_FW, MP_FW_VERSION);
	mp_put32(out + MP_INFO_UPTIME, ms_now());
	mp_put16(out + MP_INFO_VDD, 0);         /* not measured on the RP2040 */
	out[MP_INFO_TPOWER] = 1;                /* not switched: always on */
	out[MP_INFO_LED] = led_mode;
	mp_put32(out + MP_INFO_CMDS, mpdev_count.cmds);
	mp_put32(out + MP_INFO_DUPS, mpdev_count.dups);
	mp_put32(out + MP_INFO_BAD, mpdev_count.bad);
	mp_put32(out + MP_INFO_REJECTED, mpdev_count.rejected);
	memcpy(out + MP_INFO_NAME, BOARD_NAME, sizeof(BOARD_NAME) - 1);
	out[MP_INFO_SWIO] = (uint8_t)swio_is_on();
	out[MP_INFO_RESET] = reset_cause;
	mp_put32(out + MP_INFO_CAPS, BOARD_CAPS);
	out[MP_INFO_BUTTON] = 0;
	out[MP_INFO_I2C_KHZ] = i2ccmd_khz(0);
	*outlen = MP_INFO_LEN;
	return MP_ST_OK;
}

static uint8_t cmd_ping(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < 2) return MP_ST_BAD_ARG;
	uint16_t delay = mp_get16(in);
	if (delay > MP_PING_DELAY_MAX) return MP_ST_BAD_ARG;
	while (delay) {
		uint16_t d = delay > 100 ? 100 : delay;
		sleep_ms(d);
		WDT_FEED();
		delay -= d;
	}
	memcpy(out, in + 2, inlen - 2);
	*outlen = inlen - 2;
	return MP_ST_OK;
}

/* no target power switch: POWER answers queries only */
static uint8_t cmd_power(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < 1 || in[0] > MP_POWER_QUERY) return MP_ST_BAD_ARG;
	if (in[0] != MP_POWER_QUERY) return MP_ST_UNSUPPORTED;
	memset(out, 0, MP_PWR_LEN);
	out[MP_PWR_STATE] = 1;
	*outlen = MP_PWR_LEN;
	return MP_ST_OK;
}

static uint8_t cmd_led(const uint8_t *in, uint8_t inlen)
{
	if (inlen < 1 || in[0] > MP_LED_BLINK) return MP_ST_BAD_ARG;
	led_mode = in[0];
	return MP_ST_OK;
}

/* ---- SWIO and the CH32 commands ---- */

/* SWIO and JTAG share header pins 1 and 3 */
static int swio_ready(void)
{
	jtagcmd_off();
	swio_on();
	return 1;
}

static uint8_t cmd_swio(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < 1 || in[0] > 1) return MP_ST_BAD_ARG;
	if (in[0]) swio_ready();
	else swio_off();
	out[0] = (uint8_t)swio_is_on();
	*outlen = 1;
	return MP_ST_OK;
}

static uint8_t cmd_swio_timing(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen) {
		if (inlen != MP_TM_LEN || swio_set_timing(in)) return MP_ST_BAD_ARG;
	}
	memcpy(out, swio_tm, MP_TM_LEN);
	*outlen = MP_TM_LEN;
	return MP_ST_OK;
}

static uint8_t cmd_dmi(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	int n = inlen / 6;
	if (!n || inlen % 6 || n > MP_DMI_MAX) return MP_ST_BAD_ARG;
	for (int i = 0; i < n; i++)
		if (in[6 * i] > MP_DMI_READ) return MP_ST_BAD_ARG;
	swio_ready();

	uint8_t done = 0, failed = 0, *p = out + 2;
	for (int i = 0; i < n && !failed; i++) {
		const uint8_t *op = in + 6 * i;
		if (op[0] == MP_DMI_WRITE) {
			failed = swio_write(op[1], mp_get32(op + 2)) ? 1 : 0;
		} else {
			uint32_t v = 0;
			failed = swio_read(op[1], &v) ? 1 : 0;
			if (!failed) { mp_put32(p, v); p += 4; }
		}
		if (!failed) done++;
	}
	out[0] = done;
	out[1] = failed;
	*outlen = (uint8_t)(p - out);
	return MP_ST_OK;
}

static uint8_t cmd_swio_test(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < 4) return MP_ST_BAD_ARG;
	uint32_t n = mp_get32(in);
	if (n > MP_SWIO_TEST_MAX) return MP_ST_BAD_ARG;
	swio_ready();
	swio_link_test(n, out);
	*outlen = MP_LT_LEN;
	return MP_ST_OK;
}

static uint8_t cmd_swio_raw(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < 6 || in[0] > MP_DMI_READ) return MP_ST_BAD_ARG;
	swio_ready();
	uint32_t v = mp_get32(in + 2);
	int r = in[0] == MP_DMI_WRITE ? swio_write(in[1], v) : swio_read(in[1], &v);
	out[0] = r ? 0 : 1;
	mp_put32(out + 1, v);
	out[5] = swio_ncap;
	memcpy(out + 6, swio_cap, swio_ncap);
	*outlen = 6 + swio_ncap;
	return MP_ST_OK;
}

/* hooks for ch32dbg.c and dbgcmds.c */
int dbg_dmi_write(uint8_t reg, uint32_t val) { WDT_FEED(); return swio_write(reg, val); }
int dbg_dmi_read(uint8_t reg, uint32_t *val) { WDT_FEED(); return swio_read(reg, val); }

void dbg_delay_us(uint32_t us)
{
	while (us > 50000) { busy_wait_us(50000); WDT_FEED(); us -= 50000; }
	busy_wait_us(us);
	WDT_FEED();
}

/* no power switch: the target is always powered; only the link */
void dbg_target_power(int on)
{
	if (on) swio_ready();
	else swio_off();
}

int dbg_have_reset(void) { return 1; }

/* RESETN on header pin 3: open drain, low or released */
void dbg_reset_line(int hold)
{
	jtagcmd_off();
	gpio_init(PIN_TRESET);
	gpio_put(PIN_TRESET, 0);
	gpio_set_dir(PIN_TRESET, hold ? GPIO_OUT : GPIO_IN);
}

int dbgcmd_swio_ready(void) { return swio_ready(); }

uint32_t dbg_us(void) { return time_us_32(); }

/* ---- PROFILE ---- */

static uint32_t handler_us, handler_cmds;

static uint8_t cmd_profile(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	mp_put32(out + MP_PF_HANDLER_US, handler_us);
	mp_put32(out + MP_PF_COMMANDS, handler_cmds);
	mp_put32(out + MP_PF_GETS, mpdev_count.gets);
	mp_put32(out + MP_PF_BUSY_GETS, mpdev_count.busy_gets);
	mp_put32(out + MP_PF_SWIO_PACKETS, swio_packets);
	mp_put32(out + MP_PF_SWIO_BAD, swio_bad);
	mp_put32(out + MP_PF_PRECHECK_US, dbg_prof.precheck_us);
	mp_put32(out + MP_PF_ERASE_US, dbg_prof.erase_us);
	mp_put32(out + MP_PF_PROGRAM_US, dbg_prof.program_us);
	mp_put32(out + MP_PF_VERIFY_US, dbg_prof.verify_us);
	mp_put32(out + MP_PF_READ_US, dbg_prof.read_us);
	mp_put32(out + MP_PF_WAITS, dbg_prof.waits);
	mp_put32(out + MP_PF_PAGES, dbg_prof.pages);
	mp_put32(out + MP_PF_FALLBACKS, dbg_prof.fallbacks);
	*outlen = MP_PF_LEN;
	if (inlen >= 1 && in[0]) {
		handler_us = handler_cmds = 0;
		mpdev_port_lock();
		mpdev_count.gets = mpdev_count.busy_gets = 0;
		mpdev_port_unlock();
		swio_packets = swio_bad = 0;
		memset(&dbg_prof, 0, sizeof(dbg_prof));
	}
	return MP_ST_OK;
}

/* ---- the Sechs bus: open drain on the internal pull-ups ---- */

static void od_pin(uint pin, int release)
{
	if (release) {
		gpio_set_dir(pin, GPIO_IN);
		gpio_set_pulls(pin, true, false);
	} else {
		gpio_put(pin, 0);
		gpio_set_dir(pin, GPIO_OUT);
	}
}

static int i2c_pins;            /* SCL and SDA set up as GPIOs */

static void i2c_pins_init(void)
{
	if (i2c_pins) return;
	gpio_init(PIN_SCL);
	gpio_init(PIN_SDA);
	od_pin(PIN_SCL, 1);
	od_pin(PIN_SDA, 1);
	i2c_pins = 1;
}

void i2cm_scl(int release) { i2c_pins_init(); od_pin(PIN_SCL, release); }
void i2cm_sda(int release) { i2c_pins_init(); od_pin(PIN_SDA, release); }
int i2cm_scl_in(void) { return gpio_get(PIN_SCL) ? 1 : 0; }
int i2cm_sda_in(void) { return gpio_get(PIN_SDA) ? 1 : 0; }

static uint16_t i2c_quarter_us = I2C_QUARTER_US;
void i2cm_delay(void) { busy_wait_us(i2c_quarter_us); }
void i2cm_delay_us(uint32_t us) { dbg_delay_us(us); }

uint8_t i2ccmd_khz(uint8_t khz)
{
	if (khz) i2c_quarter_us = 250u / khz ? 250u / khz : 1;
	return (uint8_t)(250u / i2c_quarter_us);
}

int i2ccmd_ready(void)
{
	spicmd_off();               /* the socket's pins: I2C's now */
	i2c_pins = 0;
	i2c_pins_init();
	gpio_init(PIN_I2C_QUIET);   /* SCK held low: an MMOD sees no clock */
	gpio_set_pulls(PIN_I2C_QUIET, false, true);
	return 1;
}

/* ---- the bit-banged clocks (SPI, JTAG) ----
 * A bit takes two waits of w cycles and the loop's own cycles, measured in
 * the emulator (fw/rp2040/test/emu, mp-measure.ts; to confirm on the board,
 * docs/boards/werkzeug-hwtest.md W6): about 11 for SPI, 50 for JTAG. The
 * clock chosen is the fastest not above the one asked; *khz becomes it. */
#define SPI_LOOP_CYCLES     11
#define JTAG_LOOP_CYCLES    50

static uint32_t clock_wait(uint32_t want_khz, uint32_t loop, uint16_t *khz)
{
	uint32_t c = clock_get_hz(clk_sys) / 1000;          /* cycles per ms */
	uint32_t per = (c + want_khz - 1) / want_khz;       /* cycles per bit, at least */
	/* busy_wait_at_least_cycles(w) waits 2, 5, 8, ... cycles: w on that grid */
	uint32_t w = 2;
	if (per > 2 * w + loop) w += 3 * ((per - 2 * w - loop + 5) / 6);
	*khz = (uint16_t)(c / (2 * w + loop));
	return w;
}

/* ---- SPI on the socket: bit-banged on any of the four pins ---- */

static uint8_t spi_mode;
static uint32_t spi_half;       /* half a clock, CPU cycles */

int spicmd_claim(void)
{
	i2cm_release();
	i2c_pins = 0;
	return 1;
}

void spih_ss(int level)
{
	gpio_put(PIN_SS, level);
	gpio_set_dir(PIN_SS, GPIO_OUT);
}

void spih_miso_pull(int down)
{
	gpio_set_pulls(PIN_MISO, false, down != 0);
}

void spih_enable(int on, uint8_t mode, uint16_t *khz)
{
	const uint pins[4] = { PIN_SS, PIN_MOSI, PIN_MISO, PIN_SCK };
	if (!on) {
		for (int i = 0; i < 4; i++) {
			gpio_init(pins[i]);
			gpio_set_pulls(pins[i], false, false);
		}
		gpio_set_pulls(PIN_SS, true, false);   /* as the module's pull-up */
		return;
	}
	spi_half = clock_wait(*khz ? *khz : 1, SPI_LOOP_CYCLES, khz);
	spi_mode = mode & 3;

	for (int i = 0; i < 4; i++) {
		gpio_init(pins[i]);
		gpio_set_pulls(pins[i], false, false);
	}
	gpio_put(PIN_SCK, spi_mode & 2 ? 1 : 0);    /* CPOL: the idle level */
	gpio_set_dir(PIN_SCK, GPIO_OUT);
	gpio_put(PIN_MOSI, 1);
	gpio_set_dir(PIN_MOSI, GPIO_OUT);
	gpio_put(PIN_SS, 1);
	gpio_set_dir(PIN_SS, GPIO_OUT);
	gpio_set_drive_strength(PIN_SCK, GPIO_DRIVE_STRENGTH_8MA);
	gpio_set_slew_rate(PIN_SCK, GPIO_SLEW_RATE_FAST);
}

void __not_in_flash_func(spih_xfer)(const uint8_t *w, uint8_t *r, int n)
{
	const uint32_t sck = 1u << PIN_SCK, mosi = 1u << PIN_MOSI, miso = 1u << PIN_MISO;
	const int cpol = spi_mode >> 1, cpha = spi_mode & 1;
	const uint32_t half = spi_half;
	for (int i = 0; i < n; i++) {
		uint8_t o = w ? w[i] : 0xff, v = 0;
		for (int b = 7; b >= 0; b--) {
			uint32_t bit = (o >> b) & 1;
			if (!cpha) {
				/* mode 0/2: data out, then the leading edge samples */
				if (bit) sio_hw->gpio_set = mosi; else sio_hw->gpio_clr = mosi;
				busy_wait_at_least_cycles(half);
				sio_hw->gpio_togl = sck;
				v = (uint8_t)(v << 1 | ((sio_hw->gpio_in & miso) ? 1 : 0));
				busy_wait_at_least_cycles(half);
				sio_hw->gpio_togl = sck;
			} else {
				/* mode 1/3: the leading edge shifts out, the trailing samples */
				sio_hw->gpio_togl = sck;
				if (bit) sio_hw->gpio_set = mosi; else sio_hw->gpio_clr = mosi;
				busy_wait_at_least_cycles(half);
				sio_hw->gpio_togl = sck;
				v = (uint8_t)(v << 1 | ((sio_hw->gpio_in & miso) ? 1 : 0));
				busy_wait_at_least_cycles(half);
			}
		}
		if (r) r[i] = v;
	}
	(void)cpol;
}

void spih_delay_us(uint32_t us) { busy_wait_us(us); }

uint32_t spih_ms(void)
{
	WDT_FEED();
	uint32_t now = ms_now();
	if (led_mode == MP_LED_AUTO) led_put(PIN_LED, (now >> 6) & 1);
	else led_update();
	return now;
}

/* ---- JTAG on the header: TCK 1, TDI 2, TDO 3, TMS 4 ---- */

static uint32_t jtag_half;

int jtagcmd_claim(void)
{
	swio_off();                 /* SWIO and RESETN share pins 1 and 3 */
	dbg_halted = 0;
	return 1;
}

void jtagh_enable(int on, uint16_t *khz)
{
	const uint pins[4] = { PIN_TCK, PIN_TDI, PIN_TDO, PIN_TMS };
	for (int i = 0; i < 4; i++) {
		gpio_init(pins[i]);
		gpio_set_pulls(pins[i], false, false);
	}
	if (!on) return;
	/* 10 kHz to about 2.3 MHz at 125 MHz */
	uint32_t want = *khz ? *khz : 10;
	if (want < 10) want = 10;
	jtag_half = clock_wait(want, JTAG_LOOP_CYCLES, khz);
	gpio_put(PIN_TCK, 0);
	gpio_set_dir(PIN_TCK, GPIO_OUT);
	gpio_put(PIN_TMS, 1);
	gpio_set_dir(PIN_TMS, GPIO_OUT);
	gpio_put(PIN_TDI, 1);
	gpio_set_dir(PIN_TDI, GPIO_OUT);
	gpio_set_pulls(PIN_TDO, true, false);   /* no chain: TDO reads 1 */
	gpio_set_drive_strength(PIN_TCK, GPIO_DRIVE_STRENGTH_8MA);
	gpio_set_slew_rate(PIN_TCK, GPIO_SLEW_RATE_FAST);
}

int __not_in_flash_func(jtagh_cycle)(int tms, int tdi)
{
	const uint32_t half = jtag_half;
	if (tms) sio_hw->gpio_set = 1u << PIN_TMS; else sio_hw->gpio_clr = 1u << PIN_TMS;
	if (tdi) sio_hw->gpio_set = 1u << PIN_TDI; else sio_hw->gpio_clr = 1u << PIN_TDI;
	busy_wait_at_least_cycles(half);
	int tdo = (sio_hw->gpio_in >> PIN_TDO) & 1;
	sio_hw->gpio_set = 1u << PIN_TCK;
	busy_wait_at_least_cycles(half);
	sio_hw->gpio_clr = 1u << PIN_TCK;
	return tdo;
}

void jtagh_tick(void)
{
	WDT_FEED();
	if (led_mode == MP_LED_AUTO) led_put(PIN_LED, (ms_now() >> 6) & 1);
}

/* ---- the dispatch, on core 1 ---- */

static uint8_t handler(uint8_t cmd, const uint8_t *in, uint8_t inlen,
                       uint8_t *out, uint8_t *outlen)
{
	uint8_t st;
	led_dark_until = ms_now() + 40;
	if (led_mode == MP_LED_AUTO) led_put(PIN_LED, 0);

	handler_cmds++;
	uint32_t t0 = dbg_us();
	if (dbgcmd_handle(cmd, in, inlen, out, outlen, &st)) {
		handler_us += dbg_us() - t0;
		return st;
	}
	if (cmd == MP_CMD_PROFILE) return cmd_profile(in, inlen, out, outlen);
	if (i2ccmd_handle(cmd, in, inlen, out, outlen, &st)) return st;
	if (spicmd_handle(cmd, in, inlen, out, outlen, &st)) return st;
	if (jtagcmd_handle(cmd, in, inlen, out, outlen, &st)) return st;

	switch (cmd) {
	case MP_CMD_INFO:        return cmd_info(out, outlen);
	case MP_CMD_PING:        return cmd_ping(in, inlen, out, outlen);
	case MP_CMD_POWER:       return cmd_power(in, inlen, out, outlen);
	case MP_CMD_LED:         return cmd_led(in, inlen);
	case MP_CMD_SWIO:        return cmd_swio(in, inlen, out, outlen);
	case MP_CMD_SWIO_TIMING: return cmd_swio_timing(in, inlen, out, outlen);
	case MP_CMD_DMI:         return cmd_dmi(in, inlen, out, outlen);
	case MP_CMD_SWIO_TEST:   return cmd_swio_test(in, inlen, out, outlen);
	case MP_CMD_SWIO_RAW:    return cmd_swio_raw(in, inlen, out, outlen);
	default:                 return MP_ST_BAD_CMD;
	}
}

static void core1_main(void)
{
	for (;;) {
		WDT_FEED();
		mpdev_poll(handler);
		led_update();
	}
}

/* ---- core 0: USB ---- */

int main(void)
{
	reset_cause_init();

	gpio_init(PIN_LED);
	gpio_init(PIN_LED_RED);
	gpio_set_dir(PIN_LED, GPIO_OUT);
	gpio_set_dir(PIN_LED_RED, GPIO_OUT);
	led_put(PIN_LED, 1);
	led_put(PIN_LED_RED, 1);

	/* every target pin a floating input (the reset state) until a
	 * command uses it; GPIO0-3 and the socket's pins are not touched */

	usb_lock_init();
	usb_serial_init();
	watchdog_enable(4000, true);
#ifndef MP_SINGLE_CORE
	multicore_launch_core1(core1_main);
#else
	(void)core1_main;
#endif

	tud_init(0);
	for (;;) {
		tud_task();
#ifdef MP_SINGLE_CORE
		/* the emulator build (rp2040js runs one core): the commands here,
		 * between USB's turns; a long command holds USB off meanwhile */
		WDT_FEED();
		mpdev_poll(handler);
		led_update();
#endif
		if (usb_reboot_pending()) {
			uint32_t t = ms_now();
			while (ms_now() - t < 20) tud_task();  /* the status stage goes out */
			usb_reboot_now();
		}
	}
}
