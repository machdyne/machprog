/*
 * machprog: the Sechs commands (docs/sechs.md): the bus (scan, info,
 * control, addresses, registers), the BASIC check, the I2C console, and
 * files (ls, get, put, verify, rm, backup, restore) through core/sechs on
 * the Sechs master of machdyne/sechs (ext/sechs).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <poll.h>
#include <sys/stat.h>

#include "mpproto.h"
#include "mpclient.h"
#include "swiocmd.h"
#include "sxcheck.h"
#include "sechscmd.h"
#include "sechsi2c.h"
#include "sfiles.h"
#include "flash.h"

#define SCRATCH (64 * 1024)         /* the longest file or listing handled */
#define BAS_MAX (32 * 1024)         /* the longest program source */

static const struct sechs_opts *O;
static struct mp_i2c i2c;
static struct sf_bus sb;
static const sm_bus *B;
static const struct sf_timing *T;

static void fail_xfer(const char *what, int r)
{
	fprintf(stderr, "machprog: sechs %s: %s\n", what,
	        r <= -10 ? sx_i2c_result(-10 - r) : sx_i2c_result(r));
	exit(1);
}

/* stops with a message for an sf_* error */
static int sf_fail(const char *what, int e, const struct sf_put_result *r, const char *msg)
{
	fprintf(stderr, "machprog: sechs %s: %s", what, sf_strerror(e));
	if (e == SF_E_SOURCE && r) {
		if (r->bad_line) fprintf(stderr, ": line %d", r->bad_line);
		if (r->why) fprintf(stderr, ": %s", r->why);
	} else if (e == SF_E_MODULE || e == SF_E_VERIFY) {
		if (r && r->bad_line) fprintf(stderr, ": line %d", r->bad_line);
		const char *m = r ? r->msg : msg;
		if (m && m[0]) fprintf(stderr, ": \"%s\"", m);
	} else if (e == SF_E_BUS && sb.last) {
		fprintf(stderr, " (%s)", sx_i2c_result(sb.last));
	}
	fprintf(stderr, "\n");
	return 1;
}

static void sleep_ms(unsigned ms)
{
	struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
	nanosleep(&ts, NULL);
}

static void print_info(const struct sx_info *i)
{
	char b[160];
	printf("module:      Sechs %u.%u at 0x%02X\n", i->ver >> 4, i->ver & 15, i->addr);
	printf("status:      %s\n", sx_status_text(i->status, b, sizeof(b)));
	printf("ok:          %02x (alive %s, no fault %s, not degraded %s)\n", i->ok,
	       i->ok & 1 ? "yes" : "NO", i->ok & 2 ? "yes" : "NO", i->ok & 4 ? "yes" : "NO");
	if (i->fault) printf("fault:       %u: %s\n", i->fault, sx_fault_text(i->fault));
	printf("caps:        %02x%s%s\n", i->caps,
	       i->caps & SX_CAP_I2C_CON ? " (I2C console)" : "",
	       i->caps & SX_CAP_PROGRAM ? " (programming mode)" : "");
	const char *p = i->text;
	while (*p) {
		const char *e = strchr(p, '\n');
		int n = e ? (int)(e - p) : (int)strlen(p);
		printf("info:        %.*s\n", n, p);
		if (!e) break;
		p = e + 1;
	}
}

static void check_say(void *ctx, const char *msg)
{
	(void)ctx;
	if (verbose) fprintf(stderr, "  %s\n", msg);
}

