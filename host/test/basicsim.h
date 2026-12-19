/*
 * basicsim: a simulated Sechs module running a small stand-in for
 * Machdyne BASIC's console, on the real Sechs module core of
 * machdyne/sechs (ext/sechs/module/sechs.c), in its own thread as on a
 * module (where the I2C interrupt runs beside the main loop).
 *
 * The console behaves as BASIC's does (machdyne/basic: basic.c,
 * targets/ls1x/module.c): every character typed is echoed, a CR as CR LF;
 * a numbered line is entered into the program and prints nothing; errors
 * print their message on a line of their own and clear OK bit 4; LIST
 * prints "N TEXT" lines; SAVE stores the listing, TYPE prints a file, DIR
 * the names, DEL deletes. Like BASIC, LIST does not print what was typed:
 * here keywords become capitals and spaces are collapsed, so a test sees
 * a caller that compares against its source instead of the module's LIST.
 */

#ifndef BASICSIM_H
#define BASICSIM_H

#include <pthread.h>
#include <ctype.h>
#include <unistd.h>
#include "sechs.h"

static pthread_mutex_t sim_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t sim_thread;
static volatile int sim_quit;

#define SIM_PROG_MAX 4000

static struct {
	int present;
	int running;
	int cmd_err;
	int col;                    /* output column: errors start a new line */
	int corrupt_save;           /* SAVE stores a wrong copy (a failing module) */
	int typed;                  /* characters received at the console */
	int immediate;              /* a later BASIC: PRINT without a line number
	                               runs (BASIC 1: SYNTAX ERROR) */
	int stale_status;           /* as on LS1x: STATUS kept up to date while a
	                               program runs only on a CONTROL command */
	int chatty;                 /* a running program prints without end */
	int input_wait;             /* a program waits at INPUT: the next line is its input */
	int halted;                 /* CONTROL HALT taken (STATUS bit 1), until RUN */
	int save_delay_ms;          /* SAVE takes this long, silently */
	int save_fail_late;         /* ... and then fails: DISK FULL */
	uint8_t regs[16];
	uint8_t stored_addr;
	char line[160];
	int n;
	struct { int num; char text[200]; } prog[200];
	int nprog;
	struct { char name[13]; char *data; int len; } file[32];
	int nfile;
} bs;

uint8_t *sechs_regs(void) { return bs.regs; }

static const char bs_info[] = "fw=Machdyne BASIC\nmod=SIM\nlang=basic\n";
uint8_t sechs_info(uint8_t i) { return i < sizeof(bs_info) - 1 ? (uint8_t)bs_info[i] : 0; }

void sechs_set_addr(uint8_t a) { bs.stored_addr = a; }

/* the output is full: let the master read, as the I2C interrupt does */
void sechs_wait(void)
{
	pthread_mutex_unlock(&sim_lock);
	usleep(100);
	pthread_mutex_lock(&sim_lock);
}

static void bs_putc(char c)
{
	sechs_putc(c);
	bs.col = c == '\n' ? 0 : bs.col + 1;
}

static void bs_puts(const char *s) { while (*s) bs_putc(*s++); }
static void bs_nl(void) { bs_putc('\r'); bs_putc('\n'); }

static void bs_error(const char *msg)
{
	if (bs.col) bs_nl();
	bs_puts(msg);
	bs_nl();
	bs.cmd_err = 1;
}

/* LIST's form of a line: capitals outside quotes, single spaces */
static void bs_normal(char *d, const char *s)
{
	int q = 0, k = 0, sp = 0;
	while (*s == ' ') s++;
	for (; *s && k < 160; s++) {
		char c = *s;
		if (c == '"') q = !q;
		if (!q && c == ' ') {
			sp = 1;
			continue;
		}
		if (sp && k) d[k++] = ' ';
		sp = 0;
		d[k++] = q ? c : (char)toupper((unsigned char)c);
		if (!q && c == ':' && k < 126) d[k++] = ' ';     /* BASIC's own spacing */
	}
	d[k] = 0;
}

