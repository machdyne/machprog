/*
 * machprog msp430: MSP430 chips through their ROM BSL on the Sechs bus
 * (core/msp430/bsl.c; docs/msp430.md). Made for the LS30 (MSP430FR2433, the LS3 V0 boards),
 * whose BSL pins are the Sechs pins A and B.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include "bsl.h"
#include "msp430cmd.h"

extern int verbose;

#define SPACE   0x100000u
#define VECTORS 0xFF80u         /* the interrupt vectors, reset at 0xFFFE */

/* the MSP430FR2433's FRAM: the information memory and the code FRAM */
static const struct { uint32_t lo, hi; const char *name; } fram[] = {
	{ 0x1800, 0x1A00, "information FRAM" },
	{ 0xC400, 0x10000, "code FRAM" },
};

static const struct msp430_opts *O;

/* ---- images: Intel HEX and TI-TXT ---- */

static int img_alloc(struct msp_img *im)
{
	memset(im, 0, sizeof(*im));
	im->d = malloc(SPACE);
	im->set = calloc(SPACE / 8, 1);
	if (!im->d || !im->set) { msp_img_free(im); return -1; }
	memset(im->d, 0xFF, SPACE);
	im->lo = SPACE;
	return 0;
}

void msp_img_free(struct msp_img *im)
{
	free(im->d);
	free(im->set);
	im->d = im->set = NULL;
}

static int is_set(const struct msp_img *im, uint32_t a)
{
	return a < SPACE && (im->set[a / 8] >> (a % 8) & 1);
}

static int put(struct msp_img *im, uint32_t a, uint8_t v, char *err, int errlen)
{
	if (a >= SPACE) {
		snprintf(err, errlen, "address 0x%X is beyond 20 bits", a);
		return -1;
	}
	if (is_set(im, a) && im->d[a] != v) {
		snprintf(err, errlen, "address 0x%X is set twice, to different values", a);
		return -1;
	}
	if (!is_set(im, a)) im->count++;
	im->d[a] = v;
	im->set[a / 8] |= (uint8_t)(1u << (a % 8));
	if (a < im->lo) im->lo = a;
	if (a + 1 > im->hi) im->hi = a + 1;
	return 0;
}

static int hexval(const char *s, int n, uint32_t *v)
{
	uint32_t x = 0;
	for (int i = 0; i < n; i++) {
		int c = s[i];
		if (c >= '0' && c <= '9') x = x << 4 | (uint32_t)(c - '0');
		else if (c >= 'a' && c <= 'f') x = x << 4 | (uint32_t)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F') x = x << 4 | (uint32_t)(c - 'A' + 10);
		else return -1;
	}
	*v = x;
	return 0;
}

static int parse_ihex(struct msp_img *im, const char *t, char *err, int errlen)
{
	uint32_t base = 0;
	int line = 0, eof = 0;
	while (*t && !eof) {
		const char *e = strchr(t, '\n');
		int n = e ? (int)(e - t) : (int)strlen(t);
		line++;
		while (n && (t[n - 1] == '\r' || t[n - 1] == ' ' || t[n - 1] == '\t')) n--;
		if (n) {
			uint32_t len, addr, type, v;
			if (t[0] != ':' || n < 11 || hexval(t + 1, 2, &len) || hexval(t + 3, 4, &addr) ||
			    hexval(t + 7, 2, &type) || n != 11 + 2 * (int)len) {
				snprintf(err, errlen, "line %d: not an Intel HEX record", line);
				return -1;
			}
			uint8_t sum = 0, rec[262];
			for (int i = 0; i < 5 + (int)len; i++) {
				if (hexval(t + 1 + 2 * i, 2, &v)) {
					snprintf(err, errlen, "line %d: not hex", line);
					return -1;
				}
				rec[i] = (uint8_t)v;
				sum = (uint8_t)(sum + v);
			}
			if (sum) {
				snprintf(err, errlen, "line %d: wrong checksum", line);
				return -1;
			}
			if (type == 0) {
				for (uint32_t i = 0; i < len; i++)
					if (put(im, base + ((addr + i) & 0xFFFF), rec[4 + i], err, errlen))
						return -1;
			} else if (type == 1) eof = 1;
			else if (type == 2 && len == 2) base = (uint32_t)(rec[4] << 8 | rec[5]) << 4;
			else if (type == 4 && len == 2) base = (uint32_t)(rec[4] << 8 | rec[5]) << 16;
			else if (type != 3 && type != 5) {
				snprintf(err, errlen, "line %d: record type %u", line, type);
				return -1;
			}
		}
		t = e ? e + 1 : t + n;
	}
	if (!eof) {
		snprintf(err, errlen, "no end-of-file record");
		return -1;
	}
	return 0;
}