/* used by `sechs check` and `flash --check`; module and img may be NULL */
int sechs_check(uint8_t addr, int restart, int console, const char *module,
                const uint8_t *img, uint32_t img_len)
{
	struct sx_check c;
	memset(&c, 0, sizeof(c));
	c.addr = addr;
	c.restart = restart;
	c.console = console;
	c.module = module;
	c.img = img;
	c.img_len = img_len;
	c.wait_ms = 12000;      /* an LS11 in programming mode waits 10 s */
	c.say = check_say;
	if (cl.poll_max_us > 4000) cl.poll_max_us = 4000;

	int r = sx_check_run(&cl, &c);
	if (c.found) {
		char fw[48] = "", mod[24] = "", b[120];
		sx_info_get(c.info.text, "fw", fw, sizeof(fw));
		sx_info_get(c.info.text, "mod", mod, sizeof(mod));
		printf("module:      %s at 0x%02X, answered %.1f s after %s\n",
		       mod[0] ? mod : "?", c.info.addr, c.answered_ms / 1000.0,
		       restart ? "power-on" : "the check began");
		printf("firmware:    %s\n", fw[0] ? fw : "(none named)");
		printf("status:      %s", sx_status_text(c.info.status, b, sizeof(b)));
		if (c.info.fault) printf("; fault %u: %s", c.info.fault, sx_fault_text(c.info.fault));
		printf("\n");
		if (img && r != SX_NOT_BASIC && r != SX_WRONG_MODULE)
			printf("image:       %s\n", r == SX_OTHER_IMAGE ? "its INFO is NOT in the image"
			                                                : "its INFO is the image's");
		if (c.console_ran) {
			printf("console:     " SF_PROBE " -> %s\n",
			       strstr(c.console_out, "5555") ? "5555" :
			       sf_command_line_answer(c.console_out) ?
			       "SYNTAX ERROR (the command line: BASIC 1 has no immediate mode)" :
			       "(not the command line's answer)");
			if (verbose || r == SX_CONSOLE_BAD) printf("%s\n", c.console_out);
		} else if (r == SX_GOOD || r == SX_CONSOLE_BAD) {
			printf("console:     not tested (%s)\n",
			       !console ? "--no-console" :
			       !(c.info.caps & SX_CAP_I2C_CON) ? "no I2C console" :
			       "a program is running");
		}
	}
	if (r == SX_GOOD) {
		printf("result:      %s\n", sx_check_message(r));
		return 0;
	}
	fprintf(stderr, "machprog: sechs check: %s\n", sx_check_message(r));
	if (r == SX_NONE)
		fprintf(stderr, "  (an LS10A or LS11A with BASIC answers at 0x0C within about a "
		        "second of power-on)\n");
	return 1;
}

static int read_image(const char *path, uint8_t *buf, uint32_t *len)
{
	FILE *f = fopen(path, "rb");
	if (!f) { perror(path); return -1; }
	*len = (uint32_t)fread(buf, 1, FL_IMAGE_MAX, f);
	fclose(f);
	return 0;
}

static int do_scan(void)
{
	uint8_t found[112];
	int n = sx_scan(&cl, found, 112);
	if (n < 0) fail_xfer("scan", n);
	if (!n) printf("nothing answers on the Sechs bus\n");
	for (int i = 0; i < n; i++) {
		struct sx_info inf;
		char fw[48] = "", mod[24] = "", label[40] = "";
		if (!sx_read_info(&cl, found[i], &inf)) {
			sx_info_get(inf.text, "fw", fw, sizeof(fw));
			sx_info_get(inf.text, "mod", mod, sizeof(mod));
			sx_info_get(inf.text, "label", label, sizeof(label));
			printf("0x%02X  Sechs %u.%u  %s  %s%s%s\n", found[i], inf.ver >> 4, inf.ver & 15,
			       mod, fw, label[0] ? "  label " : "", label);
		} else {
			printf("0x%02X  (answers, but is not a Sechs module)\n", found[i]);
		}
	}
	return 0;
}

/* the Sechs modules on the bus: how many (into found), or exits */
static int modules(uint8_t *found, int max)
{
	uint8_t a[112];
	int n = sx_scan(&cl, a, 112), k = 0;
	if (n < 0) fail_xfer("scan", n);
	for (int i = 0; i < n && k < max; i++)
		if (sx_is_module(&cl, a[i])) found[k++] = a[i];
	return k;
}

/* -a ADDR, or the only module on the bus */
static uint8_t pick(const char *what)
{
	if (O->addr) return O->addr;
	uint8_t f[8];
	int n = modules(f, 8);
	if (n == 1) return f[0];
	if (!n) {
		fprintf(stderr, "machprog: sechs %s: no Sechs module answers (a module with BASIC "
		        "answers at 0x0C)\n", what);
		exit(1);
	}
	fprintf(stderr, "machprog: sechs %s: %d modules on the bus: choose one with -a ADDR "
	        "(machprog sechs scan)\n", what, n);
	exit(2);
}

static int do_info(uint8_t addr)
{
	struct sx_info i;
	if (!addr) addr = pick("info");
	int r = sx_read_info(&cl, addr, &i);
	if (r == MP_I2C_NAK_DATA) {
		fprintf(stderr, "machprog: sechs info: 0x%02X is not a Sechs module\n", addr);
		return 1;
	}
	if (r) fail_xfer("info", r);
	print_info(&i);
	return 0;
}

/* ---- control, address, label, registers ---- */

