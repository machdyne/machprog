/*
 * mmodcmd_test: `machprog mmod ...` (mmodcmd.c) against a simulated
 * Schnecke with simulated modules: what the commands print and what they
 * leave in the memory, including the factory loop with modules going in
 * and out of the socket.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include "mpproto.h"
#include "mpdev.h"
#include "mpclient.h"
#include "spicmds.h"
#include "mmod.h"
#include "mmodcmd.h"
#include "mmodsim.h"

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %d: ", __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

int verbose;
void die_status(const char *what, int st)
{
	printf("die_status: %s: %d\n", what, st);
	exit(1);
}

/* the waits of the factory loop take no time here */
int nanosleep(const struct timespec *a, struct timespec *b)
{
	(void)a; (void)b;
	return 0;
}

static char out[1 << 16];

static int run(const char *line, const struct mmod_opts *o)
{
	char buf[512], *argv[16];
	int argc = 0;
	snprintf(buf, sizeof(buf), "%s", line);
	for (char *t = strtok(buf, " "); t && argc < 16; t = strtok(NULL, " ")) argv[argc++] = t;
	fflush(stdout);
	int saved = dup(1);
	FILE *tmp = tmpfile();
	dup2(fileno(tmp), 1);
	int r = do_mmod(argc, argv, o, 1);
	fflush(stdout);
	dup2(saved, 1);
	close(saved);
	rewind(tmp);
	size_t n = fread(out, 1, sizeof(out) - 1, tmp);
	out[n] = 0;
	fclose(tmp);
	return r;
}

static void opts(struct mmod_opts *o)
{
	memset(o, 0, sizeof(*o));
	o->dev = -1;
	o->yes = 1;
}

static const uint8_t ID_W25Q32[] = { 0xEF, 0x40, 0x16 };
static const uint8_t ID_MB85RS64V[] = { 0x04, 0x7F, 0x03, 0x02 };

/* the factory loop's socket: modules go in and out as SPI is switched on */
static int step, modules_in, stop_at;
static void script(void)
{
	step++;
	/* in for 12 switch-ons, out for 6; the job is inside the "in" window */
	int k = step % 18;
	int in = k >= 3 && k < 15;
	if (in && !dev[0].present) {
		/* a fresh module each time: erased */
		memset(dev[0].mem, 0xff, dev[0].size);
		modules_in++;
	}
	dev[0].present = in;
	if (step >= stop_at) raise(SIGINT);
}

