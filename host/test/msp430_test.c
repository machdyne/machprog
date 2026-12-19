/*
 * msp430_test: core/msp430/bsl.c against a simulated MSP430FR2433 ROM
 * BSL (bslsim.h), the image loader, and the `machprog msp430` commands
 * (msp430cmd.c) on the same.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "bsl.h"
#include "msp430cmd.h"
#include "bslsim.h"

int verbose;

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %d: ", __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

static struct mp_i2c bus;

static void write_file(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");
	fputs(text, f);
	fclose(f);
}

/* an Intel HEX record */
static void ihex_rec(char *out, uint32_t addr, uint8_t type, const uint8_t *d, int n)
{
	uint8_t sum = (uint8_t)(n + (addr >> 8) + addr + type);
	out += sprintf(out, ":%02X%04X%02X", n, addr & 0xFFFF, type);
	for (int i = 0; i < n; i++) {
		out += sprintf(out, "%02X", d[i]);
		sum = (uint8_t)(sum + d[i]);
	}
	sprintf(out, "%02X\n", (uint8_t)-sum);
}

/* a firmware image: 300 bytes at 0xC400, vectors with a reset vector of
 * 0xC400, one other vector, and 16 bytes of information FRAM */
static char fw_hex[1 << 15];
static uint8_t fw_code[300];

static void make_fw(const char *path, uint8_t seed)
{
	char *o = fw_hex;
	for (int i = 0; i < 300; i++) fw_code[i] = (uint8_t)(i * 7 + seed);
	for (int i = 0; i < 300; i += 16) {
		int n = 300 - i < 16 ? 300 - i : 16;
		ihex_rec(o, 0xC400 + i, 0, fw_code + i, n);
		o += strlen(o);
	}
	uint8_t vec[2] = { 0x00, 0xC4 };
	ihex_rec(o, 0xFFFE, 0, vec, 2); o += strlen(o);
	uint8_t v2[2] = { (uint8_t)(0x10 + seed), 0xC4 };   /* each image its own password */
	ihex_rec(o, 0xFFF0, 0, v2, 2); o += strlen(o);
	uint8_t info[16];
	for (int i = 0; i < 16; i++) info[i] = (uint8_t)(0xA0 + i + seed);
	ihex_rec(o, 0x1800, 0, info, 16); o += strlen(o);
	ihex_rec(o, 0, 1, NULL, 0);
	write_file(path, fw_hex);
}

static int run(const char *line, struct msp430_opts *o)
{
	char buf[512], *argv[16];
	int argc = 0;
	snprintf(buf, sizeof(buf), "%s", line);
	for (char *t = strtok(buf, " "); t && argc < 16; t = strtok(NULL, " ")) argv[argc++] = t;
	fflush(stdout);
	int saved = dup(1), saved2 = dup(2);
	FILE *tmp = tmpfile();
	dup2(fileno(tmp), 1);
	dup2(fileno(tmp), 2);
	int r = do_msp430(&bus, argc, argv, o);
	fflush(stdout);
	fflush(stderr);
	dup2(saved, 1);
	dup2(saved2, 2);
	close(saved);
	close(saved2);
	fclose(tmp);
	return r;
}