static int do_control(const char *c, uint8_t addr)
{
	static const struct { const char *name; uint8_t cmd, cap; } cmds[] = {
		{ "halt", CMD_HALT, 0 }, { "run", CMD_RUN, 0 }, { "reset", CMD_RESET, 0 },
		{ "hold", CMD_HOLD, 0x40 }, { "identify", CMD_IDENTIFY, CAP_IDENTIFY },
		{ "program", CMD_PROGRAM, CAP_PROGRAM },
	};
	for (unsigned k = 0; k < sizeof(cmds) / sizeof(cmds[0]); k++) {
		if (strcmp(c, cmds[k].name)) continue;
		int caps = sm_reg(B, addr, SR_CAPS);
		if (caps < 0) {
			fprintf(stderr, "machprog: sechs %s: no module answers at 0x%02X\n", c, addr);
			return 1;
		}
		if (cmds[k].cap && !(caps & cmds[k].cap)) {
			fprintf(stderr, "machprog: sechs %s: the module at 0x%02X cannot (CAPS %02x)\n",
			        c, addr, caps);
			return 1;
		}
		if (sm_control(B, addr, cmds[k].cmd)) {
			fprintf(stderr, "machprog: sechs %s: the module did not take it\n", c);
			return 1;
		}
		if (!O->quiet) printf("%s: sent to 0x%02X\n", c, addr);
		return 0;
	}
	return -1;
}

static int num(const char *s, long *v)
{
	char *e;
	*v = strtol(s, &e, 0);
	return *s && !*e;
}

static int do_addr(int argc, char **argv)
{
	long old, nw;
	if (argc == 3) {
		if (!num(argv[1], &old) || !num(argv[2], &nw)) return -1;
	} else if (argc == 2) {
		if (!num(argv[1], &nw)) return -1;
		old = pick("addr");
	} else {
		return -1;
	}
	if (nw < 0x08 || nw > 0x77 || old < 0x08 || old > 0x77) {
		fprintf(stderr, "machprog: sechs addr: addresses are 0x08-0x77\n");
		return 2;
	}
	if (i2c.xfer(i2c.ctx, (uint8_t)nw, NULL, 0, NULL, 0) == MP_I2C_R_OK) {
		fprintf(stderr, "machprog: sechs addr: something already answers at 0x%02lX\n", nw);
		return 1;
	}
	int r = sm_set_address(B, (uint8_t)old, (uint8_t)nw);
	if (r) {
		fprintf(stderr, "machprog: sechs addr: the module at 0x%02lX %s\n", old,
		        r == -2 ? "did not move (is it there?)" : "cannot take that address");
		return 1;
	}
	printf("moved: 0x%02lX -> 0x%02lX (stored on the module)\n", old, nw);
	return 0;
}

#define SR_LABEL 0x1C
#define CAP_LABEL 0x08

static int do_label(int argc, char **argv)
{
	if (argc < 2) return -1;
	uint8_t addr = pick("label");
	char text[64] = "";
	for (int i = 1; i < argc; i++) {
		if (i > 1) strncat(text, " ", sizeof(text) - strlen(text) - 1);
		strncat(text, argv[i], sizeof(text) - strlen(text) - 1);
	}
	int n = (int)strlen(text);
	if (n > 32) {
		fprintf(stderr, "machprog: sechs label: at most 32 characters\n");
		return 2;
	}
	int caps = sm_reg(B, addr, SR_CAPS);
	if (caps < 0 || !(caps & CAP_LABEL)) {
		fprintf(stderr, "machprog: sechs label: the module at 0x%02X has no writable "
		        "label (CAPS bit 3)\n", addr);
		return 1;
	}
	if (sm_reg_write(B, addr, SR_LABEL, (const uint8_t *)text, n)) {
		fprintf(stderr, "machprog: sechs label: not taken\n");
		return 1;
	}
	struct sx_info i;
	char got[40] = "";
	sleep_ms(100);
	if (!sx_read_info(&cl, addr, &i)) sx_info_get(i.text, "label", got, sizeof(got));
	if (strcmp(got, text)) {
		fprintf(stderr, "machprog: sechs label: INFO says label=%s\n", got);
		return 1;
	}
	printf("label: %s\n", got);
	return 0;
}

static int do_reg(int argc, char **argv)
{
	long n, v;
	if (argc < 2 || !num(argv[1], &n) || n < 0 || n > 15) return -1;
	uint8_t addr = pick("reg");
	if (argc > 2) {
		if (!num(argv[2], &v) || v < 0 || v > 255) return -1;
		uint8_t b = (uint8_t)v;
		if (sm_reg_write(B, addr, (uint8_t)(SR_REG + n), &b, 1)) {
			fprintf(stderr, "machprog: sechs reg: not taken\n");
			return 1;
		}
		return 0;
	}
	int r = sm_reg(B, addr, (uint8_t)(SR_REG + n));
	if (r < 0) {
		fprintf(stderr, "machprog: sechs reg: no answer\n");
		return 1;
	}
	printf("%d\n", r);
	return 0;
}

/* ---- the console ---- */