static int parse_titxt(struct msp_img *im, const char *t, char *err, int errlen)
{
	uint32_t a = 0;
	int have = 0, line = 1;
	while (*t) {
		if (*t == '\n') { line++; t++; continue; }
		if (isspace((unsigned char)*t)) { t++; continue; }
		if (*t == 'q' || *t == 'Q') return 0;
		int n = 0;
		if (*t == '@') {
			t++;
			while (isxdigit((unsigned char)t[n])) n++;
			if (!n || n > 5 || hexval(t, n, &a)) {
				snprintf(err, errlen, "line %d: bad address", line);
				return -1;
			}
			have = 1;
			t += n;
			continue;
		}
		while (isxdigit((unsigned char)t[n])) n++;
		uint32_t v;
		if (n != 2 || hexval(t, 2, &v) || !have) {
			snprintf(err, errlen, "line %d: not TI-TXT", line);
			return -1;
		}
		if (put(im, a++, (uint8_t)v, err, errlen)) return -1;
		t += 2;
	}
	snprintf(err, errlen, "no 'q' at the end");
	return -1;
}

int msp_img_parse(struct msp_img *im, const char *text, char *err, int errlen)
{
	if (img_alloc(im)) {
		snprintf(err, errlen, "out of memory");
		return -1;
	}
	const char *t = text;
	while (*t && isspace((unsigned char)*t)) t++;
	int r;
	if (*t == ':') r = parse_ihex(im, t, err, errlen);
	else if (*t == '@') r = parse_titxt(im, t, err, errlen);
	else {
		snprintf(err, errlen, "neither Intel HEX nor TI-TXT (an ELF? msp430-elf-objcopy -O ihex)");
		r = -1;
	}
	if (!r && !im->count) {
		snprintf(err, errlen, "the image is empty");
		r = -1;
	}
	if (r) msp_img_free(im);
	return r;
}

int msp_img_load(struct msp_img *im, const char *path, char *err, int errlen)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(err, errlen, "%s: cannot open", path);
		return -1;
	}
	size_t cap = 1 << 16, n = 0;
	char *b = malloc(cap + 1);
	size_t k;
	while (b && (k = fread(b + n, 1, cap - n, f)) > 0) {
		n += k;
		if (n == cap) {
			char *nb = cap < (64u << 20) ? realloc(b, cap * 2 + 1) : NULL;
			if (!nb) { free(b); b = NULL; break; }
			b = nb;
			cap *= 2;
		}
	}
	fclose(f);
	if (!b) {
		snprintf(err, errlen, "%s: too large", path);
		return -1;
	}
	b[n] = 0;
	char e2[160];
	int r = msp_img_parse(im, b, e2, sizeof(e2));
	free(b);
	if (r) snprintf(err, errlen, "%s: %s", path, e2);
	return r;
}

void msp_img_password(const struct msp_img *im, uint8_t pw[32])
{
	for (int i = 0; i < 32; i++)
		pw[i] = is_set(im, 0xFFE0u + i) ? im->d[0xFFE0 + i] : 0xFF;
}

/* ---- talking to the BSL ---- */