static void test_core(void)
{
	struct bsl b;
	uint8_t v[4], pw[32], d[BSL_BLOCK], r[BSL_BLOCK];
	uint16_t crc;

	/* TI's example: TX BSL Version is 80 01 00 19 E8 62 */
	uint8_t c19 = 0x19;
	CHECK(bsl_crc16(0xFFFF, &c19, 1) == 0x62E8, "crc %04x", bsl_crc16(0xFFFF, &c19, 1));

	bsim_reset();
	bsim_bus(&bus);
	bsl_init(&b, &bus, 0);
	CHECK(b.addr == 0x48, "default address");
	CHECK(bsl_probe(&b) == 0, "probe");
	bsim.present = 0;
	CHECK(bsl_probe(&b) == BSL_E_ABSENT, "absent");
	bsim.present = 1;

	/* locked */
	for (int i = 0; i < BSL_BLOCK; i++) d[i] = (uint8_t)(i ^ 0x3C);
	CHECK(bsl_write(&b, 0xC400, d, 16) == BSL_MSG_LOCKED, "write locked");
	CHECK(bsim.mem[0xC400] == 0xFF, "not written while locked");
	CHECK(bsl_version(&b, v) == BSL_E_BUS && b.bus_err == MP_I2C_R_STRETCH,
	      "a locked data answer stalls the read");

	/* the blank password */
	bsl_password_blank(pw);
	CHECK(bsl_password(&b, pw) == BSL_MSG_OK, "blank password");
	CHECK(bsl_version(&b, v) == BSL_MSG_OK && v[1] == 0x08, "version");
	CHECK(bsl_write(&b, 0xC400, d, BSL_BLOCK) == BSL_MSG_OK, "write a block");
	CHECK(!memcmp(bsim.mem + 0xC400, d, BSL_BLOCK), "written");
	CHECK(bsl_read(&b, 0xC400, r, BSL_BLOCK) == BSL_MSG_OK && !memcmp(r, d, BSL_BLOCK), "read");
	CHECK(bsl_crc(&b, 0xC400, BSL_BLOCK, &crc) == BSL_MSG_OK &&
	      crc == bsl_crc16(0xFFFF, d, BSL_BLOCK), "crc check");
	CHECK(bsl_write(&b, 0xC400, d, BSL_BLOCK + 1) == BSL_E_ARG, "too long");
	CHECK(bsl_read(&b, 0xFFFFF, r, 2) == BSL_E_ARG, "past 20 bits");
	/* a write outside FRAM: the BSL's write check fails */
	CHECK(bsl_write(&b, 0x4000, d, 4) == BSL_MSG_WRITE_CHECK, "write check");

	/* faults: busy, a spoiled answer */
	bsim.busy = 2;
	CHECK(bsl_read(&b, 0xC400, r, 8) == BSL_MSG_OK, "busy: asked again");
	bsim.corrupt = 1;
	CHECK(bsl_read(&b, 0xC400, r, 8) == BSL_E_CRC, "corrupt answer");
	CHECK(bsl_read(&b, 0xC400, r, 8) == BSL_MSG_OK, "next one fine");

	/* a bad packet: the BSL's acknowledgment */
	uint8_t bad[6] = { 0x80, 0x01, 0x00, 0x19, 0x00, 0x00 };
	CHECK(bus.xfer(bus.ctx, 0x48, bad, 6, 0, 0) == 0, "bad packet sent");
	uint8_t a1;
	CHECK(bus.xfer(bus.ctx, 0x48, 0, 0, &a1, 1) == 0 && a1 == BSL_ACK_CHECKSUM, "checksum NAK");

	/* a wrong password erases */
	memset(pw, 0x12, sizeof(pw));
	CHECK(bsl_password(&b, pw) == BSL_MSG_PASSWORD, "wrong password");
	CHECK(bsim.mem[0xC400] == 0xFF && bsim.erases == 1, "erased itself");
	CHECK(bsl_write(&b, 0xC400, d, 4) == BSL_MSG_LOCKED, "locked again");

	/* mass erase, then the blank password */
	CHECK(bsl_mass_erase(&b) == BSL_MSG_OK, "mass erase");
	bsl_password_blank(pw);
	CHECK(bsl_password(&b, pw) == BSL_MSG_OK, "blank after erase");

	/* load PC: no answer, the BSL is gone */
	CHECK(bsl_load_pc(&b, 0xC400) == 0 && bsim.pc == 0xC400, "load pc");
	CHECK(bsl_probe(&b) == BSL_E_ABSENT, "gone after load pc");
}

/* an image text from records: addr, type, bytes */
static char img_text[4096];
static void rec(uint32_t addr, uint8_t type, const char *bytes, int n)
{
	ihex_rec(img_text + strlen(img_text), addr, type, (const uint8_t *)bytes, n);
}