static void tee_stdout(void *ctx, char c)
{
	(void)ctx;
	putchar(c);
	if (c == '\n') fflush(stdout);
}

static volatile sig_atomic_t brk_count;
static void on_brk(int sig)
{
	(void)sig;
	if (++brk_count >= 2) signal(SIGINT, SIG_DFL);     /* a third Ctrl-C ends machprog */
}

/* the console: nothing here waits for the module for long, so Ctrl-C
 * always works, even while a program prints faster than the bus carries */
static int do_console(void)
{
	uint8_t addr = pick("console");
	int caps = sm_reg(B, addr, SR_CAPS);
	if (caps < 0) {
		fprintf(stderr, "machprog: sechs console: no module answers at 0x%02X\n", addr);
		return 1;
	}
	if (!(caps & CAP_I2C_CON)) {
		fprintf(stderr, "machprog: sechs console: the module has no I2C console\n");
		return 1;
	}
	fprintf(stderr, "console of 0x%02X: type lines; Ctrl-C stops the module's program "
	        "(twice: leave); Ctrl-D leaves\n", addr);
	sb.tee = tee_stdout;
	brk_count = 0;
	signal(SIGINT, on_brk);
	char line[260];
	int n = 0, pend = 0, pos = 0, sent_brk = 0, eof = 0, r = 0;
	uint32_t quiet_since = 0, eof_at = 0;
	for (;;) {
		if (brk_count >= 2) break;
		if (brk_count > sent_brk) {
			const uint8_t c = 0x03;
			sm_reg_write(B, addr, SR_CDATA, &c, 1);
			sent_brk = brk_count;
			fprintf(stderr, "\n(break sent: Ctrl-C again to leave)\n");
		}
		int d = sf_drain(&sb, addr, 128);
		if (d < 0) {
			fprintf(stderr, "\nmachprog: sechs console: the module stopped answering\n");
			r = 1;
			break;
		}
		if (pend) {                         /* a line still being typed */
			int k = sf_type_some(&sb, addr, line + pos, pend);
			if (k < 0) {
				r = 1;
				break;
			}
			pos += k;
			pend -= k;
		}
		uint32_t tn = i2c.now_ms(i2c.ctx);
		if (d > 0 || pend) quiet_since = tn;
		if (eof) {
			/* the last answer, until quiet (or 3 s of a program printing) */
			if ((!pend && tn - quiet_since > 300) || tn - eof_at > 3000) break;
			i2c.idle(i2c.ctx);
			continue;
		}
		if (pend) {
			i2c.idle(i2c.ctx);
			continue;
		}
		struct pollfd p = { 0, POLLIN, 0 };
		int k = poll(&p, 1, d > 0 ? 0 : 20);
		if (k < 0 && errno == EINTR) continue;
		if (k <= 0) continue;
		char c;
		if (read(0, &c, 1) <= 0) {          /* Ctrl-D, end of input */
			eof = 1;
			quiet_since = eof_at = tn;
			continue;
		}
		if (c == '\r') continue;
		if (c != '\n') {
			if (n < (int)sizeof(line) - 2) line[n++] = c;
			continue;
		}
		line[n++] = '\r';
		pend = n;
		pos = 0;
		n = 0;
		brk_count = sent_brk = 0;
		signal(SIGINT, on_brk);
	}
	sb.tee = NULL;
	signal(SIGINT, SIG_DFL);
	fprintf(stderr, "\n");
	return r;
}

static char *read_text(const char *path, int max, int *len)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		perror(path);
		exit(1);
	}
	char *d = malloc((size_t)max + 1);
	*len = (int)fread(d, 1, (size_t)max + 1, f);
	fclose(f);
	if (*len > max) {
		fprintf(stderr, "machprog: %s: too long (at most %d bytes)\n", path, max);
		exit(1);
	}
	d[*len] = 0;
	return d;
}

/* every line of FILE typed at the console, its output shown; the module's
 * OK for the last command decides */
static int do_send(int argc, char **argv)
{
	if (argc < 2) return -1;
	uint8_t addr = pick("send");
	int len;
	char *src = read_text(argv[1], BAS_MAX, &len), out[512];
	int e = sf_ready(&sb, addr, 0, NULL, T);
	if (e) {
		free(src);
		return sf_fail("send", e, NULL, NULL);
	}
	sb.tee = tee_stdout;
	int r = 1, p = 0, failed = 0;
	while (p < len) {
		int e = p;
		while (e < len && src[e] != '\n') e++;
		int n = e - p;
		if (n && src[p + n - 1] == '\r') n--;
		char line[256];
		if (n > (int)sizeof(line) - 1) n = sizeof(line) - 1;
		memcpy(line, src + p, (size_t)n);
		line[n] = 0;
		p = e + 1;
		r = sf_command_ex(&sb, addr, line, out, sizeof(out), T->cmd_quiet_ms, SF_CMD_LOOSE, T);
		if (r < 0 && r != SF_E_FULL) {
			sb.tee = NULL;
			free(src);
			return sf_fail("send", r, NULL, NULL);
		}
		if (r != 1) failed++;
	}
	sb.tee = NULL;
	fflush(stdout);
	free(src);
	if (failed) {
		fprintf(stderr, "machprog: sechs send: %d line%s failed\n", failed, failed > 1 ? "s" : "");
		return 1;
	}
	return 0;
}