static void trace(void *ctx, int dir, const uint8_t *b, uint32_t n)
{
	(void)ctx;
	if (!verbose) return;
	fprintf(stderr, "  %s", dir ? "<-" : "->");
	for (uint32_t i = 0; i < n; i++) fprintf(stderr, " %02x", b[i]);
	fputc('\n', stderr);
}

static int fail(const char *what, struct bsl *b, int r)
{
	fprintf(stderr, "machprog: msp430 %s: %s", what, bsl_strerror(r));
	if (r == BSL_E_NAK) fprintf(stderr, " (acknowledgment 0x%02X)", b->ack);
	if (r == BSL_E_BUS && b->bus_err == MP_I2C_R_STRETCH)
		fprintf(stderr, " (the BSL held the clock: a shorter answer than expected, "
		        "perhaps still locked)");
	else if (r == BSL_E_BUS && b->bus_err == MP_I2C_R_STUCK)
		fprintf(stderr, " (a line is held low before the start: the BSL may still hold SCL "
		        "from an earlier read that it never finished. Unplug the module and plug it "
		        "in again)");
	else if (r == BSL_E_BUS) fprintf(stderr, " (I2C result %d)", b->bus_err);
	fputc('\n', stderr);
	return 1;
}

static void absent_hint(uint8_t addr, unsigned wait_s)
{
	fprintf(stderr,
	        "machprog: msp430: nothing answered at 0x%02X in %u s. A BSL answers there:\n"
	        "  - on a blank chip, from power-up;\n"
	        "  - on an LS30 with BASIC, in its first 300 ms after power-up (plug it in\n"
	        "    while machprog waits), or after `machprog sechs program ADDR`;\n"
	        "  and sleeps after about 10 s without traffic (unplug, plug in again).\n"
	        "  On an LS30, pins A and B are the BSL's SCL and SDA.\n", addr, wait_s);
}

static int ask(const char *q)
{
	if (O->yes) return 1;
	if (!isatty(0)) {
		fprintf(stderr, "machprog: %s: not asked (no terminal): use -y\n", q);
		return 0;
	}
	fprintf(stderr, "%s [y/N] ", q);
	char line[16];
	if (!fgets(line, sizeof(line), stdin)) return 0;
	return line[0] == 'y' || line[0] == 'Y';
}

static void pause_ms(struct bsl *b, unsigned ms)
{
	if (!b->bus->now_ms || !b->bus->idle) return;
	uint32_t t0 = b->bus->now_ms(b->bus->ctx);
	while ((uint32_t)(b->bus->now_ms(b->bus->ctx) - t0) < ms) b->bus->idle(b->bus->ctx);
}

static uint32_t now_ms(struct bsl *b)
{
	return b->bus->now_ms ? b->bus->now_ms(b->bus->ctx) : 0;
}

/* Wait for a BSL at the address (--wait, 10 s by default), then make sure
 * it still answers after a moment: an LS30's firmware answers at 0x48 in
 * its first 300 ms only to start the BSL, which then takes over. */
static int begin(struct bsl *b)
{
	unsigned wait_s = O->wait_s < 0 ? 10 : (unsigned)O->wait_s;
	uint32_t t0 = now_ms(b);
	int r, told = 0;
	while ((r = bsl_probe(b)) == BSL_E_ABSENT && now_ms(b) - t0 < wait_s * 1000u) {
		if (!told && !O->quiet && wait_s) {
			fprintf(stderr, "waiting for a BSL at 0x%02X (up to %u s): plug the module "
			        "in, or power it up\n", b->addr, wait_s);
			told = 1;
		}
		pause_ms(b, 20);
		if (!b->bus->now_ms) break;
	}
	if (r == BSL_E_ABSENT) {
		absent_hint(b->addr, wait_s);
		return 1;
	}
	if (r) return fail("probe", b, r);
	pause_ms(b, 150);
	t0 = now_ms(b);
	while ((r = bsl_probe(b)) == BSL_E_ABSENT && now_ms(b) - t0 < 2000) {
		pause_ms(b, 20);
		if (!b->bus->now_ms) break;
	}
	if (r == BSL_E_ABSENT) {
		fprintf(stderr, "machprog: msp430: 0x%02X answered once, then no more: not a BSL?\n",
		        b->addr);
		return 1;
	}
	if (r) return fail("probe", b, r);
	return 0;
}