static int bs_prog_bytes(void)
{
	int n = 0;
	for (int i = 0; i < bs.nprog; i++) n += 3 + (int)strlen(bs.prog[i].text);
	return n;
}

static void bs_enter(const char *s)
{
	long num = strtol(s, (char **)&s, 10);
	char text[200];
	if (num < 0 || num > 65535) {
		bs_error("TOO BIG");
		return;
	}
	bs_normal(text, s);
	if (strstr(text, "@@")) {
		bs_error("SYNTAX ERROR");
		return;
	}
	int i = 0;
	while (i < bs.nprog && bs.prog[i].num < num) i++;
	int exists = i < bs.nprog && bs.prog[i].num == num;
	if (!text[0]) {                             /* a number alone deletes */
		if (exists) {
			memmove(&bs.prog[i], &bs.prog[i + 1], (size_t)(bs.nprog - i - 1) * sizeof(bs.prog[0]));
			bs.nprog--;
		}
		return;
	}
	if (!exists) {
		if (bs_prog_bytes() + 3 + (int)strlen(text) > SIM_PROG_MAX || bs.nprog == 200) {
			bs_error("NO MEMORY");
			return;
		}
		memmove(&bs.prog[i + 1], &bs.prog[i], (size_t)(bs.nprog - i) * sizeof(bs.prog[0]));
		bs.nprog++;
	}
	bs.prog[i].num = (int)num;
	strcpy(bs.prog[i].text, text);
}

static int bs_name(char *d, const char *s)
{
	while (*s == ' ') s++;
	int k = 0, dot = -1;
	for (; *s && *s != ' '; s++) {
		if (k == 12) return 0;
		if (*s == '.') dot = k;
		d[k++] = (char)toupper((unsigned char)*s);
	}
	d[k] = 0;
	return k && (dot < 0 ? k <= 8 : dot > 0 && dot <= 8 && k - dot - 1 <= 3);
}

static int bs_find(const char *name)
{
	for (int i = 0; i < bs.nfile; i++) if (!strcmp(bs.file[i].name, name)) return i;
	return -1;
}

static void bs_list(char *buf, int *len)
{
	for (int i = 0; i < bs.nprog; i++) {
		char l[220];
		int n = snprintf(l, sizeof(l), "%d %s\n", bs.prog[i].num, bs.prog[i].text);
		if (buf) memcpy(buf + *len, l, (size_t)n);
		*len += n;
	}
}

