/*
 * machprog firmware for the CH32V003 programmers: Wolfskralle and
 * Schnecke (board.h). See docs/firmware.md and docs/protocol.md.
 *
 * USB (rv003usb, HID feature reports) and the protocol (mpdev.c); target
 * power, the LED, the button and the supply measurement; SWIO (swio.c),
 * the debug module and programming (ch32dbg.c, dbgcmds.c) behind the
 * write gate; the Sechs bus (i2cm.c, i2ccmds.c). What a board has is set
 * by its HAVE_* switches in board.h.
 */

#include "ch32fun.h"
#include <string.h>
#include "rv003usb.h"
#include "usb_config.h"
#include "mpproto.h"
#include "mpdev.h"
#include "board.h"
#if HAVE_SWIO
#include "swio.h"
#include "ch32dbg.h"
#include "dbgcmds.h"
#endif
#include "i2cm.h"
#include "i2ccmds.h"
#if HAVE_SPI
#include "spicmds.h"
#endif

/* ---- time ---- */

static uint32_t ms_now;              /* ms since start */
static uint32_t tick_last, tick_acc;

static void tick(void)
{
	uint32_t now = SysTick->CNT;
	tick_acc += now - tick_last;
	tick_last = now;
	if (tick_acc >= DELAY_MS_TIME) {
		ms_now += tick_acc / DELAY_MS_TIME;
		tick_acc %= DELAY_MS_TIME;
	}
}

/* ---- supply voltage: the 1.2 V internal reference on ADC channel 8 ---- */

#define VREFINT_MV 1200

static void vdd_init(void)
{
	funAnalogInit();
	ADC1->SAMPTR2 = (ADC1->SAMPTR2 & ~(7u << (3 * 8))) | (6u << (3 * 8)); /* 73 cycles */
	ADC1->CTLR2 |= ADC_TSVREFE;
}

static uint16_t vdd_mv(void)
{
	int raw = funAnalogRead(8);      /* 10 bits */
	if (raw <= 0) return 0;
	return (uint16_t)((uint32_t)VREFINT_MV * 1023 / (uint32_t)raw);
}

/* ---- target power ---- */

#if HAVE_TPOWER
static uint8_t tpower;

static void tpower_set(int on)
{
	if (!on) {
		swio_off();             /* never drive the pins of an unpowered target */
		dbg_halted = 0;
	}
	tpower = on ? 1 : 0;
	funDigitalWrite(PIN_TPWRON, on ? FUN_HIGH : FUN_LOW);
}
#else
#define tpower 1                /* always on: nothing to switch */
#endif

/* ---- the button ---- */

static uint8_t button_pressed(void)
{
#if HAVE_BUTTON
	return funDigitalRead(PIN_BUTTON) ? 0 : 1;   /* to GND when pressed */
#else
	return 0;
#endif
}

/* ---- LED ---- */

static uint8_t led_mode = MP_LED_AUTO;
static uint32_t led_dark_until;      /* AUTO: dark briefly after each command */

static void led_update(void)
{
	int on;
	if (led_mode == MP_LED_ON) on = 1;
	else if (led_mode == MP_LED_OFF) on = 0;
	else if (led_mode == MP_LED_BLINK) on = (ms_now / 63) & 1;     /* 8 Hz */
	else if (!rv003usb_internal_data.my_address)
		on = (ms_now / 500) & 1;     /* not enumerated (yet): blink */
	else
		on = (int32_t)(ms_now - led_dark_until) >= 0;
	funDigitalWrite(PIN_LED, on ? FUN_HIGH : FUN_LOW);
}

/* ---- watchdog and reset cause ---- */

static uint8_t reset_cause;

/* 4 s: everything long feeds it (SWIO packets, the main loop, waits), so
 * only a hang lets it run out; it then restarts the Wolfskralle, which
 * reports why in INFO. Stopped while a debugger halts the CPU. */