/* a blank chip's password, after an erase. 0 ok */
static int blank_password(struct bsl *b)
{
	uint8_t pw[32];
	bsl_password_blank(pw);
	int r = bsl_password(b, pw);
	if (r == BSL_MSG_OK) return 0;
	return fail("password (blank)", b, r);
}

/* the password from --password or --blank. erase_ok: a wrong password
 * (which erases the chip) is fine, go on with the blank chip. 0 ok,
 * 2: neither option given */
static int unlock(struct bsl *b, int erase_ok)
{
	uint8_t pw[32];
	char err[200];
	if (O->password) {
		struct msp_img pi;
		if (msp_img_load(&pi, O->password, err, sizeof(err))) {
			fprintf(stderr, "machprog: msp430: --password %s\n", err);
			return 1;
		}
		msp_img_password(&pi, pw);
		msp_img_free(&pi);
	} else if (O->blank) {
		bsl_password_blank(pw);
	} else {
		return 2;
	}
	int r = bsl_password(b, pw);
	if (r == BSL_MSG_OK) return 0;
	if (r == BSL_MSG_PASSWORD) {
		fprintf(stderr, "machprog: msp430: wrong password: the chip has erased itself "
		        "(code and information FRAM)\n");
		if (erase_ok) return blank_password(b);
		return 1;
	}
	return fail("password", b, r);
}

static int need_unlock(struct bsl *b, const char *what)
{
	int r = unlock(b, 0);
	if (r == 2) {
		fprintf(stderr, "machprog: msp430 %s: needs the password: --password IMAGE (the image "
		        "on the chip) or --blank (a blank chip). A wrong one ERASES the chip.\n", what);
		return 1;
	}
	return r;
}

static int erase_all(struct bsl *b)
{
	int r = bsl_mass_erase(b);
	/* some BSLs may acknowledge without a message: the read then stalls.
	 * The blank password tells whether the erase happened. */
	if (r != BSL_MSG_OK && r != BSL_E_BUS) return fail("mass erase", b, r);
	return blank_password(b);
}

static void progress(const char *what, uint32_t done, uint32_t total)
{
	if (O->quiet || !isatty(2) || !total) return;
	fprintf(stderr, "\r  %s %u/%u bytes", what, done, total);
	if (done == total) fprintf(stderr, "\r%40s\r", "");
}

/* the runs of set bytes: call f for each, in pieces of at most max */
typedef int (*run_fn)(struct bsl *b, const struct msp_img *im, uint32_t a, uint32_t n);

/* the runs of set bytes in [lo, hi): call f for each, in pieces of at most max */
static int each_run_in(struct bsl *b, const struct msp_img *im, uint32_t lo, uint32_t hi,
                       uint32_t max, run_fn f)
{
	if (lo < im->lo) lo = im->lo;
	if (hi > im->hi) hi = im->hi;
	for (uint32_t a = lo; a < hi;) {
		if (!is_set(im, a)) { a++; continue; }
		uint32_t n = 0;
		while (a + n < hi && n < max && is_set(im, a + n)) n++;
		int r = f(b, im, a, n);
		if (r) return r;
		a += n;
	}
	return 0;
}

static int each_run(struct bsl *b, const struct msp_img *im, uint32_t max, run_fn f)
{
	return each_run_in(b, im, 0, SPACE, max, f);
}

static uint32_t done_bytes;

