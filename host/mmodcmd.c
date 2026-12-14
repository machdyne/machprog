/*
 * mmodcmd: `machprog mmod ...`: MMOD memory modules through a programmer
 * with SPI on its socket (the Schnecke). The policy is core/mmod's; this
 * is the command line around it. See docs/mmod.md.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

#include "mpproto.h"
#include "mpclient.h"
#include "mmod.h"
#include "mmodbus.h"
#include "mmodcmd.h"

extern struct mp_client cl;
extern int verbose;
void die_status(const char *what, int st);

#define DEFAULT_KHZ 6000

static void on_sigint_cmd(int s);
static const struct mmod_opts *O;
static struct mmodbus mb;
static struct mp_spi bus;
static unsigned khz_got;
static int spi_is_on;

/* ---- small things ---- */

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void sleep_ms(unsigned ms)
{
	struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
	nanosleep(&ts, NULL);
}

int parse_num(const char *s, uint32_t *v)
{
	char *end;
	if (!s || !*s) return -1;
	unsigned long long x = strtoull(s, &end, 0);
	if (*end == 'k' || *end == 'K') { x <<= 10; end++; }
	else if (*end == 'm' || *end == 'M') { x <<= 20; end++; }
	if (*end || x > 0xffffffffull) return -1;
	*v = (uint32_t)x;
	return 0;
}

int mmod_type_arg(const char *s)
{
	if (!strcmp(s, "nor") || !strcmp(s, "flash") || !strcmp(s, "superflash")) return MMOD_NOR;
	if (!strcmp(s, "fram") || !strcmp(s, "f-ram")) return MMOD_FRAM;
	if (!strcmp(s, "eeprom")) return MMOD_EEPROM;
	return 0;
}

static const char *human(uint32_t n, char *buf)
{
	if (n >= (1u << 20) && !(n & ((1u << 20) - 1))) sprintf(buf, "%u MB", n >> 20);
	else if (n >= 1024 && !(n & 1023)) sprintf(buf, "%u KB", n >> 10);
	else if (n >= (1u << 20)) sprintf(buf, "%.1f MB", n / 1048576.0);
	else if (n >= 1024) sprintf(buf, "%.1f KB", n / 1024.0);
	else sprintf(buf, "%u bytes", n);
	return buf;
}

static void spi_off(void)
{
	if (spi_is_on) mmodbus_off(&cl);
	spi_is_on = 0;
}

static int spi_on(void)
{
	unsigned khz = O->khz ? O->khz : DEFAULT_KHZ;
	int st = mmodbus_on(&cl, khz, &khz_got);
	if (st) die_status("mmod: spi", st);
	if (khz_got) mb.khz = khz_got;      /* the CRC timeouts follow the real clock */
	spi_is_on = 1;
	return 0;
}

static void led(uint8_t mode)
{
	mp_cmd(&cl, MP_CMD_LED, &mode, 1, NULL, 0, NULL, 2000);
}

