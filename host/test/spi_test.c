/*
 * spi_test: SPI on the socket end to end: the client, the protocol
 * (mpdev.c), the SPI commands (spicmds.c), and a simulated MMOD-D (and a
 * plain MMOD) at the level of SS, the clocked bytes and MISO.
 *
 * Two SPI NOR memories hang off one SS line: device 0 sees chip select
 * when SS is low, device 1 when SS is high (the MMOD-D's inverter). Each
 * memory runs commands as a real one does: a command starts with the
 * first byte after its chip select falls, and a page program runs when
 * its chip select rises, only after a write enable. The test checks what
 * each memory saw, not just the replies: no byte outside a transaction,
 * and no program on the wrong device.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mpproto.h"
#include "mpdev.h"
#include "mpclient.h"
#include "spicmds.h"

void mp_test_irq_off(void) { }
void mp_test_irq_on(void) { }

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL %d: ", __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- two simulated SPI NOR memories ---- */

struct nor {
	int present;
	uint8_t id[3];
	uint8_t mem[4096];
	/* state */
	int selected, nbytes;       /* bytes since chip select fell */
	uint8_t cmd, wel, wip_polls;
	uint32_t addr;
	uint8_t page[256]; int plen; uint32_t paddr; int pending_pp;
	/* what it saw */
	int programs, selects, stray_bytes;
};

static struct nor dev[2];
static int ss = 1, pins_on, miso_down, mmod_d = 1;

static void nor_select(struct nor *n, int sel)
{
	if (sel == n->selected) return;
	n->selected = sel;
	if (sel) {
		n->nbytes = 0;
		n->selects++;
		return;
	}
	/* chip select rises: a page program runs now */
	if (n->pending_pp && n->wel) {
		for (int i = 0; i < n->plen; i++)
			n->mem[(n->paddr & ~0xffu) | ((n->paddr + i) & 0xff)] &= n->page[i];
		n->wip_polls = 3;
		n->wel = 0;
		n->programs++;
	}
	n->pending_pp = 0;
}

static uint8_t nor_byte(struct nor *n, uint8_t in)
{
	int k = n->nbytes++;
	if (k == 0) {
		n->cmd = in;
		if (in == 0x06) n->wel = 1;
		if (in == 0x02) { n->plen = 0; n->pending_pp = 0; }
		return 0xff;
	}
	switch (n->cmd) {
	case 0x9F: return k <= 3 ? n->id[k - 1] : 0xff;
	case 0x05:                              /* RDSR: WIP clears after a few polls */
		if (n->wip_polls) { n->wip_polls--; return 0x03; }
		return n->wel ? 0x02 : 0x00;
	case 0x03:
		if (k <= 3) { n->addr = (n->addr << 8) | in; return 0xff; }
		return n->mem[(n->addr + (k - 4)) % sizeof(n->mem)];
	case 0x02:
		if (k <= 3) { n->paddr = (n->paddr << 8) | in; return 0xff; }
		if (n->plen < 256) n->page[n->plen++] = in;
		n->pending_pp = 1;
		return 0xff;
	default:
		n->stray_bytes++;
		return 0xff;
	}
}

/* which memory is selected for an SS level */
static void update_selects(void)
{
	nor_select(&dev[0], dev[0].present && pins_on && ss == 0);
	nor_select(&dev[1], dev[1].present && mmod_d && pins_on && ss == 1);
}

/* ---- the hooks spicmds.c needs ---- */

static uint16_t last_khz;
static int clocks_while_off;

void spih_enable(int on, uint8_t mode, uint16_t *khz)
{
	(void)mode;
	pins_on = on;
	if (on) {
		/* as the firmware: the fastest of 24 MHz / 2^n not above khz */
		uint32_t f = 24000;
		while (f > *khz && f > 188) f /= 2;
		*khz = (uint16_t)f;
		last_khz = *khz;
	} else {
		ss = 1;                 /* released: the module's pull-up */
	}
	update_selects();
}

void spih_ss(int level) { ss = level; update_selects(); }
void spih_miso_pull(int down) { miso_down = down; }
void spih_delay_us(uint32_t us) { (void)us; }
uint32_t spih_ms(void) { static uint32_t ms; return ++ms; }

