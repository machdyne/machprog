/*
 * sechsfile_test: files on a Sechs module through its I2C console, end to
 * end: core/sechs (sfiles.c) on the Sechs master of machdyne/sechs
 * (sechsm.c), the host's I2C bus over the protocol (sechsi2c.c,
 * mpclient.c, mpdev.c), and a simulated module (basicsim.h: the real
 * module core with a stand-in for BASIC's console, in its own thread);
 * then the `machprog sechs` commands (sechscmd.c) on the same.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>
#include "mpproto.h"
#include "mpdev.h"
#include "mpclient.h"
#include "sxcheck.h"
#include "sechsi2c.h"
#include "sfiles.h"
#include "sechscmd.h"
#include "basicsim.h"

void mp_test_irq_off(void) { }
void mp_test_irq_on(void) { }

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %d: ", __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

/* what sechscmd.c takes from machprog.c */
struct mp_client cl;
int verbose;
int flash_image_chip(const uint8_t *img, uint32_t len) { (void)img; (void)len; return 0; }

/* ---- the programmer: the I2C commands, the LED ---- */

static uint8_t handler(uint8_t cmd, const uint8_t *in, uint8_t inlen,
                       uint8_t *out, uint8_t *outlen)
{
	if (cmd == MP_CMD_I2C) return inlen >= 2 ? bs_i2c(in, inlen, out, outlen) : MP_ST_BAD_ARG;
	if (cmd == MP_CMD_I2C_SCAN) return bs_scan(out, outlen);
	if (cmd == MP_CMD_LED) return MP_ST_OK;
	return MP_ST_BAD_CMD;
}

static uint64_t now_us;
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
static void t_sleep(void *ctx, unsigned us) { (void)ctx; now_us += us; }
static uint64_t t_now(void *ctx) { (void)ctx; return now_us += 10; }

/* quicker than on a real 10 kHz bus: the simulated module answers at once */
static const struct sf_timing fast = { 1000, 15, 50, 60, 20000, 1000 };

static struct mp_i2c i2c;
static struct sf_bus sb;

static const char *prog1 =
	"10 print \"hello\"\n"
	"20   let a = a + 1\r\n"
	"\n"
	"30 goto 10\n";

static char out[1 << 16];

/* runs `machprog sechs LINE` with its output captured in out */
static int run(const char *line, struct sechs_opts *o)
{
	char buf[512], *argv[16];
	int argc = 0;
	snprintf(buf, sizeof(buf), "%s", line);
	for (char *t = strtok(buf, " "); t && argc < 16; t = strtok(NULL, " ")) argv[argc++] = t;
	fflush(stdout);
	int saved = dup(1);
	FILE *tmp = tmpfile();
	dup2(fileno(tmp), 1);
	int r = do_sechs(argc, argv, o);
	fflush(stdout);
	dup2(saved, 1);
	close(saved);
	rewind(tmp);
	size_t n = fread(out, 1, sizeof(out) - 1, tmp);
	out[n] = 0;
	fclose(tmp);
	return r;
}

static void opts(struct sechs_opts *o)
{
	memset(o, 0, sizeof(*o));
	o->timing = &fast;
	o->yes = 1;
	o->poll_ms = 1;
}

static void write_file(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");
	fputs(text, f);
	fclose(f);
}

static char *read_file(const char *path)
{
	static char b[1 << 16];
	FILE *f = fopen(path, "r");
	if (!f) return NULL;
	size_t n = fread(b, 1, sizeof(b) - 1, f);
	b[n] = 0;
	fclose(f);
	return b;
}

static void lock(void) { pthread_mutex_lock(&sim_lock); }
static void unlock(void) { pthread_mutex_unlock(&sim_lock); }

/* the factory loop's socket: a module in for 3 probes, out for 3 */
static int stop_after;
static void probe_script(void)
{
	int k = sig_reads % 6;
	lock();
	int in = k >= 1 && k < 4;
	if (in && !bs.present) bs_fresh();
	bs.present = in;
	unlock();
	if (sig_reads >= stop_after) raise(SIGINT);
}