/* stops with a message; 1: the target failed */
static void fail(const char *what, int e)
{
	if (e == MMOD_E_IO && mb.last_status != MP_ST_OK) {
		spi_off();
		die_status(what, mb.last_status);
	}
	fprintf(stderr, "machprog: mmod %s: %s\n", what, mmod_strerror(e));
	if (e == MMOD_E_IO && mb.last_result >= 0)
		fprintf(stderr, "machprog: (SPI result %d)\n", mb.last_result);
	spi_off();
	exit(1);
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

/* ---- progress on the terminal ---- */

static double prog_last;
static int prog_shown;

static void progress(void *ctx, const char *phase, uint32_t done, uint32_t total)
{
	(void)ctx;
	if (O->quiet || O->json || !isatty(2) || !total) return;
	double t = now_s();
	if (done < total && t - prog_last < 0.2) return;
	prog_last = t;
	fprintf(stderr, "\r  %-8s %3u%%", phase, (unsigned)((uint64_t)done * 100 / total));
	prog_shown = 1;
}

static void progress_end(void)
{
	if (prog_shown) fprintf(stderr, "\r%20s\r", "");
	prog_shown = 0;
}

/* ---- the device ---- */

static void describe(const struct mmod *m, FILE *f)
{
	char b[32];
	fprintf(f, "device %d:   %s, %s (", m->dev, m->p.family, mmod_vendor(m->id));
	int k = 3;
	if (m->id[0] == 0x7F) {
		while (k < MMOD_ID_LEN && m->id[k - 1] == 0x7F) k++;
		k = k + 2 > MMOD_ID_LEN ? MMOD_ID_LEN : k + 2;
	} else if (m->id[0] == 0x04 && m->id[1] == 0x7F) {
		k = 4;
	}
	for (int i = 0; i < k; i++) fprintf(f, "%s%02x", i ? " " : "", m->id[i]);
	fprintf(f, ")\n");
	if (m->p.size)
		fprintf(f, "  size:     %s (%u bytes), %d-byte addresses\n", human(m->p.size, b),
		        m->p.size, m->p.addr_bytes);
	else
		fprintf(f, "  size:     unknown: give it with --size\n");
	fprintf(f, "  class:    %s; ", mmod_class_name(m->p.cls));
	if (m->p.needs_erase)
		fprintf(f, "page %u, sector %u (erase 0x%02x)", m->p.page, m->p.sector, m->p.erase_cmd);
	else if (m->p.page)
		fprintf(f, "page %u (write 0x%02x), no erase needed", m->p.page, m->p.prog_cmd);
	else
		fprintf(f, "no pages, no erase");
	fprintf(f, "; from the %s\n", mmod_source_name(m->p.source));
	fprintf(f, "  select:   %s\n", m->select_ok ? "ok (the write enable latches and clears)"
	        : "FAILED: the device does not latch a write enable; writes refused");
	if (!m->confirmed)
		fprintf(f, "  profile:  NOT CONFIRMED: writes refused until given (-t, --size; "
		        "docs/mmod.md)\n");
}

static void describe_json(const struct mmod *m, int r)
{
	printf("{\"dev\":%d,\"result\":\"%s\"", m->dev,
	       r == MMOD_OK ? "ok" : r == MMOD_E_NOID ? "no-id" : r == MMOD_E_NODEV ? "none" : "error");
	if (r == MMOD_OK || r == MMOD_E_NOID) {
		printf(",\"id\":\"");
		for (int i = 0; i < MMOD_ID_LEN; i++) printf("%02x", m->id[i]);
		printf("\",\"vendor\":\"%s\",\"family\":\"%s\",\"class\":\"%s\",\"size\":%u,"
		       "\"addr_bytes\":%d,\"page\":%u,\"sector\":%u,\"source\":\"%s\","
		       "\"confirmed\":%s,\"select_ok\":%s", mmod_vendor(m->id), m->p.family,
		       mmod_class_name(m->p.cls), m->p.size, m->p.addr_bytes, m->p.page,
		       m->p.needs_erase ? m->p.sector : 0, mmod_source_name(m->p.source),
		       m->confirmed ? "true" : "false", m->select_ok ? "true" : "false");
	}
	printf("}\n");
}

/* the profile overrides of the command line, on what was detected */
static int apply_overrides(struct mmod *m, int r)
{
	if (O->type) {
		uint32_t size = O->size ? O->size : (m->p.cls == O->type ? m->p.size : 0);
		if (!size) {
			fprintf(stderr, "machprog: mmod: -t needs --size\n");
			spi_off();
			exit(2);
		}
		int e = mmod_set_profile(m, O->type, size, O->addr_bytes, O->page, O->sector);
		if (e) fail("profile", e);
		return MMOD_OK;
	}
	if (O->size || O->addr_bytes || O->page || O->sector) {
		if (r == MMOD_E_NOID || m->p.cls == MMOD_UNKNOWN) {
			fprintf(stderr, "machprog: mmod: give the type too: -t nor|fram|eeprom\n");
			spi_off();
			exit(2);
		}
		int e = mmod_adjust(m, O->size, O->addr_bytes, O->page, O->sector);
		if (e) fail("profile", e);
		return MMOD_OK;
	}
	return r;
}

/* SPI on, identify the device; dies unless it can be used */
static void open_dev(struct mmod *m, int dev, int need_confirmed)
{
	if (!spi_is_on) spi_on();
	mmod_init(m, &bus, dev);
	int r = mmod_detect(m);
	r = apply_overrides(m, r);
	if (r == MMOD_E_NODEV) {
		fprintf(stderr, "machprog: mmod: device %d: %s\n", dev, mmod_strerror(r));
		spi_off();
		exit(1);
	}
	if (r == MMOD_E_NOID) {
		fprintf(stderr, "machprog: mmod: device %d: %s\n", dev, mmod_strerror(r));
		spi_off();
		exit(1);
	}
	if (r) fail("detect", r);
	if (need_confirmed && !m->confirmed) {
		describe(m, stderr);
		fprintf(stderr, "machprog: mmod: %s\n", mmod_strerror(MMOD_E_PROFILE));
		spi_off();
		exit(1);
	}
	if (verbose) describe(m, stderr);
}

static int range(const struct mmod *m, int argc, char **argv, int first, uint32_t *addr,
                 uint32_t *len, uint32_t deflen)
{
	*addr = 0;
	*len = 0;
	if (argc > first && parse_num(argv[first], addr)) return -1;
	if (argc > first + 1 && (parse_num(argv[first + 1], len) || !*len)) return -1;
	if (!*len) {
		if (*addr >= m->p.size) return -2;
		*len = deflen && deflen < m->p.size - *addr ? deflen : m->p.size - *addr;
	}
	if (*addr >= m->p.size || *len > m->p.size - *addr) return -2;
	return 0;
}

static void range_or_die(const struct mmod *m, int argc, char **argv, int first,
                         uint32_t *addr, uint32_t *len, uint32_t deflen)
{
	int r = range(m, argc, argv, first, addr, len, deflen);
	if (r == -1) {
		fprintf(stderr, "machprog: mmod: ADDR and LEN: numbers (0x..., K, M)\n");
		spi_off();
		exit(2);
	}
	if (r == -2) {
		char b[32];
		fprintf(stderr, "machprog: mmod: outside the device (%s)\n", human(m->p.size, b));
		spi_off();
		exit(2);
	}
}

static uint8_t *load_file(const char *path, uint32_t *n)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		perror(path);
		exit(1);
	}
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz <= 0 || sz > 0x10000000L) {
		fprintf(stderr, "machprog: %s: %s\n", path, sz <= 0 ? "empty" : "too large");
		exit(1);
	}
	uint8_t *d = malloc((size_t)sz);
	if (!d || fread(d, 1, (size_t)sz, f) != (size_t)sz) {
		perror(path);
		exit(1);
	}
	fclose(f);
	*n = (uint32_t)sz;
	return d;
}

