/*
 * selftest: `machprog selftest`: the production test of a programmer
 * (docs/machprog.md): the link, the supply, the LED and the button, and
 * that the socket's lines are free. With nothing in the socket.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "mpproto.h"
#include "mpclient.h"
#include "selftest.h"

extern struct mp_client cl;

static int fails;

static void result(int ok, const char *what, const char *detail)
{
	printf("  %-8s %-34s %s\n", ok ? "ok" : "FAIL", what, detail);
	if (!ok) fails++;
}

static void sleep_ms(unsigned ms)
{
	struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
	nanosleep(&ts, NULL);
}

static int info(uint8_t *i, int *n)
{
	memset(i, 0, MP_PAYLOAD_MAX);
	return mp_cmd(&cl, MP_CMD_INFO, NULL, 0, i, MP_PAYLOAD_MAX, n, 2000);
}

int do_selftest(int yes)
{
	uint8_t i0[MP_PAYLOAD_MAX], i1[MP_PAYLOAD_MAX];
	char d[96];
	int n0 = 0, n1 = 0;
	fails = 0;

	int st = info(i0, &n0);
	result(st == MP_ST_OK && n0 >= MP_INFO_LEN, "information", st ? mp_status_name(st) : "");
	if (st) return 1;
	uint32_t caps = mp_get32(i0 + MP_INFO_CAPS);
	uint16_t fw = mp_get16(i0 + MP_INFO_FW), mv = mp_get16(i0 + MP_INFO_VDD);
	printf("  %s, firmware %u.%u, protocol %u\n", (char *)i0 + MP_INFO_NAME, fw >> 8, fw & 0xff,
	       i0[MP_INFO_PROTO]);
	result(i0[MP_INFO_PROTO] == MP_PROTO_VERSION, "protocol version", "");
	if (mv) {
		snprintf(d, sizeof(d), "%u mV (3000-3600)", mv);
		result(mv >= 3000 && mv <= 3600, "supply", d);
	} else {
		result(1, "supply", "not measured on this board");    /* the Werkzeug */
	}
	result(i0[MP_INFO_RESET] != MP_RESET_WATCHDOG, "last start not by the watchdog", "");

	/* the link: round trips of every size, with random data */
	unsigned bad = 0;
	srand((unsigned)time(NULL));
	for (int k = 0; k < 300; k++) {
		uint8_t in[MP_PAYLOAD_MAX], out[MP_PAYLOAD_MAX];
		int len = k % (MP_PAYLOAD_MAX - 1), got = -1;
		mp_put16(in, 0);
		for (int b = 0; b < len; b++) in[2 + b] = (uint8_t)rand();
		st = mp_cmd(&cl, MP_CMD_PING, in, len + 2, out, sizeof(out), &got, 2000);
		if (st || got != len || memcmp(out, in + 2, len)) bad++;
	}
	snprintf(d, sizeof(d), "300 round trips, %u failed", bad);
	result(!bad, "USB link", d);

	/* the socket's lines: free (nothing in the socket) */
	if (caps & MP_CAP_I2C) {
		uint8_t out[MP_PAYLOAD_MAX];
		int got = 0;
		st = mp_cmd(&cl, MP_CMD_I2C_SCAN, NULL, 0, out, sizeof(out), &got, 5000);
		int ok = st == MP_ST_OK && got >= 1 && out[0] != MP_I2C_STUCK;
		result(ok, "pins 1, 2 (SCL, SDA) released high", st ? mp_status_name(st) :
		       out[0] == MP_I2C_STUCK ? "a line stays low: a short?" : "");
	}
	if (caps & MP_CAP_SPI) {
		uint8_t on[4] = { 1, 0, 0x70, 0x17 }, off[4] = { 0, 0, 0xe8, 0x03 }, out[8];
		uint8_t x[4] = { 0, MP_SPI_F_PULLDOWN, 3, 0x9F }, r[8];
		int got = 0;
		st = mp_cmd(&cl, MP_CMD_SPI_CONFIG, on, 4, out, sizeof(out), &got, 2000);
		int ok = st == MP_ST_OK && out[0] == 1;
		if (ok) {
			st = mp_cmd(&cl, MP_CMD_SPI_XFER, x, 4, r, sizeof(r), &got, 2000);
			ok = st == MP_ST_OK && r[0] == MP_SPI_OK && !r[1] && !r[2] && !r[3];
		}
		mp_cmd(&cl, MP_CMD_SPI_CONFIG, off, 4, out, sizeof(out), &got, 2000);
		result(ok, "SPI, pin 3 (MISO) not stuck high", st ? mp_status_name(st) :
		       ok ? "" : "MISO reads high: a module in the socket, or a short?");
	}

	/* the LED: blinks for two seconds */
	uint8_t m = MP_LED_BLINK;
	st = mp_cmd(&cl, MP_CMD_LED, &m, 1, NULL, 0, NULL, 2000);
	if (st == MP_ST_OK) {
		printf("  ...      the LED blinks fast for 2 s: watch it\n");
		sleep_ms(2000);
	}
	m = MP_LED_AUTO;
	mp_cmd(&cl, MP_CMD_LED, &m, 1, NULL, 0, NULL, 2000);
	result(st == MP_ST_OK, "LED", st ? mp_status_name(st) : "(by eye)");

	/* the button: pressed and released */
	if ((caps & MP_CAP_BUTTON) && !yes && isatty(0)) {
		int pressed = 0, released = 0;
		printf("  ...      press the button (10 s)\n");
		for (int t = 0; t < 100 && !(pressed && released); t++) {
			int n = 0;
			if (info(i1, &n)) break;
			if (i1[MP_INFO_BUTTON]) pressed = 1;
			else if (pressed) released = 1;
			sleep_ms(100);
		}
		result(pressed && released, "button", pressed ? (released ? "" : "not released")
		       : "not pressed");
	} else if (caps & MP_CAP_BUTTON) {
		result(1, "button", "skipped (-y, or no terminal)");
	}

	/* nothing went wrong underneath */
	st = info(i1, &n1);
	uint32_t dbad = mp_get32(i1 + MP_INFO_BAD) - mp_get32(i0 + MP_INFO_BAD);
	snprintf(d, sizeof(d), "%u bad requests, %u resends, %u timeouts", dbad, cl.st.resends,
	         cl.st.timeouts);
	result(st == MP_ST_OK && !dbad && !cl.st.timeouts, "protocol counters", d);

	printf("%s\n", fails ? "FAIL" : "PASS");
	return fails ? 1 : 0;
}