static void watchdog_init(void)
{
	uint32_t f = RCC->RSTSCKR;
	reset_cause = (f & RCC_IWDGRSTF) ? MP_RESET_WATCHDOG :
	              (f & RCC_PORRSTF) ? MP_RESET_POWER :
	              (f & RCC_SFTRSTF) ? MP_RESET_SOFTWARE :
	              (f & RCC_PINRSTF) ? MP_RESET_PIN : MP_RESET_OTHER;
	RCC->RSTSCKR |= RCC_RMVF;

	__set_DEBUG_CR(__get_DEBUG_CR() | DBGMCU_IWDG_STOP);
	RCC->RSTSCKR |= RCC_LSION;
	while (!(RCC->RSTSCKR & RCC_LSIRDY)) ;
	IWDG->CTLR = 0x5555;                 /* unlock */
	IWDG->PSCR = IWDG_Prescaler_128;     /* 128 kHz / 128: 1 ms */
	IWDG->RLDR = 4000;
	IWDG->CTLR = 0xAAAA;
	IWDG->CTLR = 0xCCCC;                 /* start */
}

/* ---- serial number from the chip's unique ID ---- */

uint16_t mp_serial_desc[1 + MP_SERIAL_CHARS] __attribute__((aligned(4)));

static void serial_init(void)
{
	const uint32_t *uid = (const uint32_t *)0x1FFFF7E8;   /* ESIG_UNIID1 */
	uint32_t w[2] = { uid[0], uid[1] ^ uid[2] };
	mp_serial_desc[0] = (3 << 8) | (2 + 2 * MP_SERIAL_CHARS);
	for (int i = 0; i < MP_SERIAL_CHARS; i++) {
		uint32_t nib = (w[i / 8] >> (28 - 4 * (i % 8))) & 0xf;
		mp_serial_desc[1 + i] = nib < 10 ? '0' + nib : 'A' + nib - 10;
	}
}

/* ---- commands ---- */

static uint8_t cmd_info(uint8_t *out, uint8_t *outlen)
{
	memset(out, 0, MP_INFO_LEN);
	out[MP_INFO_PROTO] = MP_PROTO_VERSION;
	out[MP_INFO_BOARD] = BOARD_ID;
	mp_put16(out + MP_INFO_FW, MP_FW_VERSION);
	mp_put32(out + MP_INFO_UPTIME, ms_now);
	mp_put16(out + MP_INFO_VDD, vdd_mv());
	out[MP_INFO_TPOWER] = tpower;
	out[MP_INFO_LED] = led_mode;
	mp_put32(out + MP_INFO_CMDS, mpdev_count.cmds);
	mp_put32(out + MP_INFO_DUPS, mpdev_count.dups);
	mp_put32(out + MP_INFO_BAD, mpdev_count.bad);
	mp_put32(out + MP_INFO_REJECTED, mpdev_count.rejected);
	memcpy(out + MP_INFO_NAME, BOARD_NAME, sizeof(BOARD_NAME) - 1);
#if HAVE_SWIO
	out[MP_INFO_SWIO] = (uint8_t)swio_is_on();
#endif
	out[MP_INFO_RESET] = reset_cause;
	mp_put32(out + MP_INFO_CAPS, BOARD_CAPS);
	out[MP_INFO_BUTTON] = button_pressed();
	out[MP_INFO_I2C_KHZ] = I2C_KHZ;
	*outlen = MP_INFO_LEN;
	return MP_ST_OK;
}

static uint8_t cmd_ping(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < 2) return MP_ST_BAD_ARG;
	uint16_t delay = mp_get16(in);
	if (delay > MP_PING_DELAY_MAX) return MP_ST_BAD_ARG;
	while (delay) {                  /* in steps, feeding the watchdog */
		uint16_t d = delay > 100 ? 100 : delay;
		Delay_Ms(d);
		WDT_FEED();
		delay -= d;
	}
	memcpy(out, in + 2, inlen - 2);
	*outlen = inlen - 2;
	return MP_ST_OK;
}

/* Switches target power and watches the supply for monitor_ms: the
 * target's capacitors charge from the same 3.3V rail as this MCU. */