static void hexdump(uint32_t base, const uint8_t *d, uint32_t n)
{
	for (uint32_t i = 0; i < n; i += 16) {
		printf("%08x ", base + i);
		for (uint32_t k = 0; k < 16; k++)
			if (i + k < n) printf(" %02x", d[i + k]);
			else printf("   ");
		printf("  ");
		for (uint32_t k = 0; k < 16 && i + k < n; k++)
			putchar(d[i + k] >= 32 && d[i + k] < 127 ? d[i + k] : '.');
		putchar('\n');
	}
}

/* ---- commands ---- */

static int cmd_info(void)
{
	struct mmod m;
	int found = 0, devs = 0, any_err = 0;
	spi_on();
	for (int dev = 0; dev < 2; dev++) {
		if (O->dev >= 0 && dev != O->dev) continue;
		mmod_init(&m, &bus, dev);
		int r = mmod_detect(&m);
		if (r == MMOD_E_IO) fail("info", r);
		r = (O->type || O->size || O->addr_bytes || O->page || O->sector) &&
		    r != MMOD_E_NODEV ? apply_overrides(&m, r) : r;
		if (O->json) {
			describe_json(&m, r);
			if (r != MMOD_E_NODEV) devs++;
			continue;
		}
		if (r == MMOD_E_NODEV) {
			if (dev == 0) printf("device 0:   nothing answers (no module, or it is not seated)\n");
			else printf("device 1:   none (a plain MMOD)\n");
			continue;
		}
		devs++;
		found |= 1 << dev;
		if (r == MMOD_E_NOID) {
			printf("device %d:   answers, but has no ID (a small F-RAM or an EEPROM?):\n"
			       "            give its type and size: -t fram|eeprom --size N "
			       "(docs/mmod.md)\n", dev);
			continue;
		}
		describe(&m, stdout);
		if (m.p.cls == MMOD_UNKNOWN && dev == 1)
			printf("  (an unknown second device: an RTC or PSRAM is not supported yet)\n");
		uint8_t sr = 0, bits = 0;
		if (!mmod_status(&m, &sr) && !mmod_protection(&m, &bits))
			printf("  protect:  %s (status register 0x%02x)\n",
			       m.p.unlock == MMOD_UNLOCK_ULBPR ? (bits ? "blocks locked (as at every "
			       "power-up; writes unlock them)" : "unlocked") : bits ? "ON: writes refused "
			       "(machprog mmod protect off)" : "none", sr);
		if (!m.select_ok) any_err = 1;
	}
	if (!O->json && O->dev < 0)
		printf("module:     %s\n", !found ? "none" : found == 3 ? "MMOD-D (two devices)" : "MMOD");
	if (!O->json && verbose) printf("spi:        %u kHz\n", khz_got);
	spi_off();
	return devs ? any_err : 1;
}