/* ---- files ---- */

static void print_name(void *ctx, const char *name)
{
	(void)ctx;
	printf("%s\n", name);
}

/* the console takes commands (no program running, none waiting at INPUT) */
static int ready(const char *what, uint8_t addr)
{
	int e = sf_ready(&sb, addr, 0, NULL, T);
	if (e) sf_fail(what, e, NULL, NULL);
	return e;
}

static int do_ls(void)
{
	uint8_t addr = pick("ls");
	if (ready("ls", addr)) return 1;
	char *buf = malloc(SCRATCH);
	int n = sf_dir(&sb, addr, print_name, NULL, buf, SCRATCH, T);
	if (n < 0) return sf_fail("ls", n, NULL, buf);
	if (!n && !O->quiet) fprintf(stderr, "(no files)\n");
	free(buf);
	return 0;
}

static int do_get(int argc, char **argv)
{
	if (argc < 2) return -1;
	uint8_t addr = pick("get");
	if (ready("get", addr)) return 1;
	char *buf = malloc(SCRATCH);
	int n = sf_get(&sb, addr, argv[1], buf, SCRATCH, T);
	if (n < 0) return sf_fail("get", n, NULL, buf);
	if (O->outfile) {
		FILE *f = fopen(O->outfile, "wb");
		if (!f || fwrite(buf, 1, (size_t)n, f) != (size_t)n || fclose(f)) {
			perror(O->outfile);
			return 1;
		}
		if (!O->quiet) printf("%s: %d bytes into %s\n", argv[1], n, O->outfile);
	} else {
		fwrite(buf, 1, (size_t)n, stdout);
	}
	free(buf);
	return 0;
}

static int do_rm(int argc, char **argv)
{
	if (argc < 2) return -1;
	uint8_t addr = pick("rm");
	if (ready("rm", addr)) return 1;
	char msg[160];
	int e = sf_del(&sb, addr, argv[1], msg, sizeof(msg), T);
	if (e) return sf_fail("rm", e, NULL, msg);
	if (!O->quiet) printf("deleted: %s\n", argv[1]);
	return 0;
}

static const char *target_name(void)
{
	return O->as ? O->as : "BOOT.BAS";
}

/* put one program into one module; 0 or the sf_* error, and r */
static int put_one(uint8_t addr, const char *src, int len, const char *name,
                   struct sf_put_result *r, char *scratch)
{
	struct sx_info inf;
	char lang[16] = "";
	r->msg[0] = 0;
	r->bad_line = 0;
	r->why = NULL;
	if (!sx_read_info(&cl, addr, &inf)) sx_info_get(inf.text, "lang", lang, sizeof(lang));
	if (!(inf.caps & CAP_FILES) || strcmp(lang, "basic")) {
		snprintf(r->msg, sizeof(r->msg), "not a BASIC module with files (CAPS %02x, lang=%s)",
		         inf.caps, lang);
		return SF_E_MODULE;
	}
	unsigned flags = O->no_verify ? SF_PUT_NO_VERIFY : 0;
	int e = sf_put(&sb, addr, name, src, len, flags, scratch, SCRATCH, r, T);
	if (!e && O->run && sm_control(B, addr, CMD_RUN)) e = SF_E_BUS;
	return e;
}