static void bs_command(char *line)
{
	char *s = line, word[8], name[16];
	while (*s == ' ') s++;
	if (!*s) return;
	if (isdigit((unsigned char)*s)) {
		bs_enter(s);
		return;
	}
	int k = 0;
	while (isalpha((unsigned char)*s) && k < 7) word[k++] = (char)toupper((unsigned char)*s++);
	word[k] = 0;
	long a, b;
	if (!strcmp(word, "NEW")) {
		bs.nprog = 0;
	} else if (!strcmp(word, "LIST")) {
		for (int i = 0; i < bs.nprog; i++) {
			char l[220];
			snprintf(l, sizeof(l), "%d %s", bs.prog[i].num, bs.prog[i].text);
			bs_puts(l);
			bs_nl();
		}
	} else if (!strcmp(word, "DIR")) {
		for (int i = 0; i < bs.nfile; i++) {
			bs_puts(bs.file[i].name);
			bs_nl();
		}
	} else if (!strcmp(word, "SAVE") || !strcmp(word, "TYPE") || !strcmp(word, "DEL") ||
	           !strcmp(word, "LOAD")) {
		if (!bs_name(name, s)) {
			bs_error("BAD NAME");
			return;
		}
		int f = bs_find(name);
		if (word[0] == 'S') {
			if (bs.save_delay_ms) {             /* the bus answers meanwhile */
				pthread_mutex_unlock(&sim_lock);
				usleep((useconds_t)bs.save_delay_ms * 1000);
				pthread_mutex_lock(&sim_lock);
			}
			if (bs.save_fail_late) {
				bs_error("DISK FULL");
				return;
			}
			int len = 0;
			bs_list(NULL, &len);
			char *d = malloc((size_t)len + 1);
			len = 0;
			bs_list(d, &len);
			if (bs.corrupt_save && len > 3) d[len / 2] ^= 0x20;
			if (f < 0) {
				if (bs.nfile == 32) {
					free(d);
					bs_error("DIR FULL");
					return;
				}
				f = bs.nfile++;
				strcpy(bs.file[f].name, name);
			} else {
				free(bs.file[f].data);
			}
			bs.file[f].data = d;
			bs.file[f].len = len;
		} else if (f < 0) {
			bs_error("NOT FOUND");
		} else if (word[0] == 'T') {
			for (int i = 0; i < bs.file[f].len; i++) {
				if (bs.file[f].data[i] == '\n') bs_nl();
				else bs_putc(bs.file[f].data[i]);
			}
		} else if (word[0] == 'D') {
			free(bs.file[f].data);
			bs.file[f] = bs.file[--bs.nfile];
		} else {
			bs.nprog = 0;
			char *p = bs.file[f].data, *e;
			while ((e = strchr(p, '\n'))) {
				*e = 0;
				bs_enter(p);
				*e = '\n';
				p = e + 1;
			}
		}
	} else if (!strcmp(word, "RUN")) {
		int input = 0;
		for (int i = 0; i < bs.nprog; i++) if (strstr(bs.prog[i].text, "INPUT")) input = 1;
		if (input) {
			bs_puts("? ");
			bs.input_wait = 1;
		} else {
			bs.running = 1;
		}
	} else if (bs.immediate && !strcmp(word, "PRINT") && sscanf(s, "%ld+%ld", &a, &b) == 2) {
		char out[32];
		snprintf(out, sizeof(out), " %ld", a + b);
		bs_puts(out);
		bs_nl();
	} else {
		bs_error("SYNTAX ERROR");
	}
}

static void bs_char(int c)
{
	bs.typed++;
	bs_putc((char)c);
	if (c == '\r' || c == '\n') {
		if (c == '\r') bs_putc('\n');
		bs.line[bs.n] = 0;
		bs.n = 0;
		if (bs.input_wait) {                    /* the line is the program's input */
			bs.input_wait = 0;
			bs_puts("GOT INPUT");
			bs_nl();
			return;
		}
		const char *p = bs.line;
		while (*p == ' ') p++;
		if (!*p) return;                        /* an empty line: OK as it was */
		bs.cmd_err = 0;
		bs_command(bs.line);
	} else if (bs.n < (int)sizeof(bs.line) - 1) {
		bs.line[bs.n++] = (char)c;
	}
}

static void bs_status(void)
{
	sechs.r[SR_FAULT] = 0;
	sechs.r[SR_STATUS] = (sechs.networked ? ST_NETWORKED : 0) | (bs.running ? ST_RUNNING : 0) |
	                     (bs.halted ? ST_HALTED : 0) |
	                     (sechs.con_active ? ST_CONSOLE : 0);
	uint8_t s = sechs.r[SR_STATUS];
	sechs.r[SR_OK] = ~(((s >> 4) & 0x06) | ((s << 2) & 0x08) | (bs.cmd_err ? 0x10 : 0)) & 0x1F;
}

/* power-on: no program, no input; files and the address are kept */
static void bs_start(void)
{
	sechs_init(bs.stored_addr ? bs.stored_addr : SECHS_DEFAULT_ADDR,
	           CAP_FILES | CAP_UART_CON | CAP_I2C_CON);
	while (sechs_getc() >= 0) { }
	bs.nprog = bs.running = bs.cmd_err = bs.n = bs.col = bs.halted = 0;
	memset(bs.regs, 0, sizeof(bs.regs));
	bs_status();
}