static int cmd_read(int argc, char **argv)
{
	struct mmod m;
	uint32_t addr, len;
	open_dev(&m, O->dev < 0 ? 0 : O->dev, 0);
	if (!m.p.size) {
		fprintf(stderr, "machprog: mmod read: the size is unknown: --size\n");
		spi_off();
		return 2;
	}
	range_or_die(&m, argc, argv, 1, &addr, &len, O->outfile ? 0 : 256);
	uint8_t *d = malloc(len);
	double t0 = now_s();
	for (uint32_t done = 0; done < len; ) {
		uint32_t c = len - done > 4096 ? 4096 : len - done;
		int e = mmod_read(&m, addr + done, d + done, c);
		if (e) fail("read", e);
		done += c;
		progress(NULL, "read", done, len);
	}
	progress_end();
	double t = now_s() - t0;
	/* the read checked against a CRC the programmer computes itself */
	uint32_t crc;
	int e = mmod_crc(&m, addr, len, &crc, NULL, NULL);
	if (e) fail("read (crc)", e);
	if (crc != mmod_crc32(0, d, len)) {
		fprintf(stderr, "machprog: mmod read: the data read and the programmer's CRC differ: "
		        "read again (or lower --khz)\n");
		spi_off();
		return 1;
	}
	spi_off();
	if (O->outfile) {
		FILE *f = fopen(O->outfile, "wb");
		if (!f || fwrite(d, 1, len, f) != len || fclose(f)) {
			perror(O->outfile);
			return 1;
		}
		if (!O->quiet)
			printf("read %u bytes from 0x%x into %s in %.1f s (%.0f bytes/s), crc32 %08x\n",
			       len, addr, O->outfile, t, t > 0 ? len / t : 0.0, crc);
	} else {
		hexdump(addr, d, len);
	}
	free(d);
	return 0;
}

static void print_stats(const struct mmod_write_stats *s, double t, uint32_t n, int dry)
{
	if (O->json) {
		printf("{\"result\":\"ok\",\"dry_run\":%s,\"units\":%u,\"same\":%u,\"erased\":%u,"
		       "\"programmed\":%u,\"blank_skipped\":%u,\"preserved\":%u,\"bytes\":%u,"
		       "\"seconds\":%.2f}\n", dry ? "true" : "false", s->units, s->same, s->erased,
		       s->programmed, s->blank_skipped, s->preserved, s->bytes, t);
		return;
	}
	if (O->quiet) return;
	if (dry) printf("dry run: would ");
	printf("%s%u of %u units changed: %u erased, %u pages programmed (%u bytes)",
	       dry ? "" : "written: ", s->units - s->same, s->units, s->erased, s->programmed,
	       s->bytes);
	if (s->blank_skipped) printf(", %u blank pages skipped", s->blank_skipped);
	if (s->preserved) printf(", %u partial sectors kept", s->preserved);
	if (!dry) printf("; %s in %.1f s (%.0f bytes/s of image)",
	                 O->no_verify ? "not verified" : "verified", t, t > 0 ? n / t : 0.0);
	printf("\n");
}

/* write one image; MMOD_OK or the error (also used by the factory loop) */
static int write_image(struct mmod *m, const uint8_t *img, uint32_t n, uint32_t addr,
                       struct mmod_write_stats *st, uint32_t *bad)
{
	uint8_t *scratch = malloc(mmod_unit(m));
	unsigned flags = (O->full ? MMOD_W_FULL : 0) | (O->no_verify ? MMOD_W_NO_VERIFY : 0) |
	                 (O->no_preserve ? MMOD_W_NO_PRESERVE : 0) |
	                 (O->dry_run ? MMOD_W_DRY_RUN : 0);
	int e = mmod_write(m, addr, img, n, flags, scratch, st, bad, progress, NULL);
	progress_end();
	free(scratch);
	return e;
}

static int cmd_write(int argc, char **argv)
{
	struct mmod m;
	struct mmod_write_stats st;
	uint32_t n, addr = 0, bad = 0;
	char b1[32], b2[32];
	if (argc < 2) return -1;
	uint8_t *img = load_file(argv[1], &n);
	if (argc > 2 && parse_num(argv[2], &addr)) return -1;
	open_dev(&m, O->dev < 0 ? 0 : O->dev, 1);
	if (addr >= m.p.size || n > m.p.size - addr) {
		fprintf(stderr, "machprog: mmod write: %s at 0x%x does not fit in %s\n",
		        human(n, b1), addr, human(m.p.size, b2));
		spi_off();
		return 1;
	}
	double t0 = now_s();
	int e = write_image(&m, img, n, addr, &st, &bad);
	if (e == MMOD_E_VERIFY) {
		fprintf(stderr, "machprog: mmod write: verify failed at 0x%x (file offset %u)\n",
		        addr + bad, bad);
		spi_off();
		return 1;
	}
	if (e) fail("write", e);
	spi_off();
	print_stats(&st, now_s() - t0, n, O->dry_run);
	free(img);
	return 0;
}

