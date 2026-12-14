/*
 * spicmd: the raw socket commands for bring-up and measurement:
 * `expert spi ...` and `expert i2c speed`. The MMOD commands (phase 2)
 * build on the same protocol commands. See docs/machprog.md.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mpproto.h"
#include "mpclient.h"
#include "spicmd.h"

extern struct mp_client cl;
void die_status(const char *what, int st);

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int spi_config(int on, int mode, unsigned khz, unsigned *got)
{
	uint8_t in[4] = { (uint8_t)on, (uint8_t)mode, (uint8_t)khz, (uint8_t)(khz >> 8) }, out[8];
	int n = 0;
	int st = mp_cmd(&cl, MP_CMD_SPI_CONFIG, in, 4, out, sizeof(out), &n, 2000);
	if (st) die_status("spi", st);
	if (got) *got = n >= 4 ? (unsigned)(out[2] | out[3] << 8) : 0;
	return out[0];
}

/* one SPI_XFER; dies on a protocol error; the result byte */
static int spi_xfer(int dev, int flags, const uint8_t *w, int wn, uint8_t *r, int rn)
{
	uint8_t in[MP_PAYLOAD_MAX], out[MP_PAYLOAD_MAX];
	int n = 0;
	in[0] = (uint8_t)dev; in[1] = (uint8_t)flags; in[2] = (uint8_t)rn;
	if (wn) memcpy(in + 3, w, wn);
	int st = mp_cmd(&cl, MP_CMD_SPI_XFER, in, 3 + wn, out, sizeof(out), &n, 2000);
	if (st) die_status("spi", st);
	if (out[0] == MP_SPI_OK && r) memcpy(r, out + 1, rn);
	return out[0];
}

static void need_on(int r)
{
	if (r == MP_SPI_OFF) {
		fprintf(stderr, "machprog: spi: SPI is off: machprog expert spi on\n");
		exit(1);
	}
}

static void print_hex(const uint8_t *d, int n)
{
	for (int i = 0; i < n; i++) printf("%02x%s", d[i], (i % 16 == 15 || i == n - 1) ? "\n" : " ");
}

int do_spi(int argc, char **argv, const struct spi_opts *o)
{
	if (argc < 1) goto usage;
	const char *c = argv[0];

	if (!strcmp(c, "on")) {
		unsigned got;
		spi_config(1, o->mode, o->khz ? o->khz : 1000, &got);
		printf("SPI on: mode %d, %u kHz\n", o->mode, got);
		return 0;
	}
	if (!strcmp(c, "off")) {
		spi_config(0, 0, 1000, NULL);
		printf("SPI off: the socket's pins are inputs\n");
		return 0;
	}
	if (!strcmp(c, "xfer")) {
		uint8_t w[MP_SPI_WMAX], r[MP_SPI_RMAX];
		int wn = 0;
		for (int i = 1; i < argc; i++) {
			if (wn >= MP_SPI_WMAX) goto usage;
			char *end;
			unsigned long v = strtoul(argv[i], &end, 16);
			if (*end || v > 0xff) goto usage;
			w[wn++] = (uint8_t)v;
		}
		if (o->rlen > MP_SPI_RMAX) goto usage;
		int flags = (o->keep ? MP_SPI_F_KEEP : 0) | (o->pulldown ? MP_SPI_F_PULLDOWN : 0);
		need_on(spi_xfer(o->dev, flags, w, wn, r, o->rlen));
		if (o->rlen) print_hex(r, o->rlen);
		return 0;
	}
	if (!strcmp(c, "id")) {
		const uint8_t rdid = 0x9F;
		uint8_t r[3];
		need_on(spi_xfer(o->dev, MP_SPI_F_PULLDOWN, &rdid, 1, r, 3));
		printf("device %d: JEDEC ID %02x %02x %02x%s\n", o->dev, r[0], r[1], r[2],
		       (!r[0] && !r[1] && !r[2]) || (r[0] == 0xff && r[1] == 0xff && r[2] == 0xff)
		       ? " (nothing answers, or a device without an ID)" : "");
		return 0;
	}
	if (!strcmp(c, "bench")) {
		/* read KB kilobytes with READ (0x03) in pieces of one transaction:
		 * what the link moves, for planning the MMOD commands */
		unsigned kb = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 0) : 16;
		uint32_t total = kb * 1024u, done = 0;
		uint8_t rd[4] = { 0x03, 0, 0, 0 }, r[MP_SPI_RMAX];
		double t0 = now_s();
		need_on(spi_xfer(o->dev, MP_SPI_F_KEEP, rd, 4, NULL, 0));
		while (done < total) {
			int n = total - done > MP_SPI_RMAX ? MP_SPI_RMAX : (int)(total - done);
			int last = done + n >= total;
			spi_xfer(o->dev, last ? 0 : MP_SPI_F_KEEP, NULL, 0, r, n);
			done += n;
		}
		double t = now_s() - t0;
		printf("read %u bytes in %.2f s: %.0f bytes/s (%u transfers of up to %d bytes)\n",
		       total, t, t > 0 ? total / t : 0.0, (total + MP_SPI_RMAX - 1) / MP_SPI_RMAX,
		       MP_SPI_RMAX);
		return 0;
	}
usage:
	fprintf(stderr,
	        "usage: machprog expert spi on [--mode 0-3] [--khz N] | off |\n"
	        "       xfer [--dev 0|1] [--keep] [--pulldown] [-r N] [HEX...] |\n"
	        "       id [--dev 0|1] | bench [KB] [--dev 0|1]\n");
	return 2;
}

int do_i2c_speed(int argc, char **argv)
{
	uint8_t k = 0, got = 0;
	int n = 0;
	if (argc > 0) {
		unsigned long v = strtoul(argv[0], NULL, 0);
		if (!v || v > MP_I2C_KHZ_MAX) {
			fprintf(stderr, "machprog: i2c speed: 1 to %d kHz\n", MP_I2C_KHZ_MAX);
			return 2;
		}
		k = (uint8_t)v;
	}
	int st = mp_cmd(&cl, MP_CMD_I2C_CONFIG, &k, argc > 0 ? 1 : 0, &got, 1, &n, 2000);
	if (st) die_status("i2c speed", st);
	printf("Sechs bus: about %u kHz (until the programmer restarts)\n", got);
	return 0;
}