static uint8_t cmd_power(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < 1 || in[0] > MP_POWER_QUERY) return MP_ST_BAD_ARG;
	uint16_t mon = inlen >= 3 ? mp_get16(in + 1) : 0;
	if (mon > MP_POWER_MON_MAX_MS) return MP_ST_BAD_ARG;

	uint16_t before = vdd_mv(), vmin = 0xffff;
	uint32_t sum = 0, n = 0;

	if (in[0] != MP_POWER_QUERY) {
#if HAVE_TPOWER
		tpower_set(in[0] == MP_POWER_ON);
#else
		return MP_ST_UNSUPPORTED;
#endif
	}

	uint32_t start = SysTick->CNT;
	while (mon && SysTick->CNT - start < (uint32_t)mon * DELAY_MS_TIME) {
		uint16_t v = vdd_mv();
		if (v < vmin) vmin = v;
		sum += v;
		n++;
	}

	out[MP_PWR_STATE] = tpower;
	mp_put16(out + MP_PWR_VDD_BEFORE, before);
	mp_put16(out + MP_PWR_VDD_MIN, n ? vmin : before);
	mp_put16(out + MP_PWR_VDD_AVG, n ? (uint16_t)(sum / n) : before);
	mp_put16(out + MP_PWR_SAMPLES, n > 0xffff ? 0xffff : (uint16_t)n);
	*outlen = MP_PWR_LEN;
	return MP_ST_OK;
}

static uint8_t cmd_led(const uint8_t *in, uint8_t inlen)
{
	if (inlen < 1 || in[0] > MP_LED_BLINK) return MP_ST_BAD_ARG;
	led_mode = in[0];
	return MP_ST_OK;
}

#if HAVE_SWIO
/* SWIO needs target power; switched on on first use */
static int swio_ready(void)
{
	if (!tpower) return 0;
	swio_on();
	return 1;
}

static uint8_t cmd_swio(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < 1 || in[0] > 1) return MP_ST_BAD_ARG;
	if (in[0]) {
		if (!swio_ready()) return MP_ST_NO_POWER;
	} else {
		swio_off();
	}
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
	if (!swio_ready()) return MP_ST_NO_POWER;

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
	if (!swio_ready()) return MP_ST_NO_POWER;
	swio_link_test(n, out);
	*outlen = MP_LT_LEN;
	return MP_ST_OK;
}

static uint8_t cmd_swio_raw(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < 6 || in[0] > MP_DMI_READ) return MP_ST_BAD_ARG;
	if (!swio_ready()) return MP_ST_NO_POWER;
	uint32_t v = mp_get32(in + 2);
	int r = in[0] == MP_DMI_WRITE ? swio_write(in[1], v) : swio_read(in[1], &v);
	out[0] = r ? 0 : 1;
	mp_put32(out + 1, v);
	out[5] = swio_ncap;
	memcpy(out + 6, swio_cap, swio_ncap);
	*outlen = 6 + swio_ncap;
	return MP_ST_OK;
}

/* ---- hooks for ch32dbg.c ---- */

int dbg_dmi_write(uint8_t reg, uint32_t val) { return swio_write(reg, val); }
int dbg_dmi_read(uint8_t reg, uint32_t *val) { return swio_read(reg, val); }
void dbg_delay_us(uint32_t us)
{
	Delay_Us(us);
	WDT_FEED();
}

void dbg_target_power(int on)
{
	tpower_set(on);
	if (on) swio_on();
}

int dbg_have_reset(void) { return HAVE_TRESET; }

void dbg_reset_line(int hold)
{
#if HAVE_TRESET
	/* open drain: low, or released (the module pulls RESETN up) */
	funDigitalWrite(PIN_TRESET, FUN_LOW);
	funPinMode(PIN_TRESET, hold ? GPIO_CFGLR_OUT_10Mhz_OD : GPIO_CFGLR_IN_FLOAT);
#else
	(void)hold;
#endif
}

/* ---- debug and flash commands: dbgcmds.c ---- */

int dbgcmd_swio_ready(void) { return swio_ready(); }

#endif /* HAVE_SWIO */

/* ---- PROFILE: where the time went ---- */

static uint32_t handler_us, handler_cmds;

/* a microsecond clock that keeps counting across SysTick's wrap (89 s) */
uint32_t dbg_us(void)
{
	static uint32_t last, us, rem;
	uint32_t now = SysTick->CNT, d = now - last + rem;
	last = now;
	us += d / (FUNCONF_SYSTEM_CORE_CLOCK / 1000000);
	rem = d % (FUNCONF_SYSTEM_CORE_CLOCK / 1000000);
	return us;
}

