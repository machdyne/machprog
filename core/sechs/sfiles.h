/*
 * core/sechs: Sechs modules' files through the I2C console (Sechs 12.1),
 * on the Sechs master of machdyne/sechs (sechsm, in ext/sechs) and the
 * bus interface bus/mp_i2c.h. See docs/sechs.md.
 *
 * Portable, freestanding C99 (no allocation, no stdio), like sechsm, so
 * Werkzeug and Zeitlos can use it too.
 *
 * Files are handled by typing commands at the module's console (DIR, TYPE,
 * SAVE, DEL; Sechs 12.1), and what the module prints is the answer. That
 * makes three things matter:
 *
 *  - THE ECHO. Machdyne BASIC echoes every character typed (a CR as
 *    CR LF). sf_command() waits for the echo of its line, so it knows the
 *    module has the whole line, and returns only what came after it.
 *
 *  - WHEN THE ANSWER IS COMPLETE. Nothing marks the end of a command's
 *    output, so a command is complete when the console has been quiet for
 *    a while after the echo (sechsctl: 300 ms). Program lines, which print
 *    nothing unless they are wrong, use a shorter quiet time. OK bit 4
 *    then says whether the command succeeded.
 *
 *  - WHAT IS STORED. SAVE stores the program as LIST prints it, which is
 *    not the text that was typed (keywords and spacing are normalised).
 *    So sf_put() checks the stored file against the module's own LIST,
 *    never against the source.
 *
 * sf_put() sends PROGRAM LINES ONLY: a line without a line number would
 * be run at once, so a source with one is refused before anything is
 * typed.
 */

#ifndef SFILES_H
#define SFILES_H

#include <stdint.h>
#include "mp_i2c.h"
#include "sechsm.h"

/* results (negative); sf_command returns 1 / 0 for the module's OK bit */
#define SF_E_BUS        -1  /* the module stopped answering, or the bus failed */
#define SF_E_TIMEOUT    -2  /* no echo, or output without end */
#define SF_E_NAME       -3  /* not an 8.3 file name */
#define SF_E_SOURCE     -4  /* the program text cannot be sent (see sf_put_result) */
#define SF_E_MODULE     -5  /* the module said no (its message: sf_put_result.msg) */
#define SF_E_VERIFY     -6  /* the file read back is not the program */
#define SF_E_RUNNING    -7  /* the console does not take commands (a program runs, or waits at INPUT) */
#define SF_E_FULL       -8  /* the answer did not fit the buffer */
#define SF_E_ECHO       -9  /* something other than the echo came back */
#define SF_E_NOCONSOLE  -10 /* the module has no I2C console */
#define SF_E_LONG       -11 /* a listed line is longer than LOAD reads */

/* an sechsm bus on an mp_i2c, with the console output captured */
struct sf_bus {
	const struct mp_i2c *i2c;
	sm_bus sm;
	int last;                       /* the last I2C result that failed */
	char *cap;                      /* capture buffer, or NULL */
	int cap_max, cap_len, cap_lost;
	void (*tee)(void *ctx, char c); /* also hand console output here (or NULL) */
	void *tee_ctx;
};

void sf_bus_init(struct sf_bus *s, const struct mp_i2c *i2c);

/* how long to wait; the defaults suit Machdyne BASIC on a 10 kHz bus */
struct sf_timing {
	uint32_t echo_ms;       /* for the echo of a line */
	uint32_t line_quiet_ms; /* quiet after a program line */
	uint32_t cmd_quiet_ms;  /* quiet after a command (DIR, TYPE, LIST, NEW) */
	uint32_t save_quiet_ms; /* quiet after SAVE and DEL (storage is written) */
	uint32_t max_ms;        /* the longest any one command may print */
	uint32_t halt_ms;       /* for a running program to stop */
};
extern const struct sf_timing sf_timing_default;

/* Type line and a CR at the console of the module at addr and collect
 * what it prints after the echo, until it has been quiet for quiet_ms,
 * into out (NUL-terminated, carriage returns dropped); then type a line
 * of spaces, whose echo comes only once the command has finished (so a
 * slow, silent SAVE is waited for). Returns 1 if the module says the
 * command succeeded (OK bit 4), 0 if not, or SF_E_*: SF_E_TIMEOUT if
 * there is no echo (the console does not take commands), SF_E_ECHO if
 * something else answered. The line must be printable ASCII, no CR. */
int sf_command(struct sf_bus *s, uint8_t addr, const char *line, char *out, int outmax,
               uint32_t quiet_ms, const struct sf_timing *t);

/* sf_command with flags: SF_CMD_LOOSE: as sechsctl, for commands that
 * may start a program (RUN): no line of spaces after it (a program
 * waiting at INPUT would take it), no echo required (but a line with no
 * echo counts as failed: 0); complete when quiet. OK bit 4 may then
 * still be the previous command's. */
#define SF_CMD_LOOSE    (1u << 0)
/* SF_CMD_NO_SYNC: the echo is required, but no line of spaces follows
 * (for a line that a program waiting at INPUT may take) */