static int write_run(struct bsl *b, const struct msp_img *im, uint32_t a, uint32_t n)
{
	int r = bsl_write(b, a, im->d + a, n);
	if (r == BSL_MSG_WRITE_CHECK) r = bsl_write(b, a, im->d + a, n);    /* once more */
	if (r != BSL_MSG_OK) {
		fprintf(stderr, "\n");
		char w[40];
		snprintf(w, sizeof(w), "write at 0x%05X", a);
		return fail(w, b, r);
	}
	done_bytes += n;
	progress("writing", done_bytes, im->count);
	return 0;
}

static int verify_run(struct bsl *b, const struct msp_img *im, uint32_t a, uint32_t n)
{
	uint16_t crc = 0;
	int r = bsl_crc(b, a, n, &crc);
	if (r != BSL_MSG_OK) {
		char w[40];
		snprintf(w, sizeof(w), "CRC at 0x%05X", a);
		return fail(w, b, r);
	}
	if (crc == bsl_crc16(0xFFFF, im->d + a, n)) {
		done_bytes += n;
		progress("verifying", done_bytes, im->count);
		return 0;
	}
	/* read it back to show where */
	for (uint32_t o = 0; o < n; o += BSL_BLOCK) {
		uint8_t buf[BSL_BLOCK];
		uint32_t k = n - o < BSL_BLOCK ? n - o : BSL_BLOCK;
		r = bsl_read(b, a + o, buf, k);
		if (r != BSL_MSG_OK) return fail("read back", b, r);
		for (uint32_t i = 0; i < k; i++)
			if (buf[i] != im->d[a + o + i]) {
				fprintf(stderr, "\nmachprog: msp430 verify: 0x%05X is 0x%02X, the image has "
				        "0x%02X\n", a + o + i, buf[i], im->d[a + o + i]);
				return 1;
			}
	}
	fprintf(stderr, "\nmachprog: msp430 verify: the BSL's CRC of 0x%05X-0x%05X differs, but "
	        "reading it back matches (the BSL computes its CRC differently?)\n", a, a + n - 1);
	done_bytes += n;
	return 0;
}

static int check_regions(const struct msp_img *im)
{
	for (uint32_t a = im->lo; a < im->hi; a++) {
		if (!is_set(im, a)) continue;
		int ok = 0;
		for (unsigned i = 0; i < sizeof(fram) / sizeof(fram[0]); i++)
			if (a >= fram[i].lo && a < fram[i].hi) ok = 1;
		if (!ok) {
			fprintf(stderr, "machprog: msp430: the image sets 0x%05X, outside the "
			        "MSP430FR2433's FRAM (0x1800-0x19FF, 0xC400-0xFFFF); --force writes it "
			        "anyway\n", a);
			return 1;
		}
	}
	return 0;
}

static int load(struct msp_img *im, const char *path)
{
	char err[200];
	if (msp_img_load(im, path, err, sizeof(err))) {
		fprintf(stderr, "machprog: msp430: %s\n", err);
		return 1;
	}
	if (!O->force && check_regions(im)) {
		msp_img_free(im);
		return 1;
	}
	return 0;
}

static int cmd_probe(struct bsl *b)
{
	int r = begin(b);
	if (r) return r;
	printf("BSL at 0x%02X: answers\n", b->addr);
	if (!O->password && !O->blank) {
		printf("  locked until the password: --blank (a blank chip) or --password IMAGE "
		       "shows its version\n");
		return 0;
	}
	if ((r = need_unlock(b, "probe"))) return r;
	uint8_t v[4];
	r = bsl_version(b, v);
	if (r != BSL_MSG_OK) return fail("version", b, r);
	printf("  unlocked; version: vendor 0x%02X, interpreter 0x%02X, API 0x%02X, "
	       "interface 0x%02X\n", v[0], v[1], v[2], v[3]);
	return 0;
}

static int cmd_erase(struct bsl *b)
{
	int r = begin(b);
	if (r) return r;
	if (!ask("Erase the chip's code FRAM and information FRAM?")) return 1;
	if ((r = erase_all(b))) return r;
	printf("erased; the chip is blank and stays in the BSL after a power cycle\n");
	return 0;
}