static uint8_t cmd_profile(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	mp_put32(out + MP_PF_HANDLER_US, handler_us);
	mp_put32(out + MP_PF_COMMANDS, handler_cmds);
	mp_put32(out + MP_PF_GETS, mpdev_count.gets);
	mp_put32(out + MP_PF_BUSY_GETS, mpdev_count.busy_gets);
#if HAVE_SWIO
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
#else
	memset(out + MP_PF_SWIO_PACKETS, 0, MP_PF_LEN - MP_PF_SWIO_PACKETS);
#endif
	*outlen = MP_PF_LEN;
	if (inlen >= 1 && in[0]) {
		handler_us = handler_cmds = 0;
		__disable_irq();
		mpdev_count.gets = mpdev_count.busy_gets = 0;
		__enable_irq();
#if HAVE_SWIO
		swio_packets = swio_bad = 0;
		memset(&dbg_prof, 0, sizeof(dbg_prof));
#endif
	}
	return MP_ST_OK;
}

/* ---- SPI on the socket (spicmds.c): SPI1 on its default pins ---- */

#if HAVE_SPI
int spicmd_claim(void)
{
	i2cm_release();         /* the Sechs bus lets go of pins 1 and 2 */
	return 1;
}

void spih_ss(int level)
{
	funDigitalWrite(PIN_SS, level ? FUN_HIGH : FUN_LOW);
	funPinMode(PIN_SS, GPIO_CFGLR_OUT_10Mhz_PP);
}

void spih_miso_pull(int down)
{
	if (down) {
		funDigitalWrite(PIN_MISO, FUN_LOW);     /* selects the pull-down */
		funPinMode(PIN_MISO, GPIO_CFGLR_IN_PUPD);
	} else {
		funPinMode(PIN_MISO, GPIO_CFGLR_IN_FLOAT);
	}
}

void spih_enable(int on, uint8_t mode, uint16_t *khz)
{
	if (!on) {
		SPI1->CTLR1 = 0;
		funPinMode(PIN_SCK, GPIO_CFGLR_IN_FLOAT);
		funPinMode(PIN_MOSI, GPIO_CFGLR_IN_FLOAT);
		funPinMode(PIN_MISO, GPIO_CFGLR_IN_FLOAT);
		funPinMode(PIN_SS, GPIO_CFGLR_IN_FLOAT);   /* the module's pull-up */
		return;
	}
	/* the fastest of 48 MHz / 2^(br+1) not above khz */
	uint32_t f = 24000;
	uint16_t br = 0;
	while (f > *khz && br < 7) { f /= 2; br++; }
	*khz = (uint16_t)f;

	RCC->APB2PCENR |= RCC_APB2Periph_SPI1;
	AFIO->PCFR1 &= ~AFIO_PCFR1_SPI1_REMAP;          /* PC5 SCK, PC6 MOSI, PC7 MISO */
	SPI1->CTLR1 = 0;
	SPI1->CTLR1 = (uint16_t)(SPI_CTLR1_MSTR | SPI_CTLR1_SSM | SPI_CTLR1_SSI |
	              (br << 3) | (mode & 3));          /* CPOL bit 1, CPHA bit 0 */
	SPI1->CTLR1 |= SPI_CTLR1_SPE;                   /* SCK now at its idle level */
	funPinMode(PIN_SCK, GPIO_CFGLR_OUT_50Mhz_AF_PP);
	funPinMode(PIN_MOSI, GPIO_CFGLR_OUT_50Mhz_AF_PP);
	funPinMode(PIN_MISO, GPIO_CFGLR_IN_FLOAT);
}

void spih_xfer(const uint8_t *w, uint8_t *r, int n)
{
	for (int i = 0; i < n; i++) {
		while (!(SPI1->STATR & SPI_STATR_TXE)) ;
		SPI1->DATAR = w ? w[i] : 0xff;
		while (!(SPI1->STATR & SPI_STATR_RXNE)) ;
		uint8_t v = (uint8_t)SPI1->DATAR;
		if (r) r[i] = v;
	}
	while (SPI1->STATR & SPI_STATR_BSY) ;
}