static char names[512];
static void collect(void *ctx, const char *name)
{
	(void)ctx;
	strcat(names, name);
	strcat(names, " ");
}

static void core_cases(void)
{
	char *scratch = malloc(1 << 16), buf[4096];
	struct sf_put_result r;
	const uint8_t A = 0x0C;
	int e;

	/* a program: sent, saved, read back against the module's own LIST */
	e = sf_put(&sb, A, "boot.bas", prog1, (int)strlen(prog1), 0, scratch, 1 << 16, &r, &fast);
	CHECK(e == 0 && r.lines == 3, "put: %s, %d lines, line %d %s", sf_strerror(e), r.lines,
	      r.bad_line, r.msg);
	lock();
	int f = bs_find("BOOT.BAS");
	CHECK(f >= 0 && !strcmp(bs.file[f].data, "10 PRINT \"hello\"\n20 LET A = A + 1\n30 GOTO 10\n"),
	      "stored: %s", f >= 0 ? bs.file[f].data : "(none)");
	unlock();

	/* DIR, TYPE */
	names[0] = 0;
	e = sf_dir(&sb, A, collect, NULL, buf, sizeof(buf), &fast);
	CHECK(e == 1 && !strcmp(names, "BOOT.BAS "), "dir: %d %s", e, names);
	e = sf_get(&sb, A, "BOOT.BAS", buf, sizeof(buf), &fast);
	CHECK(e > 0 && !strcmp(buf, "10 PRINT \"hello\"\n20 LET A = A + 1\n30 GOTO 10\n"), "get: %s", buf);
	e = sf_get(&sb, A, "NONE.BAS", buf, sizeof(buf), &fast);
	CHECK(e == SF_E_MODULE && strstr(buf, "NOT FOUND"), "missing: %d %s", e, buf);
	CHECK(sf_get(&sb, A, "TOOLONGNAME.BAS", buf, sizeof(buf), &fast) == SF_E_NAME, "bad name");
	CHECK(!sf_name_ok("A.BASX") && !sf_name_ok(".BAS") && !sf_name_ok("A B.BAS") &&
	      sf_name_ok("LOG.DAT") && sf_name_ok("ABCDEFGH.XYZ") && sf_name_ok("README"),
	      "8.3 names");

	/* sources that cannot be sent: nothing typed */
	lock(); int typed = bs.typed; unlock();
	e = sf_put(&sb, A, "X.BAS", "10 print 1\nrun\n", 15, 0, scratch, 1 << 16, &r, &fast);
	lock(); int typed2 = bs.typed; unlock();
	CHECK(e == SF_E_SOURCE && r.bad_line == 2 && typed2 == typed, "immediate line: %s line %d",
	      sf_strerror(e), r.bad_line);
	char longl[200];
	memset(longl, 'x', sizeof(longl));
	memcpy(longl, "10 REM ", 7);
	longl[150] = '\n';
	CHECK(sf_put(&sb, A, "X.BAS", longl, 151, 0, scratch, 1 << 16, &r, &fast) == SF_E_SOURCE &&
	      r.bad_line == 1, "too long");
	CHECK(sf_put(&sb, A, "X.BAS", "\n\n", 2, 0, scratch, 1 << 16, &r, &fast) == SF_E_SOURCE,
	      "no lines");

	/* a line the module refuses: where, and what it said */
	const char *bad = "10 print 1\n20 print @@\n30 end\n";
	e = sf_put(&sb, A, "BAD.BAS", bad, (int)strlen(bad), 0, scratch, 1 << 16, &r, &fast);
	CHECK(e == SF_E_MODULE && r.bad_line == 2 && !strcmp(r.msg, "SYNTAX ERROR"),
	      "refused line: %s line %d \"%s\"", sf_strerror(e), r.bad_line, r.msg);
	lock(); CHECK(bs_find("BAD.BAS") < 0, "not saved"); unlock();

	/* a module that stores something else: found by the read-back */
	lock(); bs.corrupt_save = 1; unlock();
	e = sf_put(&sb, A, "C.BAS", prog1, (int)strlen(prog1), 0, scratch, 1 << 16, &r, &fast);
	CHECK(e == SF_E_VERIFY, "corrupt save: %s", sf_strerror(e));
	lock(); bs.corrupt_save = 0; unlock();

	/* a running program: halted first; or refused */
	lock(); bs.running = 1; bs_status(); unlock();
	e = sf_put(&sb, A, "R.BAS", prog1, (int)strlen(prog1), SF_PUT_NO_HALT, scratch, 1 << 16, &r, &fast);
	CHECK(e == SF_E_RUNNING, "no halt: %s", sf_strerror(e));
	e = sf_put(&sb, A, "R.BAS", prog1, (int)strlen(prog1), 0, scratch, 1 << 16, &r, &fast);
	CHECK(e == 0 && r.halted, "halted first: %s %d", sf_strerror(e), r.halted);

	/* a program longer than the module's console buffers, both ways */
	char *big = malloc(8192);
	int n = 0;
	for (int i = 1; i <= 40; i++)
		n += sprintf(big + n, "%d rem line number %d of a long program, to fill the buffers\n",
		             i * 10, i);
	e = sf_put(&sb, A, "BIG.BAS", big, n, 0, scratch, 1 << 16, &r, &fast);
	CHECK(e == 0 && r.lines == 40 && r.listing_len > 64 * 20, "big: %s %d lines, %d bytes",
	      sf_strerror(e), r.lines, r.listing_len);
	e = sf_get(&sb, A, "BIG.BAS", scratch, 1 << 16, &fast);
	CHECK(e == r.listing_len, "big read: %d", e);

	/* too big for the module's memory */
	n = 0;
	for (int i = 1; i <= 90; i++) n += sprintf(big + n, "%d rem %050d\n", i, i);
	e = sf_put(&sb, A, "HUGE.BAS", big, n, 0, scratch, 1 << 16, &r, &fast);
	CHECK(e == SF_E_MODULE && !strcmp(r.msg, "NO MEMORY") && r.bad_line > 1,
	      "no memory: %s %s line %d", sf_strerror(e), r.msg, r.bad_line);
	free(big);

	/* verify: holds it; does not; nothing saved either way */
	e = sf_verify(&sb, A, "BOOT.BAS", prog1, (int)strlen(prog1), scratch, 1 << 16, &r, &fast);
	CHECK(e == 0, "verify: %s", sf_strerror(e));
	lock(); int nf = bs.nfile; unlock();
	e = sf_verify(&sb, A, "BOOT.BAS", "10 print 2\n", 11, scratch, 1 << 16, &r, &fast);
	lock();
	f = bs_find("BOOT.BAS");
	CHECK(e == SF_E_VERIFY && bs.nfile == nf && strstr(bs.file[f].data, "hello"),
	      "verify differs, nothing saved: %s", sf_strerror(e));
	unlock();

	/* delete */
	CHECK(sf_del(&sb, A, "R.BAS", buf, sizeof(buf), &fast) == 0, "del");
	CHECK(sf_del(&sb, A, "R.BAS", buf, sizeof(buf), &fast) == SF_E_MODULE &&
	      strstr(buf, "NOT FOUND"), "del again: %s", buf);
	names[0] = 0;
	e = sf_dir(&sb, A, collect, NULL, buf, sizeof(buf), &fast);
	CHECK(e == 3 && strstr(names, "BOOT.BAS") && strstr(names, "BIG.BAS") && strstr(names, "C.BAS"),
	      "dir: %d %s", e, names);

	/* a command's own output, without the echo; OK bit */
	CHECK(sf_command(&sb, A, "PRINT 1234+4321", buf, sizeof(buf), 50, &fast) == 0 &&
	      !strcmp(buf, "SYNTAX ERROR\n") && sf_command_line_answer(buf),
	      "BASIC 1: no immediate mode, the command line's answer: [%s]", buf);
	lock(); bs.immediate = 1; unlock();
	CHECK(sf_command(&sb, A, "PRINT 1234+4321", buf, sizeof(buf), 50, &fast) == 1 &&
	      !strcmp(buf, " 5555\n") && sf_command_line_answer(buf),
	      "a BASIC with immediate mode: [%s]", buf);
	lock(); bs.immediate = 0; unlock();
	CHECK(!sf_command_line_answer("SYNTAX ERROR IN 30\n") &&
	      !sf_command_line_answer("GOT INPUT\n") &&
	      sf_command_line_answer("PRINT 1234+4321\r\nSYNTAX ERROR\r\n"),
	      "a program's error, or INPUT, is not the command line");
	CHECK(sf_command(&sb, A, "FROB", buf, sizeof(buf), 50, &fast) == 0 &&
	      !strcmp(buf, "SYNTAX ERROR\n"), "failing command: [%s]", buf);

	/* a program running, its STATUS stale (as on LS1x): the console is
	 * found not taking commands, without waiting for ever even while the
	 * program prints; put halts it */
	lock(); bs.stale_status = 1; bs.running = 1; bs.chatty = 1; unlock();
	usleep(20000);
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	e = sf_ready(&sb, A, 0, NULL, &fast);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	CHECK(e == SF_E_RUNNING && t1.tv_sec - t0.tv_sec < 5, "busy console: %s", sf_strerror(e));
	e = sf_put(&sb, A, "BOOT.BAS", prog1, (int)strlen(prog1), 0, scratch, 1 << 16, &r, &fast);
	CHECK(e == 0, "put halts the chatty program: %s", sf_strerror(e));
	lock(); CHECK(!bs.running, "halted"); bs.stale_status = bs.chatty = 0; unlock();

	/* a program waiting at INPUT takes the next line as input: found,
	 * nothing saved */
	const char *inp = "10 INPUT A\n20 PRINT A\n";
	CHECK(sf_put(&sb, A, "IN.BAS", inp, (int)strlen(inp), 0, scratch, 1 << 16, &r, &fast) == 0,
	      "put an INPUT program");
	CHECK(sf_command_ex(&sb, A, "RUN", buf, sizeof(buf), 50, SF_CMD_LOOSE, &fast) == 1 &&
	      strstr(buf, "? "), "it waits: [%s]", buf);
	lock(); CHECK(bs.input_wait, "waiting at INPUT"); f = bs_find("BOOT.BAS"); unlock();
	e = sf_put(&sb, A, "BOOT.BAS", "10 PRINT 9\n", 11, 0, scratch, 1 << 16, &r, &fast);
	lock();
	CHECK(e == SF_E_RUNNING && !bs.input_wait && strstr(bs.file[bs_find("BOOT.BAS")].data, "hello"),
	      "INPUT: %s, BOOT.BAS kept", sf_strerror(e));
	unlock();

	/* a line BASIC lists longer than LOAD reads: refused, not saved */
	char lng[200] = "10 ";
	for (int i = 0; i < 17; i++) strcat(lng, "RETURN:");
	strcat(lng, "\n");
	e = sf_put(&sb, A, "LONG.BAS", lng, (int)strlen(lng), 0, scratch, 1 << 16, &r, &fast);
	lock();
	CHECK(e == SF_E_LONG && bs_find("LONG.BAS") < 0 && strstr(r.msg, "10 is longer"),
	      "listed too long: %s [%s]", sf_strerror(e), r.msg);
	unlock();

	/* a slow, silent SAVE is waited for; a late error is seen even
	 * without the read-back */
	lock(); bs.save_delay_ms = 200; unlock();
	e = sf_put(&sb, A, "SLOW.BAS", prog1, (int)strlen(prog1), 0, scratch, 1 << 16, &r, &fast);
	CHECK(e == 0, "slow SAVE: %s", sf_strerror(e));
	lock(); bs.save_fail_late = 1; unlock();
	e = sf_put(&sb, A, "SLOW2.BAS", prog1, (int)strlen(prog1), SF_PUT_NO_VERIFY, scratch,
	           1 << 16, &r, &fast);
	CHECK(e == SF_E_MODULE && !strcmp(r.msg, "DISK FULL"), "late failure: %s [%s]",
	      sf_strerror(e), r.msg);
	lock(); bs.save_delay_ms = bs.save_fail_late = 0; unlock();

	/* nobody there */
	CHECK(sf_get(&sb, 0x33, "BOOT.BAS", buf, sizeof(buf), &fast) == SF_E_BUS, "absent");
	free(scratch);
}