void spih_xfer(const uint8_t *w, uint8_t *r, int n)
{
	for (int i = 0; i < n; i++) {
		uint8_t out = w ? w[i] : 0xff, in;
		if (!pins_on) { clocks_while_off++; in = 0xff; }
		else if (dev[0].selected) in = nor_byte(&dev[0], out);
		else if (dev[1].selected) in = nor_byte(&dev[1], out);
		else in = miso_down ? 0x00 : 0xff;     /* nothing drives MISO */
		if (r) r[i] = in;
	}
}

static int claim_ok = 1;
int spicmd_claim(void) { return claim_ok; }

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

static struct mp_client cl;

/* SPI_XFER through the protocol: the result byte, data into r */
static int xfer(int d, int flags, const uint8_t *w, int wn, uint8_t *r, int rn)
{
	uint8_t in[MP_PAYLOAD_MAX], out[MP_PAYLOAD_MAX];
	int n = 0;
	in[0] = (uint8_t)d; in[1] = (uint8_t)flags; in[2] = (uint8_t)rn;
	memcpy(in + 3, w, wn);
	int st = mp_cmd(&cl, MP_CMD_SPI_XFER, in, 3 + wn, out, sizeof(out), &n, 2000);
	if (st != MP_ST_OK) return 100 + st;
	if (out[0] == MP_SPI_OK) {
		if (n != 1 + rn) return 99;
		if (r) memcpy(r, out + 1, rn);
	}
	return out[0];
}

static int config(int on, int mode, unsigned khz, uint8_t *reply)
{
	uint8_t in[4] = { (uint8_t)on, (uint8_t)mode, (uint8_t)khz, (uint8_t)(khz >> 8) };
	int n = 0;
	return mp_cmd(&cl, MP_CMD_SPI_CONFIG, in, 4, reply, 4, &n, 2000);
}

static void fresh(int d1_present, int is_mmod_d)
{
	memset(dev, 0, sizeof(dev));
	dev[0].present = 1;
	dev[0].id[0] = 0xEF; dev[0].id[1] = 0x40; dev[0].id[2] = 0x16;
	dev[1].present = d1_present;
	dev[1].id[0] = 0x1F; dev[1].id[1] = 0x86; dev[1].id[2] = 0x16;
	memset(dev[0].mem, 0xff, sizeof(dev[0].mem));
	memset(dev[1].mem, 0xff, sizeof(dev[1].mem));
	mmod_d = is_mmod_d;
	update_selects();
}

