/*
 * core/sechs: Sechs modules' files through the I2C console. See sfiles.h.
 */

#include <stddef.h>
#include "sfiles.h"

const struct sf_timing sf_timing_default = {
	3000,       /* echo */
	80,         /* quiet after a program line */
	300,        /* quiet after a command, as sechsctl */
	600,        /* quiet after SAVE and DEL */
	60000,      /* the longest output (TYPE of a large file on a 10 kHz bus) */
	3000,       /* halt */
};

static int slen(const char *s)
{
	int n = 0;
	while (s[n]) n++;
	return n;
}

static void scpy(char *d, const char *s, int max)
{
	int i = 0;
	while (s[i] && i < max - 1) {
		d[i] = s[i];
		i++;
	}
	d[i] = 0;
}

/* ---- the bus ---- */

static int b_write(void *ctx, uint8_t addr, const uint8_t *d, int n)
{
	struct sf_bus *s = ctx;
	int r = s->i2c->xfer(s->i2c->ctx, addr, d, (uint32_t)n, NULL, 0);
	if (r) s->last = r;
	return r ? -1 : 0;
}

static int b_read(void *ctx, uint8_t addr, uint8_t reg, uint8_t *d, int n)
{
	struct sf_bus *s = ctx;
	int r = s->i2c->xfer(s->i2c->ctx, addr, &reg, 1, d, (uint32_t)n);
	if (r) s->last = r;
	return r ? -1 : 0;
}

static void b_idle(void *ctx)
{
	struct sf_bus *s = ctx;
	if (s->i2c->idle) s->i2c->idle(s->i2c->ctx);
}

static long b_ms(void *ctx)
{
	struct sf_bus *s = ctx;
	return s->i2c->now_ms ? (long)s->i2c->now_ms(s->i2c->ctx) : 0;
}

static void b_out(void *ctx, char c)
{
	struct sf_bus *s = ctx;
	if (s->tee) s->tee(s->tee_ctx, c);
	if (!s->cap) return;
	if (s->cap_len < s->cap_max - 1) s->cap[s->cap_len++] = c;
	else s->cap_lost++;
}

void sf_bus_init(struct sf_bus *s, const struct mp_i2c *i2c)
{
	s->i2c = i2c;
	s->sm.write = b_write;
	s->sm.read = b_read;
	s->sm.idle = b_idle;
	s->sm.ms = b_ms;
	s->sm.out = b_out;
	s->sm.ctx = s;
	s->last = 0;
	s->cap = NULL;
	s->cap_max = s->cap_len = s->cap_lost = 0;
	s->tee = NULL;
	s->tee_ctx = NULL;
}

static uint32_t now(struct sf_bus *s)
{
	return (uint32_t)b_ms(s);
}

/* ---- the console ---- */

/* Console output, at most max bytes (CIN/COUT/CDATA, as sm_drain, but
 * bounded: sm_drain reads while there is output, which is for ever when
 * a program prints faster than the bus carries it). The bytes read, or
 * SF_E_BUS. */
static int drain(struct sf_bus *s, uint8_t addr, int max)
{
	int total = 0;
	while (total < max) {
		int n = sm_reg(&s->sm, addr, SR_COUT);
		if (n < 0) return SF_E_BUS;
		if (!n) break;
		uint8_t d[64];
		if (n > 64) n = 64;
		if (s->sm.read(s->sm.ctx, addr, SR_CDATA, d, n)) return SF_E_BUS;
		for (int i = 0; i < n; i++) if (d[i] != '\r') b_out(s, (char)d[i]);
		total += n;
	}
	return total;
}

int sf_drain(struct sf_bus *s, uint8_t addr, int max)
{
	return drain(s, addr, max);
}

int sf_type_some(struct sf_bus *s, uint8_t addr, const char *p, int len)
{
	int room = sm_reg(&s->sm, addr, SR_CIN);
	if (room < 0) return SF_E_BUS;
	int n = room < len ? room : len;
	if (n > 32) n = 32;
	if (n && sm_reg_write(&s->sm, addr, SR_CDATA, (const uint8_t *)p, n)) return SF_E_BUS;
	return n;
}