static int cmd_verify(int argc, char **argv)
{
	struct mmod m;
	uint32_t n, addr = 0, bad = 0;
	if (argc < 2) return -1;
	uint8_t *img = load_file(argv[1], &n);
	if (argc > 2 && parse_num(argv[2], &addr)) return -1;
	open_dev(&m, O->dev < 0 ? 0 : O->dev, 0);
	if (m.p.size && (addr >= m.p.size || n > m.p.size - addr)) {
		fprintf(stderr, "machprog: mmod verify: the file does not fit in the device\n");
		spi_off();
		return 1;
	}
	int e = mmod_verify(&m, addr, img, n, &bad, progress, NULL);
	progress_end();
	spi_off();
	free(img);
	if (e == MMOD_E_VERIFY) {
		if (O->json) printf("{\"result\":\"differs\",\"offset\":%u}\n", bad);
		else printf("differs at 0x%x (file offset %u)\n", addr + bad, bad);
		return 1;
	}
	if (e) fail("verify", e);
	if (O->json) printf("{\"result\":\"ok\",\"bytes\":%u}\n", n);
	else if (!O->quiet) printf("verified: %u bytes at 0x%x\n", n, addr);
	return 0;
}

static int cmd_erase(int argc, char **argv)
{
	struct mmod m;
	uint32_t addr, len;
	char b[32], q[160];
	if (!O->all && argc < 3) return -1;
	open_dev(&m, O->dev < 0 ? 0 : O->dev, 1);
	if (O->all) {
		addr = 0;
		len = m.p.size;
	} else {
		range_or_die(&m, argc, argv, 1, &addr, &len, 0);
	}
	uint32_t s = m.p.needs_erase ? m.p.sector : 0;
	if (s && (addr % s || (len % s && addr + len != m.p.size))) {
		uint32_t a = addr - addr % s, end = addr + len;
		end = end % s ? end - end % s + s : end;
		if (end > m.p.size) end = m.p.size;
		snprintf(q, sizeof(q), "only whole %u-byte sectors can be erased: erase 0x%x..0x%x "
		         "(more than asked)?", s, a, end - 1);
		if (!O->dry_run && !ask(q)) {
			spi_off();
			return 1;
		}
		addr = a;
		len = end - a;
	} else {
		snprintf(q, sizeof(q), "erase %s of device %d at 0x%x?", human(len, b), m.dev, addr);
		if (!O->dry_run && !ask(q)) {
			spi_off();
			return 1;
		}
	}
	if (O->dry_run) {
		printf("dry run: would erase 0x%x..0x%x (%s)\n", addr, addr + len - 1, human(len, b));
		spi_off();
		return 0;
	}
	double t0 = now_s();
	int e;
	if (O->all && m.p.needs_erase) {
		if (!O->quiet && isatty(2)) fprintf(stderr, "  chip erase (up to %u s)...", m.p.chip_ms / 1000);
		e = mmod_erase_chip(&m);
		if (!O->quiet && isatty(2)) fprintf(stderr, "\r%40s\r", "");
	} else {
		e = mmod_erase(&m, addr, len, progress, NULL);
		progress_end();
	}
	if (e) fail("erase", e);
	uint32_t bad;
	e = mmod_blank(&m, addr, len, &bad, progress, NULL);
	progress_end();
	spi_off();
	if (e == MMOD_E_VERIFY) {
		fprintf(stderr, "machprog: mmod erase: not blank afterwards at 0x%x\n", addr + bad);
		return 1;
	}
	if (e) fail("erase", e);
	if (!O->quiet) printf("erased %s at 0x%x in %.1f s\n", human(len, b), addr, now_s() - t0);
	return 0;
}

static int cmd_blank(int argc, char **argv)
{
	struct mmod m;
	uint32_t addr, len, bad = 0;
	open_dev(&m, O->dev < 0 ? 0 : O->dev, 0);
	range_or_die(&m, argc, argv, 1, &addr, &len, 0);
	int e = mmod_blank(&m, addr, len, &bad, progress, NULL);
	progress_end();
	spi_off();
	if (e == MMOD_E_VERIFY) {
		if (O->json) printf("{\"result\":\"not-blank\",\"addr\":%u}\n", addr + bad);
		else printf("not blank: the first byte that is not 0xFF is at 0x%x\n", addr + bad);
		return 1;
	}
	if (e) fail("blank", e);
	if (O->json) printf("{\"result\":\"blank\"}\n");
	else printf("blank: 0x%x..0x%x\n", addr, addr + len - 1);
	return 0;
}

static int cmd_crc(int argc, char **argv)
{
	struct mmod m;
	uint32_t addr, len, crc;
	open_dev(&m, O->dev < 0 ? 0 : O->dev, 0);
	range_or_die(&m, argc, argv, 1, &addr, &len, 0);
	int e = mmod_crc(&m, addr, len, &crc, progress, NULL);
	progress_end();
	spi_off();
	if (e) fail("crc", e);
	if (O->json) printf("{\"addr\":%u,\"len\":%u,\"crc32\":\"%08x\"}\n", addr, len, crc);
	else printf("%08x  0x%x..0x%x (%u bytes)\n", crc, addr, addr + len - 1, len);
	return 0;
}