int main(void)
{
	struct mp_transport t = { t_set, t_get, t_sleep, t_now, NULL };
	struct mmod_opts o;
	mp_client_init(&cl, &t);
	char path[] = "/tmp/mmodcmd_test_XXXXXX", rpath[64], line[256];
	int fd = mkstemp(path);
	snprintf(rpath, sizeof(rpath), "%s.read", path);

	/* an image */
	uint8_t img[10000];
	for (unsigned i = 0; i < sizeof(img); i++) img[i] = (uint8_t)(i * 13 + (i >> 8));
	if (write(fd, img, sizeof(img)) != (ssize_t)sizeof(img)) return 1;
	close(fd);

	/* an MMOD-D: NOR + F-RAM */
	mem_init(&dev[0], SIM_NOR, 4u << 20, ID_W25Q32, 3);
	mem_init(&dev[1], SIM_FRAM, 8u << 10, ID_MB85RS64V, 4);
	opts(&o);
	CHECK(run("info", &o) == 0 && strstr(out, "MMOD-D") && strstr(out, "Winbond") &&
	      strstr(out, "F-RAM (Fujitsu)") && strstr(out, "4 MB") && strstr(out, "8 KB"),
	      "info:\n%s", out);
	o.json = 1;
	CHECK(run("info", &o) == 0 && strstr(out, "\"dev\":0,\"result\":\"ok\"") &&
	      strstr(out, "\"size\":8192"), "info --json:\n%s", out);

	/* write, verify, read back, CRC */
	opts(&o);
	snprintf(line, sizeof(line), "write %s 0x1100", path);
	CHECK(run(line, &o) == 0 && strstr(out, "written:") && strstr(out, "verified") &&
	      !memcmp(dev[0].mem + 0x1100, img, sizeof(img)), "write:\n%s", out);
	CHECK(run(line, &o) == 0 && strstr(out, "0 of 3 units changed") && !strstr(out, "kept"), "rewrite:\n%s", out);
	snprintf(line, sizeof(line), "verify %s 0x1100", path);
	CHECK(run(line, &o) == 0 && strstr(out, "verified"), "verify:\n%s", out);
	dev[0].mem[0x1100 + 5000] ^= 1;
	CHECK(run(line, &o) == 1 && strstr(out, "file offset 5000"), "verify differs:\n%s", out);
	dev[0].mem[0x1100 + 5000] ^= 1;
	o.outfile = rpath;
	CHECK(run("read 0x1100 10000", &o) == 0 && strstr(out, "read 10000 bytes"), "read:\n%s", out);
	FILE *f = fopen(rpath, "rb");
	uint8_t back[10000];
	CHECK(f && fread(back, 1, sizeof(back), f) == sizeof(back) && !memcmp(back, img, sizeof(img)),
	      "read file");
	if (f) fclose(f);
	opts(&o);
	char want[32];
	snprintf(want, sizeof(want), "%08x", mmod_crc32(0, img, sizeof(img)));
	CHECK(run("crc 0x1100 10000", &o) == 0 && strstr(out, want), "crc:\n%s", out);
	CHECK(run("read 0x1100 32", &o) == 0 && strstr(out, "00001100  00 0d 1a"), "dump:\n%s", out);

	/* the second device */
	o.dev = 1;
	snprintf(line, sizeof(line), "write %s", path);
	CHECK(run(line, &o) == 1, "too large for the F-RAM");
	CHECK(run("blank", &o) == 0 && strstr(out, "blank: 0x0..0x1fff"), "F-RAM blank:\n%s", out);

	/* erase: rounded to sectors (asked: -y); dry run */
	opts(&o);
	o.dry_run = 1;
	CHECK(run("erase 0x1000 0x1000", &o) == 0 && strstr(out, "dry run") &&
	      dev[0].mem[0x1100] == img[0], "erase dry run:\n%s", out);
	opts(&o);
	CHECK(run("erase 0x1000 0x1800", &o) == 0 && strstr(out, "erased 8 KB at 0x1000"),
	      "erase:\n%s", out);
	CHECK(dev[0].mem[0x1100] == 0xff && dev[0].mem[0x2fff] == 0xff &&
	      dev[0].mem[0x3000] == img[0x3000 - 0x1100], "erased whole sectors only");
	o.yes = 0;
	CHECK(run("erase 0x3000 0x1000", &o) == 1 && dev[0].mem[0x3000] == img[0x3000 - 0x1100],
	      "not erased without -y on no terminal");

	/* test, non-destructive and destructive */
	opts(&o);
	CHECK(run("test", &o) == 0 && strstr(out, "PASS"), "test:\n%s", out);
	o.dev = 1;
	o.destructive = 1;
	CHECK(run("test", &o) == 0 && strstr(out, "PASS") && dev[1].mem[100] == 0xff,
	      "destructive test of the F-RAM:\n%s", out);

	/* protection */
	opts(&o);
	dev[0].bp = 2;
	snprintf(line, sizeof(line), "write %s", path);
	CHECK(run("protect", &o) == 0 && strstr(out, "ON"), "protect:\n%s", out);
	CHECK(run("protect off", &o) == 0 && strstr(out, "off") && !dev[0].bp, "protect off:\n%s", out);

	/* a device without an ID: told how to describe it */
	mem_free(&dev[0]);
	mem_free(&dev[1]);
	memset(dev, 0, sizeof(dev));
	mem_init(&dev[0], SIM_FRAM, 8u << 10, NULL, 0);
	opts(&o);
	CHECK(run("info", &o) == 0 && strstr(out, "no ID") && strstr(out, "plain MMOD"),
	      "no ID:\n%s", out);
	o.type = MMOD_FRAM;
	o.size = 8192;
	snprintf(line, sizeof(line), "write %s", path);
	CHECK(run(line, &o) == 1, "8 KB is too small for the image");
	CHECK(run("crc 0 16", &o) == 0, "with a profile");
	CHECK(run("info", &o) == 0 && strstr(out, "from the given"), "given profile:\n%s", out);

	/* the factory loop: three modules; one fails (stuck chip select) */
	mem_free(&dev[0]);
	memset(dev, 0, sizeof(dev));
	mem_init(&dev[0], SIM_NOR, 4u << 20, ID_W25Q32, 3);
	dev[0].present = 0;
	sim_on_enable = script;
	step = modules_in = 0;
	stop_at = 18 * 3 + 2;
	opts(&o);
	o.factory_loop = 1;
	snprintf(line, sizeof(line), "write %s 0x10", path);
	int r = run(line, &o);
	sim_on_enable = NULL;
	CHECK(r == 0 && strstr(out, "#1 PASS") && strstr(out, "#2 PASS") && strstr(out, "#3 PASS") &&
	      strstr(out, "3 modules: 3 passed, 0 failed") && modules_in == 3,
	      "factory loop (%d modules in):\n%s", modules_in, out);
	CHECK(!memcmp(dev[0].mem + 0x10, img, sizeof(img)), "the last module written");

	/* the same with JSON, and a module that fails */
	mem_free(&dev[0]);
	memset(dev, 0, sizeof(dev));
	mem_init(&dev[0], SIM_NOR, 4u << 20, ID_W25Q32, 3);
	dev[0].present = 0;
	dev[0].bp = 7;          /* protected: every write fails */
	sim_on_enable = script;
	step = modules_in = 0;
	stop_at = 18;
	o.json = 1;
	r = run(line, &o);
	sim_on_enable = NULL;
	CHECK(r == 1 && strstr(out, "\"result\":\"fail\"") && strstr(out, "\"fail\":1"),
	      "factory loop, a failure:\n%s", out);

	mem_free(&dev[0]);
	unlink(path);
	unlink(rpath);
	if (failures) {
		printf("mmodcmd_test: %d of %d checks failed\n", failures, checks);
		return 1;
	}
	printf("mmodcmd_test: %d checks passed (machprog mmod: info, write, verify, read, crc, "
	       "erase, blank, test, protect, factory loop)\n", checks);
	return 0;
}