void spih_delay_us(uint32_t us) { Delay_Us(us); }

/* long MMOD operations (erase polls, CRCs over megabytes): keep the clock
 * and the watchdog going, and in auto mode blink the LED while busy */
uint32_t spih_ms(void)
{
	WDT_FEED();
	tick();
	if (led_mode == MP_LED_AUTO) funDigitalWrite(PIN_LED, (ms_now >> 6) & 1 ? FUN_HIGH : FUN_LOW);
	else led_update();
	return ms_now;
}
#endif

/* ---- the Sechs bus (i2cm.c, i2ccmds.c) on PIN_SCL and PIN_SDA ----
 * Open drain: pulled low, or released to the pull-ups: the board's (10K
 * on TPWR on the Wolfskralle), or the MCU's own (the Schnecke), which are
 * weak, hence the slower clock. The pins are floating inputs except
 * during a transaction, and only used with target power on. */

static void zp_pin(int pin, int release)
{
	if (release) {
#if I2C_PULLUP_INTERNAL
		funDigitalWrite(pin, FUN_HIGH);         /* selects the pull-up */
		funPinMode(pin, GPIO_CFGLR_IN_PUPD);
#else
		funPinMode(pin, GPIO_CFGLR_IN_FLOAT);
#endif
	} else {
		funDigitalWrite(pin, FUN_LOW);
		funPinMode(pin, GPIO_CFGLR_OUT_10Mhz_OD);
	}
}

void i2cm_scl(int release) { zp_pin(PIN_SCL, release); }
void i2cm_sda(int release) { zp_pin(PIN_SDA, release); }
int i2cm_scl_in(void) { return funDigitalRead(PIN_SCL) ? 1 : 0; }
int i2cm_sda_in(void) { return funDigitalRead(PIN_SDA) ? 1 : 0; }
static uint16_t i2c_quarter_us = I2C_QUARTER_US;
void i2cm_delay(void) { Delay_Us(i2c_quarter_us); }

/* I2C_CONFIG: a quarter bit of 250/khz us (the pin changes add a little) */
uint8_t i2ccmd_khz(uint8_t khz)
{
	if (khz) i2c_quarter_us = 250u / khz ? 250u / khz : 1;
	return (uint8_t)(250u / i2c_quarter_us);
}
void i2cm_delay_us(uint32_t us) { Delay_Us(us); WDT_FEED(); }

int i2ccmd_ready(void)
{
	if (!tpower) return 0;
#if HAVE_SPI
	spicmd_off();           /* the socket's pins: I2C's now */
#endif
#ifdef PIN_I2C_QUIET
	funDigitalWrite(PIN_I2C_QUIET, FUN_LOW);    /* selects the pull-down */
	funPinMode(PIN_I2C_QUIET, GPIO_CFGLR_IN_PUPD);
#endif
#if HAVE_SWIO
	/* on an LS11, Zwölf pin 1 is SWIO as well: SWIO lets go of the line,
	 * and a debug session ends (the module must run to answer) */
	swio_off();
	dbg_halted = 0;
#endif
	return 1;
}