static int cmd_protect(int argc, char **argv)
{
	struct mmod m;
	uint8_t sr = 0, bits = 0;
	open_dev(&m, O->dev < 0 ? 0 : O->dev, 0);
	if (argc > 1 && !strcmp(argv[1], "off")) {
		if (!m.select_ok) fail("protect", MMOD_E_SELECT);
		int e = mmod_unprotect(&m);
		if (e) fail("protect off", e);
	} else if (argc > 1 && strcmp(argv[1], "status")) {
		spi_off();
		return -1;
	}
	int e = mmod_status(&m, &sr);
	if (!e) e = mmod_protection(&m, &bits);
	spi_off();
	if (e) fail("protect", e);
	if (m.p.unlock == MMOD_UNLOCK_ULBPR)
		printf("SST26 block protection: %s (it locks at every power-up; machprog unlocks it "
		       "before writing)\n", bits ? "locked" : "unlocked");
	else
		printf("status register 0x%02x: block protection %s\n", sr,
		       bits ? "ON (machprog mmod protect off)" : "off");
	return 0;
}

static int cmd_widths(int argc, char **argv)
{
	struct mmod m;
	uint32_t addr = 0;
	uint8_t w[3][16];
	if (argc > 1 && parse_num(argv[1], &addr)) return -1;
	if (!spi_is_on) spi_on();
	mmod_init(&m, &bus, O->dev < 0 ? 0 : O->dev);
	int e = mmod_probe_widths(&m, addr, w);
	spi_off();
	if (e) fail("widths", e);
	for (int i = 0; i < 3; i++) {
		printf("%d-byte address: ", i + 2);
		for (int k = 0; k < 16; k++) printf("%02x ", w[i][k]);
		printf(" ");
		for (int k = 0; k < 16; k++) putchar(w[i][k] >= 32 && w[i][k] < 127 ? w[i][k] : '.');
		printf("\n");
	}
	printf("(the width that shows the data you expect at 0x%x is the device's: "
	       "--addr-bytes)\n", addr);
	return 0;
}

/* ---- test ---- */

static uint32_t pat_state;
static uint8_t pat_byte(void)
{
	pat_state ^= pat_state << 13;
	pat_state ^= pat_state >> 17;
	pat_state ^= pat_state << 5;
	return (uint8_t)(pat_state >> 7);
}

/* the checks of `mmod test`; fills why on failure; MMOD_OK or the error */
static int run_test(struct mmod *m, char *why, size_t whylen)
{
	int e;
	uint32_t c1, c2, n;
	why[0] = 0;
	if (!m->select_ok) {
		snprintf(why, whylen, "chip select check");
		return MMOD_E_SELECT;
	}
	if (!m->confirmed || !m->p.size) {
		snprintf(why, whylen, "not identified");
		return MMOD_E_PROFILE;
	}
	/* reads: the same twice, and the link's copy the same as the CRC */
	n = m->p.size < (1u << 20) ? m->p.size : (1u << 20);
	if ((e = mmod_crc(m, 0, n, &c1, progress, NULL)) || (e = mmod_crc(m, 0, n, &c2, progress, NULL))) {
		snprintf(why, whylen, "CRC");
		return e;
	}
	if (c1 != c2) {
		snprintf(why, whylen, "two CRCs of the same range differ (%08x, %08x)", c1, c2);
		return MMOD_E_VERIFY;
	}
	uint8_t buf[4096];
	uint32_t rn = n < sizeof(buf) ? n : sizeof(buf);
	if ((e = mmod_read(m, 0, buf, rn)) || (e = mmod_crc(m, 0, rn, &c1, NULL, NULL))) {
		snprintf(why, whylen, "read");
		return e;
	}
	if (mmod_crc32(0, buf, rn) != c1) {
		snprintf(why, whylen, "the data read and the programmer's CRC differ");
		return MMOD_E_VERIFY;
	}
	if (!O->destructive) return MMOD_OK;

	/* the pattern test: everything erased, a pattern written and checked,
	 * everything erased again */
	uint32_t size = m->p.size, bad = 0;
	if (m->p.needs_erase) {
		e = mmod_erase_chip(m);
		if (e) { snprintf(why, whylen, "chip erase"); return e; }
		if ((e = mmod_blank(m, 0, size, &bad, progress, NULL))) {
			snprintf(why, whylen, "blank after the erase (0x%x)", bad);
			return e;
		}
	}
	uint8_t *img = malloc(size), *scratch = malloc(mmod_unit(m));
	pat_state = (uint32_t)time(NULL) | 1;
	for (uint32_t i = 0; i < size; i++) img[i] = pat_byte();
	struct mmod_write_stats st;
	e = mmod_write(m, 0, img, size, 0, scratch, &st, &bad, progress, NULL);
	if (e) snprintf(why, whylen, e == MMOD_E_VERIFY ? "pattern differs at 0x%x" : "pattern write", bad);
	if (!e) {
		for (uint32_t i = 0; i < size; i++) img[i] = (uint8_t)~img[i];
		if (!m->p.needs_erase) {
			/* no erase: the inverse pattern too, so every bit has been both */
			e = mmod_write(m, 0, img, size, 0, scratch, &st, &bad, progress, NULL);
			if (e) snprintf(why, whylen, "inverse pattern (0x%x)", bad);
		}
	}
	if (!e) {
		e = m->p.needs_erase ? mmod_erase_chip(m) : mmod_erase(m, 0, size, progress, NULL);
		if (e) snprintf(why, whylen, "final erase");
		else if ((e = mmod_blank(m, 0, size, &bad, progress, NULL)))
			snprintf(why, whylen, "blank at the end (0x%x)", bad);
	}
	free(img);
	free(scratch);
	return e;
}