static void test_images(void)
{
	struct msp_img im;
	char err[200];
	uint8_t pw[32];

	img_text[0] = 0;
	rec(0xC400, 0, "\x01\x02\x03\x04", 4);
	rec(0xFFFE, 0, "\x00\xC4", 2);
	rec(0, 1, "", 0);
	CHECK(!msp_img_parse(&im, img_text, err, sizeof(err)), "ihex: %s", err);
	CHECK(im.count == 6 && im.lo == 0xC400 && im.hi == 0x10000, "ihex extent");
	CHECK(im.d[0xC402] == 3, "ihex data");
	msp_img_password(&im, pw);
	CHECK(pw[30] == 0x00 && pw[31] == 0xC4 && pw[0] == 0xFF, "password from vectors");
	msp_img_free(&im);

	char bad[4096];
	strcpy(bad, img_text);
	bad[strlen(":0400C4000102030")] ^= 1;          /* a data digit */
	CHECK(msp_img_parse(&im, bad, err, sizeof(err)), "ihex bad checksum");

	img_text[0] = 0;
	rec(0xC400, 0, "\x01\x02", 2);
	CHECK(msp_img_parse(&im, img_text, err, sizeof(err)), "ihex without eof");

	img_text[0] = 0;
	rec(0xC400, 0, "\x01\x02", 2);
	rec(0xC400, 0, "\x09", 1);
	rec(0, 1, "", 0);
	CHECK(msp_img_parse(&im, img_text, err, sizeof(err)), "ihex conflicting bytes");

	img_text[0] = 0;
	rec(0, 4, "\x00\x01", 2);
	rec(0x0000, 0, "\x55", 1);
	rec(0, 1, "", 0);
	CHECK(!msp_img_parse(&im, img_text, err, sizeof(err)) && im.d[0x10000] == 0x55,
	      "ihex extended address: %s", err);
	msp_img_free(&im);

	CHECK(!msp_img_parse(&im, "@C400\n31 40 00 24\n@FFFE\n00 C4\nq\n", err, sizeof(err)),
	      "ti-txt: %s", err);
	CHECK(im.count == 6 && im.d[0xC401] == 0x40 && im.d[0xFFFF] == 0xC4, "ti-txt data");
	msp_img_free(&im);
	CHECK(msp_img_parse(&im, "@C400\n31 40\n", err, sizeof(err)), "ti-txt without q");
	CHECK(msp_img_parse(&im, "\x7f" "ELF", err, sizeof(err)), "elf refused");
}