static int do_put(int argc, char **argv)
{
	if (argc < 2) return -1;
	int len;
	char *src = read_text(argv[1], BAS_MAX, &len), *scratch = malloc(SCRATCH);
	const char *name = target_name();
	struct sf_put_result r;
	if (!sf_name_ok(name)) return sf_fail("put", SF_E_NAME, NULL, NULL);
	int e = sf_check_source(src, len, &r);
	if (e) return sf_fail("put", e, &r, NULL);

	uint8_t list[112];
	int n = 1;
	if (O->all) {
		n = modules(list, 112);
		if (!n) {
			fprintf(stderr, "machprog: sechs put: no Sechs module answers\n");
			return 1;
		}
	} else {
		list[0] = pick("put");
	}
	int failed = 0;
	for (int i = 0; i < n; i++) {
		struct timespec a, b;
		clock_gettime(CLOCK_MONOTONIC, &a);
		e = put_one(list[i], src, len, name, &r, scratch);
		clock_gettime(CLOCK_MONOTONIC, &b);
		double t = (double)(b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) / 1e9;
		if (e) {
			char what[32];
			snprintf(what, sizeof(what), "put 0x%02X", list[i]);
			sf_fail(what, e, &r, NULL);
			failed++;
			continue;
		}
		if (O->json)
			printf("{\"addr\":%u,\"result\":\"ok\",\"name\":\"%s\",\"lines\":%d,\"bytes\":%d,"
			       "\"verified\":%s,\"seconds\":%.1f}\n", list[i], name, r.lines, r.listing_len,
			       O->no_verify ? "false" : "true", t);
		else if (!O->quiet)
			printf("0x%02X: %s: %d lines (%d bytes as listed), %s%s%s in %.1f s\n", list[i],
			       name, r.lines, r.listing_len, O->no_verify ? "not read back" : "read back and "
			       "compared", r.halted ? "; its running program was halted first" : "",
			       O->run ? "; running" : "", t);
	}
	free(src);
	free(scratch);
	return failed ? 1 : 0;
}

static int do_verify(int argc, char **argv)
{
	if (argc < 2) return -1;
	uint8_t addr = pick("verify");
	int len;
	char *src = read_text(argv[1], BAS_MAX, &len), *scratch = malloc(SCRATCH);
	struct sf_put_result r;
	int e = sf_verify(&sb, addr, target_name(), src, len, scratch, SCRATCH, &r, T);
	if (e == SF_E_VERIFY) {
		printf("differs: %s on 0x%02X is not %s%s%s\n", target_name(), addr, argv[1],
		       r.msg[0] ? ": " : "", r.msg);
		return 1;
	}
	if (e) return sf_fail("verify", e, &r, NULL);
	printf("verified: %s on 0x%02X holds %s (%d lines)\n", target_name(), addr, argv[1], r.lines);
	return 0;
}

/* ---- backup and restore ---- */

#define INFO_FILE "SECHS-INFO.txt"      /* not an 8.3 name: never a module's file */

struct names {
	char name[256][13];
	int n, lost;
};

static void add_name(void *ctx, const char *name)
{
	struct names *l = ctx;
	if (l->n < 256 && strlen(name) < 13) strcpy(l->name[l->n++], name);
	else l->lost++;
}

static int do_backup(int argc, char **argv)
{
	if (argc < 2) return -1;
	uint8_t addr = pick("backup");
	if (ready("backup", addr)) return 1;
	const char *dir = argv[1];
	if (mkdir(dir, 0777) && errno != EEXIST) {
		perror(dir);
		return 1;
	}
	char path[512], *buf = malloc(SCRATCH);
	struct sx_info inf;
	int k = sx_read_info(&cl, addr, &inf);
	if (k) fail_xfer("backup", k);
	snprintf(path, sizeof(path), "%s/%s", dir, INFO_FILE);
	FILE *f = fopen(path, "w");
	if (!f) {
		perror(path);
		return 1;
	}
	fprintf(f, "address=0x%02X\nversion=%u.%u\ncaps=0x%02X\n%s", addr, inf.ver >> 4,
	        inf.ver & 15, inf.caps, inf.text);
	fprintf(f, "reg=");
	for (int i = 0; i < 16; i++) fprintf(f, "%s%d", i ? "," : "", sm_reg(B, addr, SR_REG + i));
	fprintf(f, "\n");
	fclose(f);

	static struct names l;
	l.n = l.lost = 0;
	int n = sf_dir(&sb, addr, add_name, &l, buf, SCRATCH, T);
	if (n < 0) return sf_fail("backup", n, NULL, buf);
	if (l.lost) {
		fprintf(stderr, "machprog: sechs backup: %d names in DIR not understood\n", l.lost);
		return 1;
	}
	int bytes = 0;
	for (int i = 0; i < l.n; i++) {
		int len = sf_get(&sb, addr, l.name[i], buf, SCRATCH, T);
		if (len < 0) return sf_fail("backup", len, NULL, buf);
		snprintf(path, sizeof(path), "%s/%s", dir, l.name[i]);
		f = fopen(path, "wb");
		if (!f || fwrite(buf, 1, (size_t)len, f) != (size_t)len || fclose(f)) {
			perror(path);
			return 1;
		}
		bytes += len;
		if (!O->quiet) printf("  %-12s %6d bytes\n", l.name[i], len);
	}
	printf("backup of 0x%02X: %d files, %d bytes, and %s, in %s\n", addr, l.n, bytes,
	       INFO_FILE, dir);
	free(buf);
	return 0;
}