static void cli_cases(void)
{
	struct sechs_opts o;
	char dir[] = "/tmp/sechsfile_test_XXXXXX";
	char path[700], rd[256];
	if (!mkdtemp(dir)) return;
	snprintf(path, sizeof(path), "%s/prog.bas", dir);
	snprintf(rd, sizeof(rd), "%s/got.bas", dir);
	write_file(path, prog1);

	lock(); bs_fresh(); unlock();
	opts(&o);
	CHECK(run("scan", &o) == 0 && strstr(out, "0x0C  Sechs 0.5  SIM  Machdyne BASIC"), "scan:\n%s", out);
	CHECK(run("info", &o) == 0 && strstr(out, "info:        mod=SIM"), "info:\n%s", out);

	char cmd[800];
	snprintf(cmd, sizeof(cmd), "put %s", path);
	CHECK(run(cmd, &o) == 0 && strstr(out, "BOOT.BAS: 3 lines") && strstr(out, "read back"),
	      "put:\n%s", out);
	o.as = "prog.bas";
	CHECK(run(cmd, &o) == 0 && strstr(out, "prog.bas: 3 lines"), "put --as:\n%s", out);
	o.as = NULL;
	CHECK(run("ls", &o) == 0 && strstr(out, "BOOT.BAS\nPROG.BAS\n"), "ls:\n%s", out);
	o.outfile = rd;
	CHECK(run("get PROG.BAS", &o) == 0 && read_file(rd) &&
	      !strcmp(read_file(rd), "10 PRINT \"hello\"\n20 LET A = A + 1\n30 GOTO 10\n"),
	      "get -o:\n%s", out);
	o.outfile = NULL;
	CHECK(run("get BOOT.BAS", &o) == 0 && !strcmp(out, "10 PRINT \"hello\"\n20 LET A = A + 1\n"
	      "30 GOTO 10\n"), "get:\n%s", out);
	snprintf(cmd, sizeof(cmd), "verify %s", path);
	CHECK(run(cmd, &o) == 0 && strstr(out, "verified"), "verify:\n%s", out);
	CHECK(run("rm PROG.BAS", &o) == 0 && run("ls", &o) == 0 && !strstr(out, "PROG"), "rm:\n%s", out);

	/* get while a program runs: refused, with the way out */
	lock(); bs.running = 1; bs.chatty = 1; unlock();
	CHECK(run("get BOOT.BAS", &o) == 1, "get refused while a program runs");
	CHECK(run("halt", &o) == 0, "halt");
	usleep(5000);
	lock(); bs.chatty = 0; unlock();
	CHECK(run("get BOOT.BAS", &o) == 0 && strstr(out, "GOTO 10"), "get after halt:\n%s", out);

	/* registers, control, the address */
	CHECK(run("reg 3 42", &o) == 0 && run("reg 3", &o) == 0 && !strcmp(out, "42\n"), "reg:\n%s", out);
	CHECK(run("run", &o) == 0, "run");
	usleep(5000);
	lock(); CHECK(bs.running, "running"); unlock();
	CHECK(run("halt", &o) == 0, "halt");
	usleep(5000);
	lock(); CHECK(!bs.running, "halted"); unlock();
	CHECK(run("identify", &o) == 1, "identify refused (CAPS)");
	CHECK(run("label X", &o) == 1, "label refused (CAPS)");
	CHECK(run("addr 0x0C 0x21", &o) == 0 && strstr(out, "0x0C -> 0x21"), "addr:\n%s", out);
	lock(); CHECK(sechs.addr == 0x21 && bs.stored_addr == 0x21, "moved"); unlock();
	CHECK(run("ls", &o) == 0 && strstr(out, "BOOT.BAS"), "found at the new address");
	CHECK(run("addr 0x0C", &o) == 0, "addr back");
	lock(); CHECK(sechs.addr == 0x0C, "back at 0x0C"); unlock();

	/* send: lines typed, output shown, the last command decides (lines
	 * with output need immediate mode: a later BASIC) */
	lock(); bs.immediate = 1; unlock();
	snprintf(path, sizeof(path), "%s/cmds.txt", dir);
	write_file(path, "PRINT 1+2\nPRINT 40+2\n");
	snprintf(cmd, sizeof(cmd), "send %s", path);
	CHECK(run(cmd, &o) == 0 && strstr(out, "PRINT 1+2\n 3\n") && strstr(out, " 42\n"),
	      "send:\n%s", out);
	write_file(path, "PRINT 1+2\nFROB\n");
	CHECK(run(cmd, &o) == 1, "send, the last failing");
	lock(); bs.immediate = 0; unlock();

	/* backup, and restore onto a new module */
	snprintf(path, sizeof(path), "%s/data.dat", dir);
	lock();
	bs.file[bs.nfile].data = strdup("1,2,3\n");
	bs.file[bs.nfile].len = 6;
	strcpy(bs.file[bs.nfile++].name, "LOG.DAT");
	unlock();
	char bdir[400];
	snprintf(bdir, sizeof(bdir), "%s/backup", dir);
	snprintf(cmd, sizeof(cmd), "backup %s", bdir);
	CHECK(run(cmd, &o) == 0 && strstr(out, "2 files"), "backup:\n%s", out);
	snprintf(path, sizeof(path), "%s/LOG.DAT", bdir);
	CHECK(read_file(path) && !strcmp(read_file(path), "1,2,3\n"), "data file saved");
	snprintf(path, sizeof(path), "%s/SECHS-INFO.txt", bdir);
	CHECK(read_file(path) && strstr(read_file(path), "mod=SIM") &&
	      strstr(read_file(path), "reg=0,0,0,42,"), "info saved:\n%s", read_file(path));
	lock(); bs_fresh(); unlock();
	snprintf(cmd, sizeof(cmd), "restore %s", bdir);
	CHECK(run(cmd, &o) == 0 && strstr(out, "restored 1 programs") && strstr(out, "LOG.DAT") &&
	      strstr(out, "skipped"), "restore:\n%s", out);
	lock();
	int f = bs_find("BOOT.BAS");
	CHECK(f >= 0 && strstr(bs.file[f].data, "GOTO 10") && bs_find("LOG.DAT") < 0, "restored");
	unlock();
	o.yes = 0;
	CHECK(run(cmd, &o) == 1, "restore without -y and no terminal: not done");
	o.yes = 1;

	/* put into every module (one here), JSON */
	snprintf(path, sizeof(path), "%s/prog.bas", dir);
	o.all = 1;
	o.json = 1;
	snprintf(cmd, sizeof(cmd), "put %s", path);
	CHECK(run(cmd, &o) == 0 && strstr(out, "{\"addr\":12,\"result\":\"ok\",\"name\":\"BOOT.BAS\","
	      "\"lines\":3"), "put --all --json:\n%s", out);

	/* the factory loop: modules in and out; one of them fails */
	opts(&o);
	o.factory_loop = 1;
	sig_reads = 0;
	stop_after = 6 * 3 + 2;
	bs_on_probe = probe_script;
	lock(); bs.present = 0; unlock();
	CHECK(run(cmd, &o) == 0 && strstr(out, "#1 PASS: 3 lines") && strstr(out, "#3 PASS") &&
	      strstr(out, " passed, 0 failed") && strstr(out, "remove the module"),
	      "factory loop:\n%s", out);
	bs_on_probe = NULL;
	lock(); bs.present = 1; unlock();

	snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
	if (system(cmd)) { }
}

int main(void)
{
	struct mp_transport t = { t_set, t_get, t_sleep, t_now, NULL };
	mp_client_init(&cl, &t);
	sechsi2c_init(&i2c, &cl, 10);
	sf_bus_init(&sb, &i2c);
	bs_run();

	core_cases();
	cli_cases();

	bs_end();
	if (failures) {
		printf("sechsfile_test: %d of %d checks failed\n", failures, checks);
		return 1;
	}
	printf("sechsfile_test: %d checks passed (console, ls, get, put, verify, rm, backup, "
	       "restore, control, addresses, registers, factory loop)\n", checks);
	return 0;
}