#define SF_CMD_NO_SYNC  (1u << 1)
int sf_command_ex(struct sf_bus *s, uint8_t addr, const char *line, char *out, int outmax,
                  uint32_t quiet_ms, unsigned flags, const struct sf_timing *t);

/* Make sure the console takes commands: with halt, CONTROL HALT first
 * (it stops a running program, and in the boot window keeps BOOT.BAS from
 * starting; *halted: STATUS said a program ran); without, wait for the
 * boot window to end. Then `PRINT 1234+4321` must answer 5555. 0, or
 * SF_E_RUNNING (a program runs, or waits at INPUT), SF_E_NOCONSOLE, ... */
int sf_ready(struct sf_bus *s, uint8_t addr, int halt, int *halted, const struct sf_timing *t);

/* The probe line (`PRINT 1234+4321`) and whether out, what the module
 * answered (with or without the echo), came from BASIC's command line:
 * 5555 (a BASIC with immediate mode), or a line that is just
 * `SYNTAX ERROR` (Machdyne BASIC 1, which has none: only its command line
 * answers so; a program's error names its line, and INPUT takes the line
 * silently). */
#define SF_PROBE "PRINT 1234+4321"
static inline int sf_command_line_answer(const char *out)
{
	static const char se[] = "SYNTAX ERROR", ans[] = "5555";
	for (const char *l = out; *l; ) {
		int k = 0;
		while (se[k] && l[k] == se[k]) k++;
		if (!se[k] && (l[k] == '\n' || l[k] == '\r' || !l[k])) return 1;
		for (; *l && *l != '\n'; l++) {
			int j = 0;
			while (ans[j] && l[j] == ans[j]) j++;
			if (!ans[j]) return 1;
		}
		if (*l) l++;
	}
	return 0;
}

/* console output, at most max bytes, through the bus's out (bounded,
 * unlike sm_drain); the bytes read, or SF_E_BUS */
int sf_drain(struct sf_bus *s, uint8_t addr, int max);
/* as much of p as the console takes now (CIN, at most 32): the bytes
 * written, or SF_E_BUS */
int sf_type_some(struct sf_bus *s, uint8_t addr, const char *p, int len);

/* 1 if name is an 8.3 file name (A-Z 0-9 _ - ~ !, case-insensitive) */
int sf_name_ok(const char *name);

/* the file names (DIR), each passed to fn; the count, or SF_E_* */
int sf_dir(struct sf_bus *s, uint8_t addr, void (*fn)(void *ctx, const char *name),
           void *ctx, char *buf, int bufmax, const struct sf_timing *t);

/* a file's contents (TYPE), into buf, NUL-terminated: its length, or SF_E_*
 * (SF_E_MODULE: buf holds the module's message, e.g. "NOT FOUND") */
int sf_get(struct sf_bus *s, uint8_t addr, const char *name, char *buf, int bufmax,
           const struct sf_timing *t);

/* delete a file (DEL): 0, or SF_E_* (SF_E_MODULE: msg in buf) */
int sf_del(struct sf_bus *s, uint8_t addr, const char *name, char *buf, int bufmax,
           const struct sf_timing *t);

#define SF_PUT_NO_VERIFY    (1u << 0)   /* do not read the file back */
#define SF_PUT_NO_HALT      (1u << 1)   /* no CONTROL HALT first (sf_ready) */
#define SF_PUT_DRY          (1u << 2)   /* sf_verify: do not SAVE */

struct sf_put_result {
	int lines;              /* program lines sent */
	int bad_line;           /* the source line (1-based) at fault, or 0 */
	const char *why;        /* what is wrong with it (SF_E_SOURCE), static */
	char msg[64];           /* the module's message (SF_E_MODULE) */
	int listing_len;        /* bytes of the program as the module lists it */
	int halted;             /* a program was running (by STATUS) and was halted first */
};

/* Is the source sendable? 0, or SF_E_SOURCE with r->bad_line and r->why */
int sf_check_source(const char *src, int len, struct sf_put_result *r);

/* Upload a BASIC program: NEW, its lines, LIST, SAVE name, and (unless
 * SF_PUT_NO_VERIFY) TYPE name compared with the LIST. Replaces the
 * program in the module's memory. scratch: two buffers of half its size
 * hold the LIST and the TYPE. 0, or SF_E_*. */
int sf_put(struct sf_bus *s, uint8_t addr, const char *name, const char *src, int len,
           unsigned flags, char *scratch, int scratch_len, struct sf_put_result *r,
           const struct sf_timing *t);

/* Does the module hold this program as name? The same as sf_put without
 * the SAVE (the program in memory is still replaced). 0 if it does,
 * SF_E_VERIFY if it does not, or another SF_E_*. */
int sf_verify(struct sf_bus *s, uint8_t addr, const char *name, const char *src, int len,
              char *scratch, int scratch_len, struct sf_put_result *r,
              const struct sf_timing *t);

const char *sf_strerror(int e);

#endif