static int is_bas(const char *name)
{
	size_t n = strlen(name);
	return n > 4 && !strcasecmp(name + n - 4, ".BAS");
}

static int do_restore(int argc, char **argv)
{
	if (argc < 2) return -1;
	uint8_t addr = pick("restore");
	const char *dir = argv[1];
	DIR *d = opendir(dir);
	if (!d) {
		perror(dir);
		return 1;
	}
	static struct names l, skip;
	l.n = l.lost = skip.n = skip.lost = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.' || !strcmp(de->d_name, INFO_FILE)) continue;
		if (sf_name_ok(de->d_name) && is_bas(de->d_name)) add_name(&l, de->d_name);
		else add_name(&skip, de->d_name);
	}
	closedir(d);
	if (!l.n) {
		fprintf(stderr, "machprog: sechs restore: no programs (*.BAS) in %s\n", dir);
		return 1;
	}
	char q[160];
	snprintf(q, sizeof(q), "restore %d programs to 0x%02X (files of the same names are "
	         "replaced)?", l.n, addr);
	if (!O->yes) {
		if (!isatty(0)) {
			fprintf(stderr, "machprog: %s: not asked (no terminal): use -y\n", q);
			return 1;
		}
		fprintf(stderr, "%s [y/N] ", q);
		char a[8];
		if (!fgets(a, sizeof(a), stdin) || (a[0] != 'y' && a[0] != 'Y')) return 1;
	}
	char *scratch = malloc(SCRATCH), path[512];
	for (int i = 0; i < l.n; i++) {
		int len;
		snprintf(path, sizeof(path), "%s/%s", dir, l.name[i]);
		char *src = read_text(path, BAS_MAX, &len), name[13];
		for (int k = 0; k < 13; k++)
			name[k] = (char)(l.name[i][k] >= 'a' && l.name[i][k] <= 'z' ? l.name[i][k] - 32
			                                                            : l.name[i][k]);
		struct sf_put_result r;
		int e = sf_put(&sb, addr, name, src, len, 0, scratch, SCRATCH, &r, T);
		free(src);
		if (e) return sf_fail("restore", e, &r, NULL);
		if (!O->quiet) printf("  %-12s %d lines, read back\n", name, r.lines);
	}
	for (int i = 0; i < skip.n; i++)
		printf("  %-12s skipped: only programs (*.BAS) go back through the console\n",
		       skip.name[i]);
	printf("restored %d programs to 0x%02X\n", l.n, addr);
	free(scratch);
	return 0;
}

/* ---- the factory loop: put into module after module ---- */

static volatile sig_atomic_t stop;
static void on_stop(int s) { (void)s; stop = 1; }

static void led(uint8_t mode)
{
	mp_cmd(&cl, MP_CMD_LED, &mode, 1, NULL, 0, NULL, 2000);
}

static int wait_module(uint8_t addr, int want)
{
	int same = 0;
	while (!stop) {
		if ((sm_is_module(B, addr) != 0) == want) {
			if (++same >= 2) return 1;
		} else {
			same = 0;
		}
		sleep_ms(O->poll_ms ? O->poll_ms : 300);
	}
	return 0;
}

static int factory_put(int argc, char **argv)
{
	if (argc < 2) return -1;
	int len;
	char *src = read_text(argv[1], BAS_MAX, &len), *scratch = malloc(SCRATCH);
	const char *name = target_name();
	struct sf_put_result r;
	if (!sf_name_ok(name)) return sf_fail("put", SF_E_NAME, NULL, NULL);
	int e = sf_check_source(src, len, &r);
	if (e) return sf_fail("put", e, &r, NULL);
	uint8_t addr = O->addr ? O->addr : SECHS_DEFAULT_ADDR;
	unsigned pass = 0, failn = 0;
	stop = 0;
	signal(SIGINT, on_stop);
	signal(SIGTERM, on_stop);
	if (!O->json)
		printf("factory loop: %s as %s into each module at 0x%02X; insert a module "
		       "(Ctrl-C to stop)\n", argv[1], name, addr);
	while (!stop) {
		led(MP_LED_AUTO);
		if (!wait_module(addr, 1)) break;
		struct timespec a, b;
		clock_gettime(CLOCK_MONOTONIC, &a);
		e = put_one(addr, src, len, name, &r, scratch);
		clock_gettime(CLOCK_MONOTONIC, &b);
		double t = (double)(b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) / 1e9;
		if (e) failn++; else pass++;
		led(e ? MP_LED_BLINK : MP_LED_ON);
		char why[96] = "";
		if (e) snprintf(why, sizeof(why), "%s%s%s", sf_strerror(e), r.msg[0] ? ": " : "", r.msg);
		for (char *q = why; *q; q++) if (*q == '"' || *q == '\\' || *q < 32) *q = '\'';
		if (O->json) {
			printf("{\"n\":%u,\"result\":\"%s\",\"why\":\"%s\",\"seconds\":%.1f}\n",
			       pass + failn, e ? "fail" : "pass", why, t);
		} else if (e) {
			printf("#%u FAIL: %s (%.1f s)\n", pass + failn, why, t);
		} else {
			printf("#%u PASS: %d lines, %s (%.1f s)\n", pass + failn, r.lines,
			       O->no_verify ? "not read back" : "read back", t);
		}
		fflush(stdout);
		if (!O->json) printf("remove the module\n");
		wait_module(addr, 0);
	}
	signal(SIGINT, SIG_DFL);
	signal(SIGTERM, SIG_DFL);
	led(MP_LED_AUTO);
	if (O->json) printf("{\"total\":%u,\"pass\":%u,\"fail\":%u}\n", pass + failn, pass, failn);
	else printf("\n%u modules: %u passed, %u failed\n", pass + failn, pass, failn);
	free(src);
	free(scratch);
	return failn ? 1 : 0;
}