static uint8_t handler(uint8_t cmd, const uint8_t *in, uint8_t inlen,
                       uint8_t *out, uint8_t *outlen)
{
	uint8_t st;
	led_dark_until = ms_now + 40;
	if (led_mode == MP_LED_AUTO) funDigitalWrite(PIN_LED, FUN_LOW);

	handler_cmds++;
	uint32_t t0 = dbg_us();
#if HAVE_SWIO
	if (dbgcmd_handle(cmd, in, inlen, out, outlen, &st)) {
		handler_us += dbg_us() - t0;
		return st;
	}
#else
	(void)t0;
	/* the SWIO and CH32 commands exist, but not on this board */
	if ((cmd >= MP_CMD_SWIO && cmd <= MP_CMD_SWIO_RAW) ||
	    (cmd >= MP_CMD_CONNECT && cmd <= MP_CMD_VERIFY_PAGES))
		return MP_ST_UNSUPPORTED;
#endif
	if (cmd == MP_CMD_PROFILE) return cmd_profile(in, inlen, out, outlen);
	if (i2ccmd_handle(cmd, in, inlen, out, outlen, &st)) return st;
#if HAVE_SPI
	if (spicmd_handle(cmd, in, inlen, out, outlen, &st)) return st;
#else
	if (cmd >= MP_CMD_SPI_CONFIG && cmd <= MP_CMD_SPI_CRC) return MP_ST_UNSUPPORTED;
#endif

	switch (cmd) {
	case MP_CMD_INFO:  return cmd_info(out, outlen);
	case MP_CMD_PING:  return cmd_ping(in, inlen, out, outlen);
	case MP_CMD_POWER: return cmd_power(in, inlen, out, outlen);
	case MP_CMD_LED:   return cmd_led(in, inlen);
#if HAVE_SWIO
	case MP_CMD_SWIO:        return cmd_swio(in, inlen, out, outlen);
	case MP_CMD_SWIO_TIMING: return cmd_swio_timing(in, inlen, out, outlen);
	case MP_CMD_DMI:         return cmd_dmi(in, inlen, out, outlen);
	case MP_CMD_SWIO_TEST:   return cmd_swio_test(in, inlen, out, outlen);
	case MP_CMD_SWIO_RAW:    return cmd_swio_raw(in, inlen, out, outlen);
#endif
	default:           return MP_ST_BAD_CMD;
	}
}

/* ---- rv003usb callbacks (interrupt context: short, never waiting) ---- */

void usb_handle_user_in_request(struct usb_endpoint *e, uint8_t *scratchpad,
                                int endp, uint32_t sendtok, struct rv003usb_internal *ist)
{
	/* only the interrupt endpoint gets here: it never has data */
	(void)e; (void)scratchpad; (void)endp; (void)sendtok; (void)ist;
	usb_send_data(0, 0, 2, 0x5A);    /* NAK */
}

void usb_handle_hid_set_report_start(struct usb_endpoint *e, int reqLen, uint32_t wvi)
{
	e->opaque = 0;
	e->max_len = mpdev_set_start(wvi, reqLen);
}

void usb_handle_user_data(struct usb_endpoint *e, int current_endpoint,
                          uint8_t *data, int len, struct rv003usb_internal *ist)
{
	(void)ist;
	if (current_endpoint) return;
	int offset = e->count << 3;
	if (offset < (int)e->max_len)
		mpdev_set_data(offset, data, len);
	e->count++;
}

void usb_handle_hid_get_report_start(struct usb_endpoint *e, int reqLen, uint32_t wvi)
{
	int n;
	e->opaque = (uint8_t *)mpdev_get_start(wvi, reqLen, &n);
	e->max_len = n;
}

/* ---- main ---- */

int main(void)
{
	SystemInit();
	RCC->APB2PCENR |= RCC_APB2Periph_GPIOC | RCC_APB2Periph_GPIOD | RCC_APB2Periph_AFIO;

#if HAVE_TPOWER
	/* target power: on, as R9 already holds it while the MCU starts */
	funPinMode(PIN_TPWRON, GPIO_CFGLR_OUT_10Mhz_PP);
	tpower_set(1);
#endif
#if HAVE_BUTTON
	funDigitalWrite(PIN_BUTTON, FUN_HIGH);      /* the pull-up */
	funPinMode(PIN_BUTTON, GPIO_CFGLR_IN_PUPD);
#endif

	funPinMode(PIN_LED, GPIO_CFGLR_OUT_10Mhz_PP);
	funDigitalWrite(PIN_LED, FUN_HIGH);

	/* The target pins (SWIO, the Sechs bus, the socket) stay floating
	 * inputs (the reset state) until a command uses them, and SWIO is
	 * switched off with target power, so nothing can feed a powered-down
	 * target or disturb a module that was just plugged in */

	vdd_init();
	serial_init();
	watchdog_init();

	/* off the bus for a moment, so that the host notices a restart */
	Delay_Ms(50);
	usb_setup();

	tick_last = SysTick->CNT;
	while (1) {
		WDT_FEED();
		tick();
		mpdev_poll(handler);
		led_update();
	}
}
