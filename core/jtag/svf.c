/*
 * svf: plays SVF files. See svf.h.
 */

#include "svf.h"

enum { HIR, SIR, TIR, HDR, SDR, TDR };

static uint32_t nbytes(uint32_t bits) { return (bits + 7) / 8; }

size_t svf_workspace(uint32_t max_bits)
{
	return (size_t)nbytes(max_bits) * 9;
}

static void fill(uint8_t *p, uint32_t n, uint8_t v) { while (n--) *p++ = v; }

void svf_init(struct svf *s, struct jtag *j, void *ws, uint32_t max_bits)
{
	uint8_t *w = ws, *z = (uint8_t *)s;
	for (size_t i = 0; i < sizeof(*s); i++) z[i] = 0;
	uint32_t nb = nbytes(max_bits);
	s->j = j;
	s->max_bits = max_bits;
	s->reg[SIR].tdi = w; w += nb;
	s->reg[SIR].mask = w; w += nb;
	s->reg[SDR].tdi = w; w += nb;
	s->reg[SDR].mask = w; w += nb;
	s->full_tdi = w; w += nb;
	s->full_exp = w; w += nb;
	s->full_mask = w; w += nb;
	s->full_tdo = w; w += nb;
	s->tmp = w;
	static const int ht[4] = { HIR, TIR, HDR, TDR };
	for (int i = 0; i < 4; i++) {
		s->reg[ht[i]].tdi = s->ht[i][0];
		s->reg[ht[i]].mask = s->ht[i][1];
	}
	s->endir = s->enddr = s->run_state = s->run_end = JTAG_IDLE;
}

/* ---- the text ---- */

struct tok {
	const char *p;
	uint32_t len;
	int paren;              /* a ( ... ) value: p and len are its inside */
};

#define MAXTOK 24

struct rd {
	const char *p, *end;
	uint32_t line;
};

static int is_space(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }
static int upper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }

static void skip(struct rd *r)
{
	while (r->p < r->end) {
		char c = *r->p;
		if (c == '\n') { r->line++; r->p++; }
		else if (is_space(c)) r->p++;
		else if (c == '!' || (c == '/' && r->p + 1 < r->end && r->p[1] == '/')) {
			while (r->p < r->end && *r->p != '\n') r->p++;
		} else break;
	}
}

/* one statement: its tokens up to the ';'. 1, 0 at the end, <0 */
static int statement(struct rd *r, struct tok *t, int *nt, uint32_t *line)
{
	*nt = 0;
	skip(r);
	if (r->p >= r->end) return 0;
	*line = r->line;
	for (;;) {
		skip(r);
		if (r->p >= r->end) return SVF_E_SYNTAX;       /* no ';' */
		char c = *r->p;
		if (c == ';') { r->p++; return 1; }
		if (*nt >= MAXTOK) return SVF_E_SYNTAX;
		struct tok *k = &t[(*nt)++];
		if (c == '(') {
			const char *q = ++r->p;
			while (r->p < r->end && *r->p != ')') {
				if (*r->p == '\n') r->line++;
				r->p++;
			}
			if (r->p >= r->end) return SVF_E_SYNTAX;
			k->p = q; k->len = (uint32_t)(r->p - q); k->paren = 1;
			r->p++;
		} else {
			const char *q = r->p;
			while (r->p < r->end && !is_space(*r->p) && *r->p != ';' && *r->p != '(') r->p++;
			k->p = q; k->len = (uint32_t)(r->p - q); k->paren = 0;
		}
	}
}

static int is(const struct tok *t, const char *w)
{
	if (t->paren) return 0;
	uint32_t i = 0;
	while (i < t->len && w[i] && upper(t->p[i]) == w[i]) i++;
	return i == t->len && !w[i];
}