static int cmd_test(void)
{
	struct mmod m;
	char why[96];
	open_dev(&m, O->dev < 0 ? 0 : O->dev, 0);
	if (O->destructive) {
		char q[96], b[32];
		snprintf(q, sizeof(q), "the pattern test overwrites all %s of device %d: go on?",
		         human(m.p.size, b), m.dev);
		if (!ask(q)) {
			spi_off();
			return 1;
		}
	}
	double t0 = now_s();
	int e = run_test(&m, why, sizeof(why));
	progress_end();
	spi_off();
	if (O->json) {
		printf("{\"result\":\"%s\",\"why\":\"%s\",\"seconds\":%.1f}\n", e ? "fail" : "pass", why,
		       now_s() - t0);
	} else if (e) {
		printf("FAIL: %s: %s\n", why, mmod_strerror(e));
	} else {
		printf("PASS: %s%s, %.1f s\n", m.p.family,
		       O->destructive ? ", pattern test of the whole device" : ", read checks", now_s() - t0);
	}
	return e ? 1 : 0;
}

/* ---- the factory loop ---- */

static volatile sig_atomic_t stop;
static void on_sigint(int s) { (void)s; stop = 1; }

/* SPI on only for the probe: a module going in or out sees driven pins
 * for a moment at most */
static int probe(int dev)
{
	struct mmod m;
	spi_on();
	mmod_init(&m, &bus, dev);
	int p = mmod_present(&m);
	spi_off();
	return p;
}

static int wait_for(int dev, int want)
{
	int same = 0;
	while (!stop) {
		if (probe(dev) == want) {
			if (++same >= 2) return 1;     /* twice in a row: seated (or gone) */
		} else {
			same = 0;
		}
		sleep_ms(250);
	}
	return 0;
}

static int factory_loop(const char *job, const uint8_t *img, uint32_t n, uint32_t addr)
{
	unsigned pass = 0, failn = 0;
	int dev = O->dev < 0 ? 0 : O->dev;
	stop = 0;
	signal(SIGINT, on_sigint);
	signal(SIGTERM, on_sigint);
	if (!O->json)
		printf("factory loop: %s; insert a module (Ctrl-C to stop)\n", job);
	while (!stop) {
		led(MP_LED_AUTO);
		if (!wait_for(dev, 1)) break;
		double t0 = now_s();
		char why[96] = "";
		struct mmod m;
		struct mmod_write_stats st;
		uint32_t bad = 0;
		spi_on();
		mmod_init(&m, &bus, dev);
		int e = mmod_detect(&m);
		if (e == MMOD_OK || e == MMOD_E_NOID) e = apply_overrides(&m, e);
		if (e == MMOD_OK && !m.confirmed) e = MMOD_E_PROFILE;
		if (e) {
			snprintf(why, sizeof(why), "detect");
		} else if (img) {
			if (addr >= m.p.size || n > m.p.size - addr) {
				e = MMOD_E_RANGE;
				snprintf(why, sizeof(why), "the image does not fit");
			} else {
				e = write_image(&m, img, n, addr, &st, &bad);
				if (e) snprintf(why, sizeof(why), e == MMOD_E_VERIFY ? "verify at 0x%x" : "write",
				                addr + bad);
			}
		} else {
			e = run_test(&m, why, sizeof(why));
		}
		progress_end();
		spi_off();
		if (e == MMOD_E_IO && mb.last_status != MP_ST_OK) die_status("mmod", mb.last_status);
		if (e) failn++; else pass++;
		led(e ? MP_LED_BLINK : MP_LED_ON);
		double t = now_s() - t0;
		if (O->json) {
			printf("{\"n\":%u,\"result\":\"%s\",\"why\":\"%s\",\"id\":\"%02x%02x%02x\","
			       "\"seconds\":%.1f}\n", pass + failn, e ? "fail" : "pass", why, m.id[0],
			       m.id[1], m.id[2], t);
		} else if (e) {
			printf("#%u FAIL: %s: %s (%.1f s)\n", pass + failn, why, mmod_strerror(e), t);
		} else {
			char b[32];
			printf("#%u PASS: %s, %s, %.1f s\n", pass + failn, m.p.family, human(m.p.size, b), t);
		}
		fflush(stdout);
		if (!O->json) printf("remove the module\n");
		wait_for(dev, 0);
	}
	signal(SIGINT, on_sigint_cmd);
	signal(SIGTERM, on_sigint_cmd);
	led(MP_LED_AUTO);
	spi_off();
	if (O->json) printf("{\"total\":%u,\"pass\":%u,\"fail\":%u}\n", pass + failn, pass, failn);
	else printf("\n%u modules: %u passed, %u failed\n", pass + failn, pass, failn);
	return failn ? 1 : 0;
}