static void usage_sechs(void)
{
	fprintf(stderr,
	        "usage: machprog sechs scan | info [ADDR] | check [IMAGE] |\n"
	        "       halt|run|reset|hold|identify|program | addr [OLD] NEW | label TEXT |\n"
	        "       reg N [VALUE] | console | send FILE | ls | get NAME [-o FILE] |\n"
	        "       put FILE.bas [--as NAME] [--no-verify] [--run] [--all] [--factory-loop] |\n"
	        "       verify FILE.bas [--as NAME] | rm NAME | backup DIR | restore DIR\n"
	        "  -a ADDR: the module (default: the only one on the bus) (docs/sechs.md)\n");
}

int do_sechs(int argc, char **argv, const struct sechs_opts *o)
{
	O = o;
	sechsi2c_init(&i2c, &cl, 10);
	sf_bus_init(&sb, &i2c);
	B = &sb.sm;
	T = o->timing ? o->timing : &sf_timing_default;
	if (argc < 1) {
		usage_sechs();
		return 2;
	}
	const char *c = argv[0];
	int r;
	if (o->dry_run) {
		fprintf(stderr, "machprog: sechs: --dry-run is for mmod write and erase\n");
		return 2;
	}
	if (!strcmp(c, "scan")) return do_scan();
	if (!strcmp(c, "info")) return do_info(argc > 1 ? (uint8_t)strtoul(argv[1], NULL, 0) : o->addr);
	if (!strcmp(c, "check")) {
		static uint8_t img[FL_IMAGE_MAX];
		uint32_t len = 0;
		const char *module = NULL;
		if (argc > 1) {
			if (read_image(argv[1], img, &len)) return 1;
			int k = flash_image_chip(img, len);
			module = k == 3 ? "LS10A" : k == 5 ? "LS11A" : NULL;
		}
		return sechs_check(o->addr, o->restart, o->console, module, argc > 1 ? img : NULL, len);
	}
	if (!strcmp(c, "put") && o->factory_loop) r = factory_put(argc, argv);
	else if (o->factory_loop) {
		fprintf(stderr, "machprog: --factory-loop: with sechs put\n");
		return 2;
	} else if (!strcmp(c, "addr")) r = do_addr(argc, argv);
	else if (!strcmp(c, "label")) r = do_label(argc, argv);
	else if (!strcmp(c, "reg")) r = do_reg(argc, argv);
	else if (!strcmp(c, "console")) r = do_console();
	else if (!strcmp(c, "send")) r = do_send(argc, argv);
	else if (!strcmp(c, "ls")) r = do_ls();
	else if (!strcmp(c, "get")) r = do_get(argc, argv);
	else if (!strcmp(c, "put")) r = do_put(argc, argv);
	else if (!strcmp(c, "verify")) r = do_verify(argc, argv);
	else if (!strcmp(c, "rm")) r = do_rm(argc, argv);
	else if (!strcmp(c, "backup")) r = do_backup(argc, argv);
	else if (!strcmp(c, "restore")) r = do_restore(argc, argv);
	else if (!strcmp(c, "halt") || !strcmp(c, "run") || !strcmp(c, "reset") ||
	         !strcmp(c, "hold") || !strcmp(c, "identify") || !strcmp(c, "program"))
		r = do_control(c, pick(c));
	else r = -1;
	if (r < 0) {
		usage_sechs();
		return 2;
	}
	return r;
}