static int verify_image(struct bsl *b, const struct msp_img *im)
{
	done_bytes = 0;
	/* the BSL holds SCL while it computes a CRC, and the master gives up
	 * after 50 ms (I2CM_STRETCH_US): a CRC of a whole 15 KB image takes
	 * longer, so verify in pieces of 1 KB */
	return each_run(b, im, 1024, verify_run);
}

static int cmd_flash(struct bsl *b, const char *path)
{
	struct msp_img im;
	if (load(&im, path)) return 1;
	int r = begin(b), erased_before = 0;
	if (!r) {
		r = unlock(b, 1);
		if (r == 2) {
			if (!ask("Erase the chip (code and information FRAM) and write the image?")) r = 1;
			else if (!(r = erase_all(b))) erased_before = 1;
		}
	}
	if (!r && !O->quiet) printf("writing %u bytes (0x%05X-0x%05X)\n", im.count, im.lo, im.hi - 1);
	/* The reset vector decides what the chip runs at power-up: 0xFFFF
	 * starts the BSL. So it is 0xFFFF while anything else is written
	 * (cleared first on an update without erase), and the vectors
	 * (0xFF80-0xFFFF) go last: a write cut off at any point leaves a
	 * chip that starts the BSL, not half a firmware. */
	if (!r && erased_before == 0) {
		static const uint8_t ff[2] = { 0xFF, 0xFF };
		int k = bsl_write(b, 0xFFFE, ff, 2);
		if (k != BSL_MSG_OK) r = fail("clear the reset vector", b, k);
	}
	done_bytes = 0;
	if (!r) r = each_run_in(b, &im, 0, VECTORS, BSL_BLOCK, write_run);
	if (!r) r = each_run_in(b, &im, VECTORS, SPACE, BSL_BLOCK, write_run);
	if (!r && !O->no_verify) {
		r = verify_image(b, &im);
		if (!r && !O->quiet) printf("verified\n");
	}
	if (!r) {
		if (O->run) {
			if (!is_set(&im, 0xFFFE) || !is_set(&im, 0xFFFF)) {
				fprintf(stderr, "machprog: msp430 flash --run: the image has no reset vector\n");
				r = 1;
			} else {
				uint32_t pc = (uint32_t)(im.d[0xFFFE] | im.d[0xFFFF] << 8);
				r = bsl_load_pc(b, pc);
				if (r) r = fail("run", b, r);
				else printf("started at 0x%04X\n", pc);
			}
		} else if (!O->quiet) {
			printf("done: a power cycle starts it (or --run)\n");
		}
	}
	msp_img_free(&im);
	return r;
}

static int cmd_verify(struct bsl *b, const char *path)
{
	struct msp_img im;
	if (load(&im, path)) return 1;
	int r = begin(b);
	if (!r) r = need_unlock(b, "verify");
	if (!r) r = verify_image(b, &im);
	if (!r) printf("verified: %u bytes match\n", im.count);
	msp_img_free(&im);
	return r;
}

static int cmd_read(struct bsl *b, uint32_t addr, uint32_t len)
{
	if (!len || addr >= SPACE || len > SPACE - addr) {
		fprintf(stderr, "machprog: msp430 read: address or length out of range\n");
		return 2;
	}
	int r = begin(b);
	if (!r) r = need_unlock(b, "read");
	if (r) return r;
	uint8_t *buf = malloc(len);
	if (!buf) return 1;
	for (uint32_t o = 0; o < len && !r; o += BSL_BLOCK) {
		uint32_t k = len - o < BSL_BLOCK ? len - o : BSL_BLOCK;
		int e = bsl_read(b, addr + o, buf + o, k);
		if (e != BSL_MSG_OK) r = fail("read", b, e);
		progress("reading", o + k, len);
	}
	if (!r && O->outfile) {
		FILE *f = fopen(O->outfile, "wb");
		if (!f || fwrite(buf, 1, len, f) != len) {
			fprintf(stderr, "machprog: msp430 read: %s: cannot write\n", O->outfile);
			r = 1;
		}
		if (f) fclose(f);
		if (!r && !O->quiet) printf("%u bytes from 0x%05X into %s\n", len, addr, O->outfile);
	} else if (!r) {
		for (uint32_t o = 0; o < len; o += 16) {
			printf("%05X:", addr + o);
			for (uint32_t i = o; i < o + 16 && i < len; i++) printf(" %02x", buf[i]);
			printf("\n");
		}
	}
	free(buf);
	return r;
}