/* sm_type with a time limit: text into the console as fast as the module
 * takes it (CIN). sechsm's sm_type waits for room for ever; a module
 * whose program runs takes nothing, so this gives up after limit_ms
 * without room. 0, or SF_E_*. */
static int type(struct sf_bus *s, uint8_t addr, const char *p, int len, uint32_t limit_ms)
{
	uint32_t since = now(s);
	while (len > 0) {
		int n = sf_type_some(s, addr, p, len);
		if (n < 0) return n;
		if (n) {
			p += n;
			len -= n;
			since = now(s);
		} else if (now(s) - since > limit_ms) {
			return SF_E_TIMEOUT;
		}
		b_idle(s);
		if (drain(s, addr, 256) < 0) return SF_E_BUS;
	}
	return 0;
}

/* A line of spaces: Machdyne BASIC ignores it (an empty command leaves OK
 * bit 4 as it was) and echoes it only once the command before it has
 * finished, so its echo marks the end of that command's output. */
static const char sync_line[] = "   \r";
#define SYNC_ECHO "   \n"

/* wait for text to end the capture, then quiet for quiet_ms; 1 if so, 0
 * at timeout_ms, or SF_E_* */
static int wait_for(struct sf_bus *s, uint8_t addr, const char *text, int from,
                    uint32_t quiet_ms, uint32_t timeout_ms, uint32_t max_ms)
{
	const int n = slen(text);
	uint32_t t0 = now(s), last = t0;
	int seen = 0;
	for (;;) {
		int d = drain(s, addr, 512);
		if (d < 0) return d;
		uint32_t tn = now(s);
		if (d > 0) {
			last = tn;
			seen = 0;
		}
		if (!seen && s->cap_len - from >= n) {
			int k = 0;
			while (k < n && s->cap[s->cap_len - n + k] == text[k]) k++;
			seen = k == n;
		}
		if (seen && tn - last >= quiet_ms) return 1;
		if (!seen && tn - last > timeout_ms) return 0;
		if (tn - t0 > max_ms) return 0;
		b_idle(s);
	}
}

int sf_command(struct sf_bus *s, uint8_t addr, const char *line, char *out, int outmax,
               uint32_t quiet_ms, const struct sf_timing *t)
{
	return sf_command_ex(s, addr, line, out, outmax, quiet_ms, 0, t);
}