int main(void)
{
	struct mp_transport t = { t_set, t_get, t_sleep, t_now, NULL };
	mp_client_init(&cl, &t);
	uint8_t r[MP_PAYLOAD_MAX], rep[4];
	const uint8_t rdid = 0x9F, wren = 0x06, rdsr = 0x05;

	/* 1. off: refused, nothing clocked */
	fresh(1, 1);
	CHECK(xfer(0, 0, &rdid, 1, r, 3) == MP_SPI_OFF, "xfer while off");
	CHECK(clocks_while_off == 0, "no clock while off");

	/* 2. on: the clock chosen, SS resting high */
	CHECK(config(1, 0, 1000, rep) == MP_ST_OK && rep[0] == 1 && rep[1] == 0, "config on");
	CHECK((rep[2] | rep[3] << 8) == 750 && last_khz == 750, "1000 kHz asked: %u",
	      rep[2] | rep[3] << 8);
	CHECK(ss == 1, "SS rests high");
	CHECK(config(1, 4, 1500, rep) == MP_ST_BAD_ARG, "mode 4 refused");
	CHECK(config(1, 0, 1500, rep) == MP_ST_OK, "config on again");

	/* 3. both devices identify; each saw exactly its own transaction */
	CHECK(xfer(0, 0, &rdid, 1, r, 3) == MP_SPI_OK && !memcmp(r, dev[0].id, 3),
	      "device 0 ID %02x %02x %02x", r[0], r[1], r[2]);
	CHECK(xfer(1, 0, &rdid, 1, r, 3) == MP_SPI_OK && !memcmp(r, dev[1].id, 3),
	      "device 1 ID %02x %02x %02x", r[0], r[1], r[2]);
	CHECK(ss == 1, "SS back at rest");

	/* 4. program a page on device 1: device 0 untouched */
	uint8_t pp[3 + 1 + 16];
	pp[0] = 0x02; pp[1] = 0; pp[2] = 0x01; pp[3] = 0x00;
	uint8_t want[16];
	for (int i = 0; i < 16; i++) pp[4 + i] = want[i] = (uint8_t)(0xA0 + i);
	CHECK(xfer(1, 0, &wren, 1, NULL, 0) == MP_SPI_OK, "WREN");
	CHECK(xfer(1, 0, pp, 20, NULL, 0) == MP_SPI_OK, "page program");
	CHECK(dev[1].programs == 1 && dev[0].programs == 0, "programmed: dev0 %d, dev1 %d",
	      dev[0].programs, dev[1].programs);
	int polls = 0;
	do {
		CHECK(xfer(1, 0, &rdsr, 1, r, 1) == MP_SPI_OK, "RDSR");
		polls++;
	} while ((r[0] & 1) && polls < 10);
	CHECK(polls == 4, "busy for %d polls", polls);
	uint8_t rd[4] = { 0x03, 0, 0x01, 0x00 };
	CHECK(xfer(1, 0, rd, 4, r, 16) == MP_SPI_OK && !memcmp(r, pp + 4, 16), "read back");
	CHECK(xfer(0, 0, rd, 4, r, 16) == MP_SPI_OK && r[0] == 0xff && r[15] == 0xff,
	      "device 0 still erased");
	CHECK(dev[0].stray_bytes == 0 && dev[1].stray_bytes == 0, "no stray bytes");

	/* 5. a program without write enable does nothing */
	pp[4] = 0x00;
	CHECK(xfer(0, 0, pp, 20, NULL, 0) == MP_SPI_OK && dev[0].programs == 0,
	      "no WREN, no program");

	/* 6. KEEP: one read in pieces, continuous; another device ends it */
	CHECK(xfer(1, MP_SPI_F_KEEP, rd, 4, r, 5) == MP_SPI_OK && !memcmp(r, want, 5), "kept 1");
	int sel0 = dev[1].selects;
	CHECK(xfer(1, 0, NULL, 0, r, 5) == MP_SPI_OK && !memcmp(r, want + 5, 5) &&
	      dev[1].selects == sel0 + 1,   /* only the rest after it ended */
	      "kept 2: continued without a new select: %02x %02x, selects %d->%d",
	      r[0], r[1], sel0, dev[1].selects);
	CHECK(xfer(1, MP_SPI_F_KEEP, rd, 4, r, 2) == MP_SPI_OK, "kept again");
	CHECK(xfer(0, 0, &rdid, 1, r, 3) == MP_SPI_OK && !memcmp(r, dev[0].id, 3),
	      "the other device ends it");
	CHECK(!dev[1].selected || ss == 1, "device 1 deselected");

	/* 7. a plain MMOD: device 1 absent; with MISO pulled down it reads 0 */
	fresh(0, 0);
	CHECK(config(1, 0, 6000, rep) == MP_ST_OK, "config");
	CHECK(xfer(0, 0, &rdid, 1, r, 3) == MP_SPI_OK && !memcmp(r, dev[0].id, 3), "MMOD ID");
	CHECK(xfer(1, MP_SPI_F_PULLDOWN, &rdid, 1, r, 3) == MP_SPI_OK &&
	      r[0] == 0 && r[1] == 0 && r[2] == 0, "no device 1: zeros");
	CHECK(miso_down == 0, "pull-down only for that transfer");
	CHECK(dev[0].stray_bytes == 0, "the MMOD saw no stray bytes");
	CHECK(ss == 1 && !dev[0].selected, "the MMOD rests deselected");

	/* 8. off releases the pins; a socket that cannot be claimed */
	CHECK(config(0, 0, 1000, rep) == MP_ST_OK && rep[0] == 0 && !pins_on, "off");
	claim_ok = 0;
	CHECK(config(1, 0, 1000, rep) == MP_ST_NO_POWER && !pins_on, "unclaimable socket");
	claim_ok = 1;
	CHECK(clocks_while_off == 0, "no clock while off");

	if (failures) {
		printf("spi_test: %d failures\n", failures);
		return 1;
	}
	printf("spi_test: SPI commands, MMOD and MMOD-D chip selects: passed\n");
	return 0;
}