/* the first test on hardware: the information FRAM written, read back and
 * checked by the BSL's CRC, then put back as it was */
static int cmd_test(struct bsl *b)
{
	enum { A = 0x1800, N = 64 };
	uint8_t old[N], pat[N], got[N];
	int r = begin(b);
	if (!r) r = need_unlock(b, "test");
	if (r) return r;
	printf("BSL at 0x%02X: unlocked\n", b->addr);
	uint8_t v[4];
	if ((r = bsl_version(b, v)) != BSL_MSG_OK) return fail("version", b, r);
	printf("  version          %02X %02X %02X %02X\n", v[0], v[1], v[2], v[3]);
	if ((r = bsl_read(b, A, old, N)) != BSL_MSG_OK) return fail("read", b, r);
	printf("  read 0x%04X      %d bytes\n", A, N);
	for (int i = 0; i < N; i++) pat[i] = (uint8_t)(i * 37 + 5) ^ old[i] ^ 0x5A;
	if ((r = bsl_write(b, A, pat, N)) != BSL_MSG_OK) return fail("write", b, r);
	printf("  write 0x%04X     %d bytes (the BSL's write check passed)\n", A, N);
	if ((r = bsl_read(b, A, got, N)) != BSL_MSG_OK) return fail("read back", b, r);
	if (memcmp(got, pat, N)) {
		fprintf(stderr, "machprog: msp430 test: read back differs from what was written\n");
		bsl_write(b, A, old, N);
		return 1;
	}
	printf("  read back        matches\n");
	uint16_t crc = 0;
	if ((r = bsl_crc(b, A, N, &crc)) != BSL_MSG_OK) return fail("CRC", b, r);
	uint16_t want = bsl_crc16(0xFFFF, pat, N);
	printf("  BSL CRC          0x%04X (%s)\n", crc,
	       crc == want ? "matches" : "differs from CRC-CCITT: verify reads back instead");
	if ((r = bsl_write(b, A, old, N)) != BSL_MSG_OK) return fail("restore", b, r);
	if ((r = bsl_read(b, A, got, N)) != BSL_MSG_OK) return fail("read", b, r);
	if (memcmp(got, old, N)) {
		fprintf(stderr, "machprog: msp430 test: the information FRAM was not restored\n");
		return 1;
	}
	printf("  restored         ok\nok\n");
	return 0;
}

static const struct { const char *name; int mode; } modes[] = {
	{ "one", BSL_READ_ONE }, { "ack", BSL_READ_ACK }, { "bytes", BSL_READ_BYTES },
	{ "combined", BSL_READ_COMBINED },
};

static const char *mode_name(int m)
{
	for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
		if (modes[i].mode == m) return modes[i].name;
	return "?";
}

/* the first hardware tests: the password (from --blank or --password)
 * sent once per way of reading the answer, and what comes back */