/* ---- Ctrl-C: the socket's pins released before machprog goes ---- */

static volatile sig_atomic_t leaving;

static void on_sigint_cmd(int s)
{
	(void)s;
	if (leaving++) _exit(130);
	static const char msg[] = "\nmachprog: interrupted: releasing the socket\n";
	if (write(2, msg, sizeof(msg) - 1) < 0) { }
	/* the command under way was cut off in the middle of a USB exchange;
	 * the protocol's sequence numbers keep this one apart from it */
	spi_off();
	_exit(130);
}

/* ---- dispatch ---- */

static void usage_mmod(void)
{
	fprintf(stderr,
	        "usage: machprog mmod info | read [ADDR [LEN]] [-o FILE] | write FILE [ADDR] |\n"
	        "       verify FILE [ADDR] | erase ADDR LEN | erase --all | blank [ADDR [LEN]] |\n"
	        "       crc [ADDR [LEN]] | protect [status|off] | widths [ADDR] |\n"
	        "       test [--destructive]\n"
	        "  options: --dev 0|1, --khz N, -y, -q, --json, --dry-run; write: --full,\n"
	        "  --no-verify, --no-preserve; write, test: --factory-loop (docs/mmod.md)\n");
}

int do_mmod(int argc, char **argv, const struct mmod_opts *o, int engine)
{
	O = o;
	unsigned khz = o->khz ? o->khz : DEFAULT_KHZ;
	mmodbus_init(&mb, &bus, &cl, khz, engine && !o->no_engine);
	if (argc < 1) {
		usage_mmod();
		return 2;
	}
	const char *c = argv[0];
	int r;
	signal(SIGINT, on_sigint_cmd);
	signal(SIGTERM, on_sigint_cmd);
	if (o->factory_loop) {
		if (!strcmp(c, "write")) {
			uint32_t n, addr = 0;
			if (argc < 2 || (argc > 2 && parse_num(argv[2], &addr))) {
				usage_mmod();
				return 2;
			}
			uint8_t *img = load_file(argv[1], &n);
			return factory_loop("write and verify each module", img, n, addr);
		}
		if (!strcmp(c, "test")) {
			if (o->destructive && !ask("the pattern test overwrites every module: go on?"))
				return 1;
			return factory_loop(o->destructive ? "pattern-test each module" : "test each module",
			                    NULL, 0, 0);
		}
		fprintf(stderr, "machprog: --factory-loop: with mmod write or mmod test\n");
		return 2;
	}
	if (!strcmp(c, "info")) r = cmd_info();
	else if (!strcmp(c, "read")) r = cmd_read(argc, argv);
	else if (!strcmp(c, "write")) r = cmd_write(argc, argv);
	else if (!strcmp(c, "verify")) r = cmd_verify(argc, argv);
	else if (!strcmp(c, "erase")) r = cmd_erase(argc, argv);
	else if (!strcmp(c, "blank")) r = cmd_blank(argc, argv);
	else if (!strcmp(c, "crc")) r = cmd_crc(argc, argv);
	else if (!strcmp(c, "protect")) r = cmd_protect(argc, argv);
	else if (!strcmp(c, "widths")) r = cmd_widths(argc, argv);
	else if (!strcmp(c, "test")) r = cmd_test();
	else r = -1;
	signal(SIGINT, SIG_DFL);
	signal(SIGTERM, SIG_DFL);
	if (r < 0) {
		usage_mmod();
		return 2;
	}
	if (verbose)
		printf("spi:    %u kHz; %u transfers, %u operations, %u loads, %u CRCs%s\n", khz_got,
		       mb.xfers, mb.ops, mb.loads, mb.crcs, bus.op ? "" : " (no MMOD engine)");
	return r;
}