int sf_command_ex(struct sf_bus *s, uint8_t addr, const char *line, char *out, int outmax,
                  uint32_t quiet_ms, unsigned flags, const struct sf_timing *t)
{
	const int n = slen(line);
	const char cr = '\r';
	if (!t) t = &sf_timing_default;
	if (outmax < 8) return SF_E_FULL;

	/* whatever the module printed before is not this command's answer */
	s->cap = NULL;
	if (drain(s, addr, 4096) < 0) return SF_E_BUS;

	s->cap = out;
	s->cap_max = outmax;
	s->cap_len = s->cap_lost = 0;
	int e = type(s, addr, line, n, t->echo_ms);
	if (!e) e = type(s, addr, &cr, 1, t->echo_ms);
	if (e) {
		s->cap = NULL;
		return e;
	}

	/* 1. the echo: the line, then a newline. Machdyne BASIC always echoes;
	 * no echo means the console is not taking commands (a program runs) */
	uint32_t t0 = now(s), last = t0;
	int echo = 0;
	while (!echo && !(flags & SF_CMD_LOOSE)) {     /* (SF_CMD_NO_SYNC: required too) */
		int d = drain(s, addr, 512);
		if (d < 0) {
			s->cap = NULL;
			return SF_E_BUS;
		}
		if (s->cap_len > n) {
			int k = 0;
			while (k < n && out[k] == line[k]) k++;
			if (k != n || out[n] != '\n') {
				s->cap = NULL;
				return SF_E_ECHO;       /* something else answered */
			}
			echo = 1;
		} else if (now(s) - t0 > t->echo_ms) {
			s->cap = NULL;
			return SF_E_TIMEOUT;
		} else {
			b_idle(s);
		}
	}

	/* 2. the answer, until quiet */
	if (echo) last = now(s);
	for (;;) {
		int d = drain(s, addr, 512);
		if (d < 0) {
			s->cap = NULL;
			return SF_E_BUS;
		}
		uint32_t tn = now(s);
		if (d > 0) last = tn;
		if (tn - last >= quiet_ms) break;
		if (tn - t0 > t->max_ms) {
			s->cap = NULL;
			return SF_E_TIMEOUT;
		}
		b_idle(s);
	}

	if (flags & (SF_CMD_LOOSE | SF_CMD_NO_SYNC)) {
		/* as sechsctl: whatever came, with the echo if it is there; no
		 * echo (the console did not take the line) counts as failed */
		s->cap = NULL;
		if (s->cap_lost) return SF_E_FULL;
		int len = s->cap_len, k = 0, seen = 0;
		while (k < n && k < len && out[k] == line[k]) k++;
		if (k == n && len > n && out[n] == '\n') {
			for (int i = n + 1; i < len; i++) out[i - n - 1] = out[i];
			len -= n + 1;
			seen = 1;
		}
		out[len] = 0;
		if (!seen) return 0;
		int ok = sm_last_ok(&s->sm, addr);
		return ok < 0 ? SF_E_BUS : ok;
	}

	/* 3. the end, for certain: the echo of a line of spaces comes only
	 * after the command has finished, and OK bit 4 is then its verdict */
	int from = s->cap_len;
	e = type(s, addr, sync_line, (int)sizeof(sync_line) - 1, t->echo_ms);
	if (!e) {
		e = wait_for(s, addr, SYNC_ECHO, from, t->line_quiet_ms, t->echo_ms, t->max_ms);
		e = e < 0 ? e : e ? 0 : SF_E_TIMEOUT;
	}
	s->cap = NULL;
	if (e) return e;
	if (s->cap_lost) return SF_E_FULL;

	int len = s->cap_len - (int)(sizeof(SYNC_ECHO) - 1);
	for (int i = n + 1; i < len; i++) out[i - n - 1] = out[i];
	len -= n + 1;
	out[len] = 0;
	int ok = sm_last_ok(&s->sm, addr);
	return ok < 0 ? SF_E_BUS : ok;
}

/* the first line of a module's answer, for a message */
static void first_line(char *msg, int max, const char *out)
{
	int i = 0;
	while (out[i] == '\n') out++;
	while (out[i] && out[i] != '\n' && i < max - 1) {
		msg[i] = out[i];
		i++;
	}
	msg[i] = 0;
}