/* a decimal number: 12, 1.5E-3, 1e6 */
static int number(const struct tok *t, double *v)
{
	if (t->paren || !t->len) return 0;
	const char *p = t->p, *e = t->p + t->len;
	double x = 0;
	int digits = 0;
	if (p < e && *p == '+') p++;
	while (p < e && *p >= '0' && *p <= '9') { x = x * 10 + (*p++ - '0'); digits++; }
	if (p < e && *p == '.') {
		double f = 0.1;
		p++;
		while (p < e && *p >= '0' && *p <= '9') { x += (*p++ - '0') * f; f /= 10; digits++; }
	}
	if (!digits) return 0;
	if (p < e && (*p == 'e' || *p == 'E')) {
		p++;
		int neg = 0, ex = 0, ed = 0;
		if (p < e && (*p == '+' || *p == '-')) neg = *p++ == '-';
		while (p < e && *p >= '0' && *p <= '9') { ex = ex * 10 + (*p++ - '0'); ed++; }
		if (!ed) return 0;
		while (ex--) x = neg ? x / 10 : x * 10;
	}
	if (p != e) return 0;
	*v = x;
	return 1;
}

static int hexval(int c)
{
	if (c >= '0' && c <= '9') return c - '0';
	c = upper(c);
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

/* a hex value (most significant digit first) into n bits, LSB first */
static int hex(const struct tok *t, uint8_t *d, uint32_t n)
{
	fill(d, nbytes(n), 0);
	uint32_t bit = 0;
	for (const char *p = t->p + t->len; p > t->p; ) {
		int c = *--p;
		if (is_space(c)) continue;
		int v = hexval(c);
		if (v < 0) return SVF_E_SYNTAX;
		for (int i = 0; i < 4; i++, bit++)
			if (bit < n && (v >> i & 1)) d[bit >> 3] |= (uint8_t)(1u << (bit & 7));
	}
	return 0;
}

static int getbit(const uint8_t *v, uint32_t i) { return (v[i >> 3] >> (i & 7)) & 1; }

static void copybits(uint8_t *d, uint32_t off, const uint8_t *s, uint32_t n)
{
	if ((off & 7) == 0) {
		uint32_t nb = n / 8;
		for (uint32_t i = 0; i < nb; i++) d[off / 8 + i] = s[i];
		for (uint32_t i = nb * 8; i < n; i++) {
			uint32_t o = off + i;
			d[o >> 3] = (uint8_t)((d[o >> 3] & ~(1u << (o & 7))) | (uint32_t)getbit(s, i) << (o & 7));
		}
		return;
	}
	for (uint32_t i = 0; i < n; i++) {
		uint32_t o = off + i;
		d[o >> 3] = (uint8_t)((d[o >> 3] & ~(1u << (o & 7))) | (uint32_t)getbit(s, i) << (o & 7));
	}
}

/* ---- the statements ---- */

static int fail(struct svf *s, int e, const char *why) { s->why = why; return e; }

static int stable(int st)
{
	return st == JTAG_RESET || st == JTAG_IDLE || st == JTAG_DRPAUSE || st == JTAG_IRPAUSE;
}

static int state_tok(const struct tok *t)
{
	if (t->paren) return -1;
	return jtag_state_parse(t->p, (int)t->len);
}

/* SIR SDR HIR HDR TIR TDR */
static int scan_stmt(struct svf *s, int which, const struct tok *t, int nt)
{
	double v;
	if (nt < 2 || !number(&t[1], &v) || v < 0 || v != (double)(uint32_t)v)
		return fail(s, SVF_E_SYNTAX, "a scan needs its length");
	uint32_t n = (uint32_t)v;
	int ht = which != SIR && which != SDR;
	if (n > (ht ? SVF_HT_MAX : s->max_bits)) return fail(s, SVF_E_TOOLONG, "a scan too long");
	struct svf_reg *r = &s->reg[which];
	const struct tok *tdi = 0, *tdo = 0, *mask = 0;
	for (int i = 2; i < nt; i += 2) {
		if (i + 1 >= nt || !t[i + 1].paren) return fail(s, SVF_E_SYNTAX, "TDI, TDO, MASK, SMASK need a (value)");
		if (is(&t[i], "TDI")) tdi = &t[i + 1];
		else if (is(&t[i], "TDO")) tdo = &t[i + 1];
		else if (is(&t[i], "MASK")) mask = &t[i + 1];
		else if (is(&t[i], "SMASK")) ;      /* which TDI bits matter: all are sent */
		else return fail(s, SVF_E_SYNTAX, "not TDI, TDO, MASK or SMASK");
	}
	if (n != r->len) {
		/* a new length: what carries over starts again: MASK all care, TDI
		 * ones in a header or trailer of IR (BYPASS), else zeros */
		r->len = n;
		fill(r->mask, nbytes(n), 0xff);
		fill(r->tdi, nbytes(n), (which == HIR || which == TIR) ? 0xff : 0);
	}
	if (tdi && hex(tdi, r->tdi, n)) return fail(s, SVF_E_SYNTAX, "a bad TDI value");
	if (mask && hex(mask, r->mask, n)) return fail(s, SVF_E_SYNTAX, "a bad MASK value");
	if (tdo && hex(tdo, s->tmp, n)) return fail(s, SVF_E_SYNTAX, "a bad TDO value");
	if (ht) return 0;

	/* the scan: header first (nearest TDO), the data, the trailer */
	int ir = which == SIR;
	struct svf_reg *h = &s->reg[ir ? HIR : HDR], *tr = &s->reg[ir ? TIR : TDR];
	uint32_t total = h->len + n + tr->len;
	if (total > s->max_bits) return fail(s, SVF_E_TOOLONG, "a scan too long");
	const uint8_t *vtdi = r->tdi, *vexp = s->tmp, *vmask = r->mask;
	if (h->len || tr->len) {
		uint32_t nb = nbytes(total);
		copybits(s->full_tdi, 0, h->tdi, h->len);
		copybits(s->full_tdi, h->len, r->tdi, n);
		copybits(s->full_tdi, h->len + n, tr->tdi, tr->len);
		if (tdo) {
			fill(s->full_mask, nb, 0);
			fill(s->full_exp, nb, 0);
			copybits(s->full_exp, h->len, s->tmp, n);
			copybits(s->full_mask, h->len, r->mask, n);
		}
		vtdi = s->full_tdi; vexp = s->full_exp; vmask = s->full_mask;
	}
	if (total == 0) return 0;
	int e = jtag_scan(s->j, ir, vtdi, 0, tdo ? s->full_tdo : 0, total, ir ? s->endir : s->enddr);
	if (e) return fail(s, e, "the JTAG port failed");
	s->scans++;
	s->scan_bits += total;
	if (!tdo) return 0;
	s->compares++;
	uint32_t nb = nbytes(total);
	for (uint32_t i = 0; i < nb; i++) {
		if (!((s->full_tdo[i] ^ vexp[i]) & vmask[i])) continue;
		for (uint32_t b = i * 8; b < total; b++) {
			if (getbit(vmask, b) && getbit(s->full_tdo, b) != getbit(vexp, b)) {
				s->fail_bit = b - h->len;
				s->fail_got = getbit(s->full_tdo, b);
				s->fail_want = getbit(vexp, b);
				return fail(s, SVF_E_TDO, "TDO did not match");
			}
		}
	}
	return 0;
}

static int runtest(struct svf *s, const struct tok *t, int nt)
{
	int i = 1, st;
	double count = 0, secs = 0, v;
	int have_state = 0;
	if (i < nt && (st = state_tok(&t[i])) >= 0) {
		if (!stable(st)) return fail(s, SVF_E_SYNTAX, "RUNTEST in a state that is not stable");
		s->run_state = st;
		have_state = 1;
		i++;
	}
	if (i + 1 < nt && number(&t[i], &v) && (is(&t[i + 1], "TCK") || is(&t[i + 1], "SCK"))) {
		count = v;
		i += 2;
	}
	if (i + 1 < nt && number(&t[i], &v) && is(&t[i + 1], "SEC")) {
		secs = v;
		i += 2;
	}
	if (i + 2 < nt && is(&t[i], "MAXIMUM") && number(&t[i + 1], &v) && is(&t[i + 2], "SEC"))
		i += 3;
	if (i + 1 < nt && is(&t[i], "ENDSTATE")) {
		st = state_tok(&t[i + 1]);
		if (st < 0 || !stable(st)) return fail(s, SVF_E_SYNTAX, "a bad ENDSTATE");
		s->run_end = st;
		i += 2;
	} else if (have_state) {
		s->run_end = s->run_state;
	}
	if (i != nt) return fail(s, SVF_E_SYNTAX, "a RUNTEST it cannot read");

	/* the time at the clock the port runs */
	double hz = s->j->bus->khz ? s->j->bus->khz * 1000.0 : s->freq_hz ? s->freq_hz : 1e6;
	double c = secs * hz;
	if (c > 4e9 || count > 4e9) return fail(s, SVF_E_TOOLONG, "a RUNTEST too long");
	uint32_t cycles = (uint32_t)count;
	uint32_t tc = (uint32_t)c;
	if (tc < c) tc++;
	if (tc > cycles) cycles = tc;

	int e = jtag_goto(s->j, s->run_state);
	if (!e && cycles) e = jtag_run(s->j, cycles);
	if (!e) e = jtag_goto(s->j, s->run_end);
	if (e) return fail(s, e, "the JTAG port failed");
	s->run_cycles += cycles;
	return 0;
}

static int exec(struct svf *s, const struct tok *t, int nt)
{
	int st;
	if (is(&t[0], "SIR")) return scan_stmt(s, SIR, t, nt);
	if (is(&t[0], "SDR")) return scan_stmt(s, SDR, t, nt);
	if (is(&t[0], "HIR")) return scan_stmt(s, HIR, t, nt);
	if (is(&t[0], "HDR")) return scan_stmt(s, HDR, t, nt);
	if (is(&t[0], "TIR")) return scan_stmt(s, TIR, t, nt);
	if (is(&t[0], "TDR")) return scan_stmt(s, TDR, t, nt);
	if (is(&t[0], "RUNTEST")) return runtest(s, t, nt);
	if (is(&t[0], "ENDIR") || is(&t[0], "ENDDR")) {
		if (nt != 2 || (st = state_tok(&t[1])) < 0 || !stable(st))
			return fail(s, SVF_E_SYNTAX, "ENDIR and ENDDR need a stable state");
		if (is(&t[0], "ENDIR")) s->endir = st; else s->enddr = st;
		return 0;
	}
	if (is(&t[0], "STATE")) {
		if (nt < 2) return fail(s, SVF_E_SYNTAX, "STATE needs a state");
		for (int i = 1; i < nt; i++) {
			if ((st = state_tok(&t[i])) < 0) return fail(s, SVF_E_SYNTAX, "not a state");
			if (i == nt - 1 && !stable(st)) return fail(s, SVF_E_SYNTAX, "STATE must end stable");
			int e = st == JTAG_RESET ? jtag_reset(s->j) : jtag_goto(s->j, st);
			if (!e && st == JTAG_RESET) e = jtag_goto(s->j, JTAG_RESET);
			if (e) return fail(s, e, "the JTAG port failed");
		}
		return 0;
	}
	if (is(&t[0], "FREQUENCY")) {
		double v;
		if (nt == 1) { s->freq_hz = 0; return 0; }
		if (nt != 3 || !number(&t[1], &v) || !is(&t[2], "HZ"))
			return fail(s, SVF_E_SYNTAX, "FREQUENCY needs a value in HZ");
		s->freq_hz = v;
		return 0;
	}
	if (is(&t[0], "TRST")) return 0;
	if (is(&t[0], "PIO") || is(&t[0], "PIOMAP")) return fail(s, SVF_E_UNSUP, "PIO is not supported");
	return fail(s, SVF_E_SYNTAX, "not an SVF statement");
}

int svf_run(struct svf *s, const char *text, size_t len)
{
	struct rd r = { text, text + len, 1 };
	struct tok t[MAXTOK];
	int nt;
	for (;;) {
		uint32_t line = r.line;
		int e = statement(&r, t, &nt, &line);
		if (e == 0) return 0;
		s->line = line;
		if (e < 0) return fail(s, e, "a statement without its ';', or too many words");
		if (nt == 0) continue;
		e = exec(s, t, nt);
		if (e) return e;
		s->statements++;
		if (s->progress) s->progress(s->progress_ctx, (size_t)(r.p - text), len);
	}
}
