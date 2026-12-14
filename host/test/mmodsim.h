/*
 * mmodsim: an MMOD socket on a simulated programmer, for the host tests:
 * the firmware's hooks for spicmds.c wired to simulated memories
 * (memsim.h), and a transport that runs the device side of the protocol
 * (mpdev.c) in the same thread. Used by mmod_test and mmodcmd_test.
 */

#ifndef MMODSIM_H
#define MMODSIM_H

#include "memsim.h"

void mp_test_irq_off(void) { }
void mp_test_irq_on(void) { }

/* called on every SPI_CONFIG on: a test can change the socket here */
static void (*sim_on_enable)(void);
/* ---- the socket: two devices on one SS (an MMOD-D), or one ---- */

static struct mem dev[2];
static int ss = 1, pins_on, miso_down, ss_stuck_low;

static void update_selects(void)
{
	mem_select(&dev[0], dev[0].present && pins_on && (ss == 0 || ss_stuck_low));
	mem_select(&dev[1], dev[1].present && pins_on && ss == 1 && !ss_stuck_low);
}

void spih_enable(int on, uint8_t mode, uint16_t *khz)
{
	(void)mode;
	if (on && sim_on_enable) sim_on_enable();
	pins_on = on;
	if (on) {
		uint32_t f = 24000;
		while (f > *khz && f > 188) f /= 2;
		*khz = (uint16_t)f;
	} else {
		ss = 1;
	}
	update_selects();
}

void spih_ss(int level) { ss = level; update_selects(); }
void spih_miso_pull(int down) { miso_down = down; }
void spih_delay_us(uint32_t us) { (void)us; }
static uint32_t fake_ms;
uint32_t spih_ms(void) { return ++fake_ms; }

void spih_xfer(const uint8_t *w, uint8_t *r, int n)
{
	for (int i = 0; i < n; i++) {
		uint8_t out = w ? w[i] : 0xff, in = miso_down ? 0x00 : 0xff;
		int drv = 0;
		uint8_t v0 = 0, v1 = 0;
		int d0 = 0, d1 = 0;
		if (pins_on && dev[0].selected) { v0 = mem_byte(&dev[0], out, &drv); d0 = drv; }
		if (pins_on && dev[1].selected) { v1 = mem_byte(&dev[1], out, &drv); d1 = drv; }
		if (d0) in = v0;
		else if (d1) in = v1;
		if (r) r[i] = in;
	}
}

int spicmd_claim(void) { return 1; }

/* ---- the programmer and the link ---- */

static uint8_t handler(uint8_t cmd, const uint8_t *in, uint8_t inlen,
                       uint8_t *out, uint8_t *outlen)
{
	uint8_t st;
	if (spicmd_handle(cmd, in, inlen, out, outlen, &st)) return st;
	return MP_ST_BAD_CMD;
}

static uint64_t now;
static int t_set(void *ctx, const uint8_t *buf, int len)
{
	(void)ctx;
	int max = mpdev_set_start(0x0300 | MP_REPORT_ID, len);
	for (int off = 0; off < len; off += 8)
		if (off < max) mpdev_set_data(off, buf + off, len - off < 8 ? len - off : 8);
	mpdev_poll(handler);
	return 0;
}
static int t_get(void *ctx, uint8_t *buf, int len)
{
	(void)ctx;
	int n;
	const uint8_t *f = mpdev_get_start(0x0300 | MP_REPORT_ID, len, &n);
	memcpy(buf, f, n);
	return n;
}
static void t_sleep(void *ctx, unsigned us) { (void)ctx; now += us; }
static uint64_t t_now(void *ctx) { (void)ctx; return now += 10; }


struct mp_client cl;

#endif