static int cmd_diag(struct bsl *b)
{
	static const struct { int mode; unsigned settle; } tries[] = {
		{ BSL_READ_ONE, 2 }, { BSL_READ_ONE, 300 }, { BSL_READ_ACK, 2 },
		{ BSL_READ_BYTES, 2 }, { BSL_READ_COMBINED, 0 },
	};
	uint8_t pw[32];
	char err[200];
	if (O->password) {
		struct msp_img pi;
		if (msp_img_load(&pi, O->password, err, sizeof(err))) {
			fprintf(stderr, "machprog: msp430: --password %s\n", err);
			return 1;
		}
		msp_img_password(&pi, pw);
		msp_img_free(&pi);
	} else if (O->blank) {
		bsl_password_blank(pw);
	} else {
		fprintf(stderr, "machprog: msp430 diag: needs --blank or --password IMAGE (a wrong "
		        "password erases the chip)\n");
		return 2;
	}
	int r = begin(b);
	if (r) return r;
	int good = -1;
	for (unsigned t = 0; t < sizeof(tries) / sizeof(tries[0]); t++) {
		b->read_mode = tries[t].mode;
		b->settle_ms = tries[t].settle;
		b->tries = 1;
		int k = bsl_password(b, pw);
		printf("%-9s settle %3u ms: ", mode_name(tries[t].mode), tries[t].settle);
		for (uint32_t i = 0; i < b->last_n && i < sizeof(b->last); i++) printf("%02x ", b->last[i]);
		if (k == BSL_MSG_OK) printf("-> password ok\n");
		else {
			printf("-> %s", bsl_strerror(k));
			if (k == BSL_E_BUS) printf(" (I2C result %d after %u bytes)", b->bus_err, b->last_n);
			if (k == BSL_E_NAK) printf(" (acknowledgment 0x%02X)", b->ack);
			printf("\n");
		}
		if (k == BSL_MSG_OK && good < 0) good = (int)t;
		pause_ms(b, 100);
	}
	if (good < 0) {
		printf("no way of reading worked: please send this output, with -v\n");
		return 1;
	}
	printf("works: --read-mode %s --settle %u\n", mode_name(tries[good].mode),
	       tries[good].settle);
	return 0;
}

static int num(const char *s, uint32_t *v)
{
	char *end;
	if (!s || !*s) return -1;
	unsigned long x = strtoul(s, &end, 0);
	if (*end) return -1;
	*v = (uint32_t)x;
	return 0;
}

int do_msp430(struct mp_i2c *bus, int argc, char **argv, const struct msp430_opts *o)
{
	O = o;
	if (argc < 1) {
		fprintf(stderr, "machprog: msp430: probe, diag, erase, flash, verify, read or test\n");
		return 2;
	}
	if (o->password && o->blank) {
		fprintf(stderr, "machprog: msp430: --password or --blank, not both\n");
		return 2;
	}
	struct bsl b;
	bsl_init(&b, bus, o->addr);
	b.trace = trace;
	if (o->read_mode) {
		int m = -1;
		for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
			if (!strcmp(o->read_mode, modes[i].name)) m = modes[i].mode;
		if (m < 0) {
			fprintf(stderr, "machprog: msp430: --read-mode one, ack, bytes or combined\n");
			return 2;
		}
		b.read_mode = m;
	}
	if (o->settle_ms >= 0) b.settle_ms = (unsigned)o->settle_ms;
	const char *c = argv[0];
	if (!strcmp(c, "probe") && argc == 1) return cmd_probe(&b);
	if (!strcmp(c, "erase") && argc == 1) return cmd_erase(&b);
	if (!strcmp(c, "flash") && argc == 2) return cmd_flash(&b, argv[1]);
	if (!strcmp(c, "verify") && argc == 2) return cmd_verify(&b, argv[1]);
	if (!strcmp(c, "test") && argc == 1) return cmd_test(&b);
	if (!strcmp(c, "diag") && argc == 1) return cmd_diag(&b);
	if (!strcmp(c, "read") && argc == 3) {
		uint32_t a, n;
		if (num(argv[1], &a) || num(argv[2], &n)) {
			fprintf(stderr, "machprog: msp430 read ADDR LEN\n");
			return 2;
		}
		return cmd_read(&b, a, n);
	}
	fprintf(stderr, "machprog: msp430: unknown command or wrong arguments: %s\n", c);
	return 2;
}