int sf_name_ok(const char *name)
{
	int base = 0, ext = -1;
	for (const char *p = name; *p; p++) {
		char c = *p;
		if (c == '.') {
			if (ext >= 0 || !base) return 0;
			ext = 0;
			continue;
		}
		int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
		         (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '~' || c == '!';
		if (!ok) return 0;
		if (ext >= 0) {
			if (++ext > 3) return 0;
		} else if (++base > 8) {
			return 0;
		}
	}
	return base > 0 && ext != 0;
}

/* "CMD NAME", the name in capitals */
static int cmd_name(char *line, const char *cmd, const char *name)
{
	int k = 0;
	if (!sf_name_ok(name)) return SF_E_NAME;
	while (*cmd) line[k++] = *cmd++;
	line[k++] = ' ';
	for (; *name; name++) line[k++] = (*name >= 'a' && *name <= 'z') ? *name - 32 : *name;
	line[k] = 0;
	return 0;
}

int sf_dir(struct sf_bus *s, uint8_t addr, void (*fn)(void *ctx, const char *name),
           void *ctx, char *buf, int bufmax, const struct sf_timing *t)
{
	if (!t) t = &sf_timing_default;
	int r = sf_command(s, addr, "DIR", buf, bufmax, t->cmd_quiet_ms, t);
	if (r < 0) return r;
	if (r == 0) return SF_E_MODULE;
	int count = 0;
	char *p = buf;
	while (*p) {
		char *e = p;
		while (*e && *e != '\n') e++;
		char c = *e;
		*e = 0;
		while (*p == ' ') p++;
		if (*p) {
			if (fn) fn(ctx, p);
			count++;
		}
		if (!c) break;
		p = e + 1;
	}
	return count;
}

int sf_get(struct sf_bus *s, uint8_t addr, const char *name, char *buf, int bufmax,
           const struct sf_timing *t)
{
	char line[24];
	if (!t) t = &sf_timing_default;
	if (cmd_name(line, "TYPE", name)) return SF_E_NAME;
	int r = sf_command(s, addr, line, buf, bufmax, t->cmd_quiet_ms, t);
	if (r < 0) return r;
	if (r == 0) return SF_E_MODULE;
	return slen(buf);
}

int sf_del(struct sf_bus *s, uint8_t addr, const char *name, char *buf, int bufmax,
           const struct sf_timing *t)
{
	char line[24];
	if (!t) t = &sf_timing_default;
	if (cmd_name(line, "DEL", name)) return SF_E_NAME;
	int r = sf_command(s, addr, line, buf, bufmax, t->save_quiet_ms, t);
	if (r < 0) return r;
	return r ? 0 : SF_E_MODULE;
}

/* ---- programs ---- */

#define LINE_MAX_SRC 126    /* Machdyne BASIC's console line: 127 characters */
#define LINE_MAX_LOAD 127   /* the longest line LOAD reads from a file */

/* the next source line: start and length (without CR, LF); 0 at the end */
static int next_line(const char *src, int len, int *pos, int *start, int *n)
{
	if (*pos >= len) return 0;
	int p = *pos, e = p;
	while (e < len && src[e] != '\n') e++;
	*start = p;
	*n = e - p;
	if (*n && src[p + *n - 1] == '\r') (*n)--;
	*pos = e + 1;
	return 1;
}

int sf_check_source(const char *src, int len, struct sf_put_result *r)
{
	int pos = 0, start, n, ln = 0, lines = 0;
	r->bad_line = 0;
	r->why = 0;
	while (next_line(src, len, &pos, &start, &n)) {
		ln++;
		const char *l = src + start;
		int i = 0;
		while (i < n && (l[i] == ' ' || l[i] == '\t')) i++;
		if (i == n) continue;                   /* blank */
		for (int k = 0; k < n; k++) {
			unsigned char c = (unsigned char)l[k];
			if ((c < 32 && c != '\t') || c > 126) {
				r->bad_line = ln;
				r->why = "a character that is not printable ASCII";
				return SF_E_SOURCE;
			}
		}
		if (l[i] < '0' || l[i] > '9') {
			r->bad_line = ln;
			r->why = "no line number (put sends program lines only: a line without "
			         "a number would run at once)";
			return SF_E_SOURCE;
		}
		if (n - i > LINE_MAX_SRC) {
			r->bad_line = ln;
			r->why = "longer than the module's console line (126 characters)";
			return SF_E_SOURCE;
		}
		lines++;
	}
	if (!lines) {
		r->why = "no program lines";
		return SF_E_SOURCE;
	}
	return 0;
}

static int has(const char *s, const char *w)
{
	int n = slen(w);
	for (; *s; s++) {
		int k = 0;
		while (k < n && s[k] == w[k]) k++;
		if (k == n) return 1;
	}
	return 0;
}

int sf_ready(struct sf_bus *s, uint8_t addr, int halt, int *halted, const struct sf_timing *t)
{
	char out[160];
	if (!t) t = &sf_timing_default;
	if (halted) *halted = 0;
	int caps = sm_reg(&s->sm, addr, SR_CAPS);
	int st = sm_reg(&s->sm, addr, SR_STATUS);
	if (caps < 0 || st < 0) return SF_E_BUS;
	if (!(caps & CAP_I2C_CON)) return SF_E_NOCONSOLE;

	/* HALT stops a running program, and in the boot window keeps
	 * BOOT.BAS from starting. Without it, wait for the boot window to
	 * end, to see what the module settles on. */
	if (halt) {
		if (sm_control(&s->sm, addr, CMD_HALT)) return SF_E_BUS;
		if (halted) *halted = (st & ST_RUNNING) != 0;
	}
	/* after HALT: until STATUS says halted (Machdyne BASIC updates STATUS
	 * when it takes the command, also from a running program), not
	 * running, out of the boot window */
	uint32_t t0 = now(s);
	for (;;) {
		int busy = (st & ST_BOOT) || (halt && ((st & ST_RUNNING) || !(st & ST_HALTED)));
		if (!busy || now(s) - t0 >= t->halt_ms) break;
		b_idle(s);
		if ((st = sm_reg(&s->sm, addr, SR_STATUS)) < 0) return SF_E_BUS;
	}

	/* Then ask it something. STATUS may not tell (Machdyne BASIC updates
	 * it while a program runs only on a CONTROL command), and a program
	 * waiting at INPUT is not running but takes the next line as its
	 * input: only an answer from the command line itself says the console
	 * takes commands. (At INPUT, this line is the input: the program goes
	 * on with 0, and the command fails here.) */
	/* (no line of spaces after it: at INPUT, that would be input too) */
	const char *probe = "PRINT 1234+4321";
	int e = sf_command_ex(s, addr, probe, out, sizeof(out), t->cmd_quiet_ms, SF_CMD_NO_SYNC, t);
	if (e == SF_E_ECHO || e == SF_E_FULL)       /* the last of a program's output: again */
		e = sf_command_ex(s, addr, probe, out, sizeof(out), t->cmd_quiet_ms, SF_CMD_NO_SYNC, t);
	if (e == SF_E_TIMEOUT || e == SF_E_ECHO || e == SF_E_FULL || e == 0) return SF_E_RUNNING;
	if (e < 0) return e;
	return has(out, "5555") ? 0 : SF_E_RUNNING;
}

/* NEW, the program's lines, LIST (into list); 0 or SF_E_* */
static int enter_program(struct sf_bus *s, uint8_t addr, const char *src, int len,
                         unsigned flags, char *list, int listmax, struct sf_put_result *r,
                         const struct sf_timing *t)
{
	char out[160], line[LINE_MAX_SRC + 2];
	int e = sf_check_source(src, len, r);
	if (e) return e;
	if ((e = sf_ready(s, addr, !(flags & SF_PUT_NO_HALT), &r->halted, t))) return e;

	/* NEW prints nothing and leaves nothing to LIST, or this is not the
	 * command line */
	e = sf_command(s, addr, "NEW", out, sizeof(out), t->cmd_quiet_ms, t);
	if (e < 0) return e;
	if (e == 0 || out[0]) {
		first_line(r->msg, sizeof(r->msg), out);
		return SF_E_MODULE;
	}
	e = sf_command(s, addr, "LIST", out, sizeof(out), t->cmd_quiet_ms, t);
	if (e < 0) return e;
	if (e == 0 || out[0]) {
		scpy(r->msg, "the program in memory was not cleared by NEW", sizeof(r->msg));
		return SF_E_MODULE;
	}
	int pos = 0, start, n, ln = 0;
	while (next_line(src, len, &pos, &start, &n)) {
		ln++;
		int i = 0, k = 0;
		while (i < n && (src[start + i] == ' ' || src[start + i] == '\t')) i++;
		if (i == n) continue;
		for (; i < n; i++) line[k++] = src[start + i] == '\t' ? ' ' : src[start + i];
		while (k && line[k - 1] == ' ') k--;
		line[k] = 0;
		e = sf_command(s, addr, line, out, sizeof(out), t->line_quiet_ms, t);
		if (e < 0) {
			r->bad_line = ln;
			return e;
		}
		/* a program line prints nothing; anything else is an error */
		int quiet = 1;
		for (char *p = out; *p; p++) if (*p != '\n' && *p != ' ') quiet = 0;
		if (e == 0 || !quiet) {
			r->bad_line = ln;
			first_line(r->msg, sizeof(r->msg), out);
			if (!r->msg[0]) scpy(r->msg, "refused", sizeof(r->msg));
			return SF_E_MODULE;
		}
		r->lines++;
	}
	e = sf_command(s, addr, "LIST", list, listmax, t->cmd_quiet_ms, t);
	if (e < 0) return e;
	if (e == 0) {
		first_line(r->msg, sizeof(r->msg), list);
		return SF_E_MODULE;
	}
	r->listing_len = slen(list);

	/* BASIC lists a line in its own spacing, which can be longer than
	 * what was typed; LOAD (at boot) reads at most 127 characters a
	 * line, so a longer one would make the file unloadable */
	int col = 0, lnum = 0;
	for (const char *p = list; *p; p++) {
		if (*p == '\n') {
			col = 0;
			lnum++;
			continue;
		}
		if (++col > LINE_MAX_LOAD) {
			const char *b = p - (col - 1);
			int k = 0;
			while (k < 8 && b[k] >= '0' && b[k] <= '9') {
				r->msg[k] = b[k];
				k++;
			}
			scpy(r->msg + k, " is longer as BASIC lists it than LOAD reads (127)",
			     (int)sizeof(r->msg) - k);
			r->bad_line = 0;
			return SF_E_LONG;
		}
	}
	(void)lnum;
	return 0;
}

static int same(const char *a, const char *b)
{
	while (*a && *a == *b) a++, b++;
	return *a == *b;
}

/* TYPE name, compared with list */
static int read_back(struct sf_bus *s, uint8_t addr, const char *name, const char *list,
                     char *buf, int bufmax, struct sf_put_result *r, const struct sf_timing *t)
{
	int e = sf_get(s, addr, name, buf, bufmax, t);
	if (e == SF_E_MODULE) {
		first_line(r->msg, sizeof(r->msg), buf);
		return SF_E_VERIFY;
	}
	if (e < 0) return e;
	return same(buf, list) ? 0 : SF_E_VERIFY;
}

static void result_init(struct sf_put_result *r)
{
	r->lines = r->bad_line = r->listing_len = r->halted = 0;
	r->why = 0;
	r->msg[0] = 0;
}

int sf_put(struct sf_bus *s, uint8_t addr, const char *name, const char *src, int len,
           unsigned flags, char *scratch, int scratch_len, struct sf_put_result *r,
           const struct sf_timing *t)
{
	char line[24], out[160];
	int half = scratch_len / 2, e;
	if (!t) t = &sf_timing_default;
	result_init(r);
	if (cmd_name(line, "SAVE", name)) return SF_E_NAME;
	if ((e = enter_program(s, addr, src, len, flags, scratch, half, r, t))) return e;
	if (!(flags & SF_PUT_DRY)) {
		e = sf_command(s, addr, line, out, sizeof(out), t->save_quiet_ms, t);
		if (e < 0) return e;
		if (e == 0) {
			first_line(r->msg, sizeof(r->msg), out);
			return SF_E_MODULE;
		}
	}
	if (flags & SF_PUT_NO_VERIFY) return 0;
	return read_back(s, addr, name, scratch, scratch + half, half, r, t);
}

int sf_verify(struct sf_bus *s, uint8_t addr, const char *name, const char *src, int len,
              char *scratch, int scratch_len, struct sf_put_result *r,
              const struct sf_timing *t)
{
	return sf_put(s, addr, name, src, len, SF_PUT_DRY, scratch, scratch_len, r, t);
}

const char *sf_strerror(int e)
{
	switch (e) {
	case 0:            return "ok";
	case SF_E_BUS:     return "the module stopped answering (or the bus failed)";
	case SF_E_TIMEOUT: return "the console did not answer, or did not stop printing";
	case SF_E_NAME:    return "not an 8.3 file name (NAME.EXT)";
	case SF_E_SOURCE:  return "the program cannot be sent";
	case SF_E_MODULE:  return "the module refused";
	case SF_E_VERIFY:  return "the file read back is not the program sent";
	case SF_E_RUNNING: return "the console does not take commands: a program is running "
	                          "or waiting for INPUT (machprog sechs halt; or put halts it)";
	case SF_E_FULL:    return "the module's answer is too long";
	case SF_E_ECHO:    return "the console answered something else than the echo of the command";
	case SF_E_NOCONSOLE: return "the module has no I2C console (CAPS bit 2)";
	case SF_E_LONG:    return "a line is too long to load at boot";
	default:           return "unknown error";
	}
}