/* a new module: nothing stored */
static void bs_fresh(void)
{
	for (int i = 0; i < bs.nfile; i++) free(bs.file[i].data);
	bs.nfile = 0;
	bs.stored_addr = 0;
	bs.corrupt_save = bs.stale_status = bs.chatty = bs.input_wait = bs.immediate = 0;
	bs.save_delay_ms = bs.save_fail_late = 0;
	bs_start();
}

static void *bs_main(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&sim_lock);
	while (!sim_quit) {
		int c;
		while (!bs.running && (c = sechs_getc()) >= 0) bs_char(c);
		if (bs.running && bs.chatty) bs_puts("tick tick tick ");
		if (sechs.con_break) {
			sechs.con_break = 0;
			if (bs.running) {
				bs.running = 0;
				bs_error("BREAK");
			}
		}
		/* LS1x: the main loop keeps STATUS up to date; a running program
		 * only on a CONTROL command */
		uint8_t cmd = sechs.cmd;
		int fresh = !bs.stale_status || !bs.running || cmd;
		sechs.cmd = 0;
		if (cmd == CMD_HALT) bs.running = 0, bs.halted = 1;
		if (cmd == CMD_RUN) bs.running = 1, bs.halted = 0;
		if (cmd == CMD_RESET) bs_start();
		if (fresh) bs_status();
		pthread_mutex_unlock(&sim_lock);
		usleep(50);
		pthread_mutex_lock(&sim_lock);
	}
	pthread_mutex_unlock(&sim_lock);
	return NULL;
}

static void bs_run(void)
{
	pthread_mutex_lock(&sim_lock);
	bs.present = 1;
	bs_fresh();
	pthread_mutex_unlock(&sim_lock);
	pthread_create(&sim_thread, NULL, bs_main, NULL);
}

static void bs_end(void)
{
	sim_quit = 1;
	pthread_join(sim_thread, NULL);
}

/* ---- the bus, as the programmer's I2C commands see it ---- */

static int sig_reads;                       /* SIG0 reads: the factory loop's probes */
static void (*bs_on_probe)(void);

/* I2C: [addr][rlen][wdata] -> [result][rdata] */
static uint8_t bs_i2c(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	uint8_t addr = in[0], rlen = in[1];
	int wlen = inlen - 2;
	if (wlen >= 1 && in[2] == SR_SIG0 && rlen) {
		sig_reads++;
		if (bs_on_probe) bs_on_probe();
	}
	pthread_mutex_lock(&sim_lock);
	if (!bs.present || addr != sechs.addr) {
		pthread_mutex_unlock(&sim_lock);
		out[0] = MP_I2C_NAK_ADDR;
		*outlen = 1;
		return MP_ST_OK;
	}
	sechs_start(0);
	for (int i = 0; i < wlen; i++) sechs_rx(in[2 + i]);
	if (rlen) {
		sechs_start(0);                         /* the repeated start */
		for (int i = 0; i < rlen; i++) out[1 + i] = sechs_tx();
		sechs_tx();                             /* loaded ahead, never sent */
		sechs_stop(1);
	} else {
		sechs_stop(0);
	}
	pthread_mutex_unlock(&sim_lock);
	out[0] = MP_I2C_OK;
	*outlen = (uint8_t)(1 + rlen);
	return MP_ST_OK;
}

static uint8_t bs_scan(uint8_t *out, uint8_t *outlen)
{
	memset(out, 0, 17);
	pthread_mutex_lock(&sim_lock);
	if (bs.present) out[1 + sechs.addr / 8] |= (uint8_t)(1u << (sechs.addr % 8));
	pthread_mutex_unlock(&sim_lock);
	*outlen = 17;
	return MP_ST_OK;
}

#endif