static void test_commands(void)
{
	struct msp430_opts o;
	const char *fw1 = "/tmp/msp430_test_fw1.hex", *fw2 = "/tmp/msp430_test_fw2.hex";
	make_fw(fw2, 9);
	make_fw(fw1, 1);
	memset(&o, 0, sizeof(o));
	o.yes = 1;
	o.quiet = 1;
	o.settle_ms = -1;

	bsim_reset();
	bsim.present = 0;
	o.wait_s = 1;
	CHECK(run("probe", &o) == 1, "probe: nobody there");
	o.wait_s = -1;
	bsim.present = 1;
	CHECK(run("probe", &o) == 0, "probe");
	CHECK(run("read 0x1800 16", &o) == 1, "read needs a password");

	/* a blank module: flash (erase, blank password), verify by CRC */
	CHECK(run("flash /tmp/msp430_test_fw1.hex", &o) == 0, "flash a blank chip");
	CHECK(!memcmp(bsim.mem + 0xC400, fw_code, 300), "code written");
	CHECK(bsim.mem[0xFFFE] == 0x00 && bsim.mem[0xFFFF] == 0xC4, "reset vector");
	CHECK(bsim.mem[0x1800] == 0xA1, "information FRAM written");
	CHECK(bsim.erases == 1, "erased first");

	/* verify and read with the image as password */
	o.password = fw1;
	CHECK(run("verify /tmp/msp430_test_fw1.hex", &o) == 0, "verify");
	bsim.mem[0xC410] ^= 1;
	CHECK(run("verify /tmp/msp430_test_fw1.hex", &o) == 1, "verify finds a changed byte");
	bsim.mem[0xC410] ^= 1;
	o.outfile = "/tmp/msp430_test_read.bin";
	CHECK(run("read 0xC400 300", &o) == 0, "read");
	FILE *f = fopen(o.outfile, "rb");
	uint8_t got[300];
	CHECK(f && fread(got, 1, 300, f) == 300 && !memcmp(got, fw_code, 300), "read data");
	if (f) fclose(f);
	o.outfile = NULL;

	/* the information FRAM test leaves it as it was */
	uint8_t before[64];
	memcpy(before, bsim.mem + 0x1800, 64);
	CHECK(run("test", &o) == 0, "test");
	CHECK(!memcmp(before, bsim.mem + 0x1800, 64), "test restored the information FRAM");
	int erases = bsim.erases;

	/* an update with the right password: no erase; --run starts it */
	o.password = fw1;
	o.run = 1;
	CHECK(run("flash /tmp/msp430_test_fw2.hex", &o) == 0, "update with the password");
	CHECK(bsim.erases == erases, "no erase on an update");
	make_fw(fw2, 9);                /* fw_code: what fw2 holds */
	CHECK(!memcmp(bsim.mem + 0xC400, fw_code, 300), "new code");
	CHECK(bsim.pc == 0xC400, "started at the reset vector");
	o.run = 0;

	/* the wrong password: the chip erases itself, flash goes on */
	bsim.present = 1;
	make_fw(fw1, 1);
	o.password = fw1;               /* the chip holds fw2: the wrong password */
	CHECK(run("flash /tmp/msp430_test_fw1.hex", &o) == 0, "flash after a wrong password");
	CHECK(bsim.wrong_passwords == 1 && !memcmp(bsim.mem + 0xC400, fw_code, 300),
	      "erased and written");
	/* but verify with a wrong password fails (and erased the chip) */
	o.password = fw2;
	CHECK(run("verify /tmp/msp430_test_fw1.hex", &o) == 1, "verify with a wrong password");
	CHECK(bsim.mem[0xC400] == 0xFF, "erased by the wrong password");

	/* a BSL that acknowledges mass erase without a message */
	bsim_reset();
	bsim.ack_only_erase = 1;
	o.password = NULL;
	CHECK(run("erase", &o) == 0, "erase, ack only");
	CHECK(run("flash /tmp/msp430_test_fw1.hex", &o) == 0, "flash, ack-only erase");
	CHECK(!memcmp(bsim.mem + 0xC400, fw_code, 300), "written after ack-only erase");

	/* outside the FRAM: refused unless --force */
	write_file("/tmp/msp430_test_ram.hex", ":022000000102DB\n:00000001FF\n");
	CHECK(run("flash /tmp/msp430_test_ram.hex", &o) == 1, "outside FRAM refused");
	CHECK(run("erase", &o) == 0, "erase");
	o.blank = 1;
	CHECK(run("probe", &o) == 0, "probe --blank on an erased chip");
	o.blank = 0;
	o.yes = 0;
	CHECK(run("erase", &o) == 1, "erase asks (no terminal: refused)");

	unlink(fw1);
	unlink(fw2);
	unlink("/tmp/msp430_test_read.bin");
	unlink("/tmp/msp430_test_ram.hex");
}

/* examples/ls30-blink: it loads, fits the FRAM, flashes, and its password
 * is its reset vector */
static void test_example(void)
{
	struct msp_img im;
	struct msp430_opts o;
	char err[200];
	const char *p = "../examples/ls30-blink/blink.txt";
	if (access(p, R_OK)) { printf("msp430_test: %s missing, skipped\n", p); return; }
	CHECK(!msp_img_load(&im, p, err, sizeof(err)), "blink.txt: %s", err);
	uint8_t pw[32];
	msp_img_password(&im, pw);
	CHECK(pw[30] == 0x00 && pw[31] == 0xC4 && pw[29] == 0xFF, "blink.txt password");
	msp_img_free(&im);
	memset(&o, 0, sizeof(o));
	o.yes = o.quiet = 1;
	o.settle_ms = -1;
	bsim_reset();
	CHECK(run("flash ../examples/ls30-blink/blink.txt", &o) == 0, "flash blink.txt");
	CHECK(bsim.mem[0xC400] == 0xB2 && bsim.mem[0xFFFF] == 0xC4, "blink.txt written");
	o.password = p;
	CHECK(run("test", &o) == 0, "test after blink.txt, with its password");
}

/* a flash cut off at any packet leaves a chip that starts the BSL (reset
 * vector 0xFFFF) or the complete new firmware, both after an erase and on
 * an update with the password */
static void test_cutoff(void)
{
	struct msp430_opts o;
	const char *f1 = "/tmp/msp430_test_cut1.hex", *f2 = "/tmp/msp430_test_cut2.hex";
	uint8_t code1[300];
	bsim_bus(&bus);
	make_fw(f1, 1);
	memcpy(code1, fw_code, 300);
	make_fw(f2, 2);
	for (int upd = 0; upd < 2; upd++) {
		int bad = 0, cuts = 0;
		for (int cut = 1; cut < 40; cut++) {
			memset(&o, 0, sizeof(o));
			o.yes = o.quiet = 1;
			o.settle_ms = -1;
			bsim_reset();
			if (upd) {
				CHECK(run("flash /tmp/msp430_test_cut1.hex", &o) == 0, "first firmware");
				bsim.present = 1;
				bsim.unlocked = 0;
				o.password = f1;
			}
			bsim.cut_after = bsim.packets + cut;
			int r = run("flash /tmp/msp430_test_cut2.hex", &o);
			bsim.cut_after = 0;
			if (r == 0) break;
			cuts++;
			uint16_t rv = (uint16_t)(bsim.mem[0xFFFE] | bsim.mem[0xFFFF] << 8);
			/* a chip that starts firmware must hold all of fw2 (fw_code,
			 * made last), or still all of fw1 (nothing written yet) */
			int new_ok = !memcmp(bsim.mem + 0xC400, fw_code, 300) && bsim.mem[0xFFF0] == 0x12;
			int old_ok = !memcmp(bsim.mem + 0xC400, code1, 300) && bsim.mem[0xFFF0] == 0x11;
			if (rv != 0xFFFF && !new_ok && !old_ok) bad++;
		}
		CHECK(cuts > 5 && !bad, "%s: %d of %d cut-off flashes left a reset vector",
		      upd ? "update" : "erase", bad, cuts);
	}
	unlink(f1);
	unlink(f2);
}

/* every read mode works against the simulated BSL; diag finds one */
static void test_modes(void)
{
	static const char *names[] = { "one", "ack", "bytes", "combined" };
	struct msp430_opts o;
	const char *fw = "/tmp/msp430_test_modes.hex";
	bsim_bus(&bus);
	make_fw(fw, 3);
	for (int m = 0; m < 4; m++) {
		memset(&o, 0, sizeof(o));
		o.yes = o.quiet = 1;
		o.settle_ms = -1;
		o.read_mode = names[m];
		bsim_reset();
		CHECK(run("flash /tmp/msp430_test_modes.hex", &o) == 0, "flash, read mode %s", names[m]);
		CHECK(!memcmp(bsim.mem + 0xC400, fw_code, 300), "written, read mode %s", names[m]);
		o.password = fw;
		CHECK(run("test", &o) == 0, "test, read mode %s", names[m]);
	}
	memset(&o, 0, sizeof(o));
	o.settle_ms = -1;
	o.read_mode = "sideways";
	CHECK(run("probe", &o) == 2, "unknown read mode");
	o.read_mode = NULL;
	bsim_reset();
	o.blank = 1;
	CHECK(run("diag", &o) == 0, "diag");
	o.blank = 0;
	CHECK(run("diag", &o) == 2, "diag needs a password");
	unlink(fw);
}

/* waiting for a module to be plugged in, and an LS30's rescue window */
static void test_wait(void)
{
	struct msp430_opts o;
	memset(&o, 0, sizeof(o));
	o.yes = o.quiet = 1;
	o.settle_ms = -1;
	o.wait_s = -1;
	bsim_bus(&bus);
	bsim_reset();
	bsim_ms = 0;
	bsim.appear_at = 3000;
	CHECK(run("probe", &o) == 0, "probe: the module plugged in after 3 s");
	bsim_reset();
	bsim_ms = 0;
	bsim.appear_at = 4000;
	o.wait_s = 2;
	CHECK(run("probe", &o) == 1, "probe: --wait 2 gives up");
	o.wait_s = -1;
	/* an LS30 with BASIC: its firmware answers once, the BSL 80 ms later */
	bsim_reset();
	bsim_ms = 0;
	bsim.appear_at = 500;
	bsim.rescue_ms = 80;
	o.blank = 1;
	CHECK(run("test", &o) == 0, "test through the rescue window");
	bsim_reset();
	bsim_ms = 0;
	bsim.rescue_ms = 5000;
	CHECK(run("probe", &o) == 1, "answered once, then no more");
}

int main(void)
{
	test_wait();
	test_modes();
	test_cutoff();
	test_core();
	test_example();
	test_images();
	test_commands();
	printf("msp430_test: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
