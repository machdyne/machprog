/*
 * jtag_test: JTAG end to end: the TAP core and the SVF player
 * (core/jtag), the bus over the protocol (jtagbus.c, mpclient.c), the
 * device side (mpdev.c, fw/common/jtagcmds.c), and a simulated chain at
 * the level of the pins (jtagsim.h).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mpproto.h"
#include "mpdev.h"
#include "mpclient.h"
#include "jtagcmds.h"
#include "jtagbus.h"
#include "jtag.h"
#include "svf.h"
#include "jtagsim.h"

void mp_test_irq_off(void) { }
void mp_test_irq_on(void) { }

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %d: ", __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- the programmer: jtagcmds.c on the simulated chain ---- */

static struct simchain chain;
static int pins_on, cycles_while_off, ticks;
static uint64_t pin_cycles;

void jtagh_enable(int on, uint16_t *khz)
{
	pins_on = on;
	if (on) {
		/* as the Werkzeug: 10 kHz to 4 MHz */
		if (*khz == 0 || *khz < 10) *khz = 10;
		if (*khz > 4000) *khz = 4000;
	}
}

int jtagh_cycle(int tms, int tdi)
{
	if (!pins_on) { cycles_while_off++; return 1; }
	pin_cycles++;
	return simchain_cycle(&chain, tms, tdi);
}

void jtagh_tick(void) { ticks++; }

static int claim_ok = 1;
int jtagcmd_claim(void) { return claim_ok; }

static uint8_t handler(uint8_t cmd, const uint8_t *in, uint8_t inlen,
                       uint8_t *out, uint8_t *outlen)
{
	uint8_t st;
	if (jtagcmd_handle(cmd, in, inlen, out, outlen, &st)) return st;
	return MP_ST_BAD_CMD;
}

static uint64_t now;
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
static void t_sleep(void *ctx, unsigned us) { (void)ctx; now += us; }
static uint64_t t_now(void *ctx) { (void)ctx; return now += 10; }

static struct mp_client cl;

/* ---- the chains ---- */

#define ECP5_85   0x41113043u
#define A7_100T   0x13631093u     /* revision 1 */

static struct simtap taps[4];

static void ecp5(struct simtap *t)
{
	memset(t, 0, sizeof(*t));
	t->irlen = 8; t->idcode = ECP5_85;
	t->i_idcode = 0xE0; t->i_user = 0x32; t->i_cfg = 0x7A; t->i_status = 0x3C;
	t->userlen = 1500;
}

static void plain(struct simtap *t, int irlen)     /* no IDCODE, unknown */
{
	memset(t, 0, sizeof(*t));
	t->irlen = irlen;
}

static void artix(struct simtap *t)
{
	memset(t, 0, sizeof(*t));
	t->irlen = 6; t->idcode = A7_100T;
	t->i_idcode = 0x09; t->i_user = 0x02;
	t->userlen = 40;
}

/* ---- SVF text ---- */

static char *svf;
static size_t svf_len, svf_cap;

static void put(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void put(const char *fmt, ...)
{
	va_list ap;
	for (;;) {
		va_start(ap, fmt);
		int n = vsnprintf(svf + svf_len, svf_cap - svf_len, fmt, ap);
		va_end(ap);
		if ((size_t)n < svf_cap - svf_len) { svf_len += (size_t)n; return; }
		svf_cap = svf_cap * 2 + (size_t)n + 1024;
		svf = realloc(svf, svf_cap);
	}
}

/* n bits (LSB first) as SVF hex, most significant digit first; a line
 * break every 64 digits when wrap */
static void put_hex(const uint8_t *v, uint32_t n, int wrap)
{
	uint32_t digits = (n + 3) / 4;
	put("(");
	for (uint32_t d = digits; d-- > 0; ) {
		unsigned x = 0;
		for (int b = 3; b >= 0; b--) {
			uint32_t i = d * 4 + (uint32_t)b;
			x = x << 1 | (i < n ? (v[i >> 3] >> (i & 7)) & 1 : 0);
		}
		put("%X", x);
		if (wrap && d && d % 64 == 0) put("\n\t");
	}
	put(")");
}

static void put_u(uint32_t v, uint32_t n) { uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) }; put_hex(b, n, 0); }

static void svf_reset(void) { svf_len = 0; if (svf) svf[0] = 0; }

static struct jtagbus jb;
static struct mp_jtag bus;
static struct jtag J;
static struct svf S;
static void *ws;

static int play(void)
{
	uint32_t max_bits = (uint32_t)svf_len * 4 + 4 * SVF_HT_MAX + 64;
	free(ws);
	ws = malloc(svf_workspace(max_bits));
	jtag_init(&J, &bus);
	svf_init(&S, &J, ws, max_bits);
	int e = jtag_reset(&J);
	if (!e) e = svf_run(&S, svf, svf_len);
	return e;
}

static void fill_rand(uint8_t *v, uint32_t n, unsigned seed)
{
	srand(seed);
	for (uint32_t i = 0; i < (n + 7) / 8; i++) v[i] = (uint8_t)rand();
	if (n & 7) v[n / 8] &= (uint8_t)((1u << (n & 7)) - 1);
}

int main(void)
{
	struct mp_transport t = { t_set, t_get, t_sleep, t_now, NULL };
	mp_client_init(&cl, &t);

	/* 1. the TAP paths: every pair, by walking them */
	int worst = 0;
	for (int a = 0; a < JTAG_NSTATES; a++)
		for (int b = 0; b < JTAG_NSTATES; b++) {
			uint8_t tms;
			int n = jtag_path(a, b, &tms), s = a;
			for (int i = 0; i < n; i++) s = jtag_next(s, tms >> i & 1);
			CHECK(s == b, "path %s -> %s ends in %s", jtag_state_name(a), jtag_state_name(b),
			      jtag_state_name(s));
			if (n > worst) worst = n;
			CHECK(jtag_state_parse(jtag_state_name(b), (int)strlen(jtag_state_name(b))) == b,
			      "state name %d", b);
		}
	CHECK(worst <= 8, "the longest path %d", worst);
	CHECK(jtag_state_parse("drpause", 7) == JTAG_DRPAUSE, "lower case state");
	CHECK(jtag_state_parse("DRPAUS", 6) < 0, "a prefix is not a state");

	/* 2. off: refused, nothing clocked */
	ecp5(&taps[0]);
	simchain_init(&chain, taps, 1);
	jtagbus_init(&jb, &bus, &cl, 1000);
	jtag_init(&J, &bus);
	CHECK(jtag_reset(&J) == MP_JTAG_E_OFF, "reset while off");
	CHECK(cycles_while_off == 0, "no clock while off");

	/* 3. on: the clock chosen */
	unsigned got = 0;
	CHECK(jtagbus_on(&cl, 0, &got) == MP_ST_OK && got == 10, "slowest: %u", got);
	CHECK(jtagbus_on(&cl, 9000, &got) == MP_ST_OK && got == 4000, "fastest: %u", got);
	CHECK(jtagbus_on(&cl, 1000, &got) == MP_ST_OK && got == 1000, "1000: %u", got);
	jtagbus_init(&jb, &bus, &cl, got);
	claim_ok = 0;
	CHECK(jtagbus_on(&cl, 1000, &got) == MP_ST_UNSUPPORTED, "pins not free");
	claim_ok = 1;
	CHECK(jtagbus_on(&cl, 1000, &got) == MP_ST_OK, "on again");
	{
		uint8_t bad[4] = { MP_JS_TMS, 1, 0, 0 };      /* TMS and TDI: 5 bytes */
		int n;
		CHECK(mp_cmd(&cl, MP_CMD_JTAG_SHIFT, bad, 4, NULL, 0, &n, 1000) == MP_ST_BAD_ARG,
		      "a shift with a short vector");
		uint8_t zero[3] = { MP_JS_TDI_CONST, 0, 0 };
		CHECK(mp_cmd(&cl, MP_CMD_JTAG_SHIFT, zero, 3, NULL, 0, &n, 1000) == MP_ST_BAD_ARG,
		      "a shift of 0 bits");
		uint8_t big[3] = { MP_JS_TDI_CONST, (uint8_t)(MP_JS_MAX_BITS1 + 8), (MP_JS_MAX_BITS1 + 8) >> 8 };
		CHECK(mp_cmd(&cl, MP_CMD_JTAG_SHIFT, big, 3, NULL, 0, &n, 1000) == MP_ST_BAD_ARG,
		      "a shift too long");
		uint8_t two[MP_JS_HDR + 2 * 58] = { MP_JS_TMS | MP_JS_TDO, (uint8_t)MP_JS_MAX_BITS2,
		                                    MP_JS_MAX_BITS2 >> 8 }, rep[MP_PAYLOAD_MAX];
		CHECK(mp_cmd(&cl, MP_CMD_JTAG_SHIFT, two, sizeof(two), rep, sizeof(rep), &n, 1000) == MP_ST_OK &&
		      n == 1 + 58 && rep[0] == MP_JT_OK, "the longest shift with two vectors: %d", n);
	}

	/* 4. the chain: TDI -> Artix-7 -> a part without IDCODE (IR 5) -> ECP5 -> TDO */
	artix(&taps[0]); plain(&taps[1], 5); ecp5(&taps[2]);
	simchain_init(&chain, taps, 3);
	struct jtag_dev d[8];
	int nd = 0, irt = 0;
	jtag_init(&J, &bus);
	CHECK(jtag_chain(&J, d, 8, &nd, &irt) == 0, "chain");
	CHECK(nd == 3 && irt == 19, "%d devices, IR %d", nd, irt);
	CHECK(d[0].idcode == ECP5_85 && d[0].part && !strcmp(d[0].part->name, "LFE5U-85F") &&
	      d[0].irlen == 8, "device 0: %08x", d[0].idcode);
	CHECK(d[1].idcode == 0 && d[1].irlen == 5, "device 1: %08x IR %d", d[1].idcode, d[1].irlen);
	CHECK(d[2].idcode == A7_100T && d[2].part && !strcmp(d[2].part->name, "XC7A100T") &&
	      d[2].irlen == 6, "device 2: %08x", d[2].idcode);
	CHECK(!strcmp(jtag_vendor(ECP5_85), "Lattice") && !strcmp(jtag_vendor(A7_100T), "Xilinx"),
	      "vendors");
	CHECK(J.state == JTAG_IDLE && taps[0].state == S_IDLE, "left in IDLE");
	CHECK(jtag_chain(&J, d, 2, &nd, &irt) == JTAG_E_TOOMANY, "too many for 2");

	/* 5. no chain: TDO stuck high, stuck low */
	chain.stuck = 1;
	CHECK(jtag_chain(&J, d, 8, &nd, &irt) == JTAG_E_NOCHAIN, "TDO stuck high");
	chain.stuck = 0;
	CHECK(jtag_chain(&J, d, 8, &nd, &irt) == JTAG_E_NOCHAIN, "TDO stuck low");
	chain.stuck = -1;

	/* 6. SVF on one ECP5: IDCODE, a USER register round trip, RUNTEST,
	 * the syntax a tool writes */
	ecp5(&taps[0]);
	simchain_init(&chain, taps, 1);
	uint8_t u[1500 / 8 + 1], u2[sizeof(u)];
	fill_rand(u, 1500, 1);
	svf_reset();
	put("// written by a test\n! an old style comment\nTRST OFF;\nENDIR IDLE;\nENDDR IDLE;\n"
	    "STATE RESET;\nSTATE IDLE;\nFREQUENCY 1.00E+06 HZ;\n");
	put("SIR 8 TDI (E0);\nSDR 32 TDI (00000000) TDO (41113043) MASK (FFFFFFFF);\n");
	put("sir 8 tdi (32);\nSDR 1500 TDI "); put_hex(u, 1500, 1); put(";\n");
	put("RUNTEST IDLE 1000 TCK ENDSTATE IDLE;\n");
	put("SDR 1500 TDO "); put_hex(u, 1500, 1); put(";\n");          /* TDI carried over */
	put("RUNTEST 2.5E-3 SEC;\n");
	put("ENDDR DRPAUSE;\nSDR 1500 TDI "); put_hex(u, 1500, 0); put(" TDO "); put_hex(u, 1500, 0);
	put(" MASK "); { uint8_t m[sizeof(u)]; memset(m, 0xff, sizeof(m)); put_hex(m, 1500, 0); }
	put(";\nENDDR IDLE;\nRUNTEST DRPAUSE 5 TCK ENDSTATE IDLE;\n");
	uint64_t idle0 = taps[0].idle_cycles;
	int e = play();
	CHECK(e == 0, "svf 1: %d at line %u: %s", e, S.line, S.why ? S.why : "");
	CHECK(!memcmp(taps[0].user, (uint8_t[1500]){0}, 0) && taps[0].updates_user == 3,
	      "USER updated %u times", taps[0].updates_user);
	for (int i = 0; i < 1500; i++) {
		if (taps[0].user[i] != ((u[i >> 3] >> (i & 7)) & 1)) { CHECK(0, "USER bit %d", i); break; }
	}
	CHECK(S.compares == 3 && S.scans == 6, "%u compares, %u scans", S.compares, S.scans);
	/* 1000 + 2500 (2.5 ms at 1000 kHz) + the idle between */
	CHECK(S.run_cycles == 1000 + 2500 + 5, "run cycles %llu", (unsigned long long)S.run_cycles);
	CHECK(taps[0].idle_cycles - idle0 >= 3500, "idle %llu",
	      (unsigned long long)(taps[0].idle_cycles - idle0));
	CHECK(jb.clocks >= 2, "JTAG_CLOCK used: %u", jb.clocks);

	/* 7. a TDO mismatch: the line, the bit */
	memcpy(u2, u, sizeof(u));
	u2[100] ^= 0x10;            /* bit 804 */
	svf_reset();
	put("SIR 8 TDI (32);\n\n\nSDR 1500 TDI "); put_hex(u, 1500, 0); put(";\nSDR 1500 TDI ");
	put_hex(u, 1500, 0); put("\n TDO "); put_hex(u2, 1500, 1); put(";\n");
	e = play();
	CHECK(e == SVF_E_TDO && S.line == 5 && S.fail_bit == 804, "mismatch: %d line %u bit %u",
	      e, S.line, S.fail_bit);
	/* masked: the same bit not checked */
	svf_reset();
	{
		uint8_t m[sizeof(u)];
		memset(m, 0xff, sizeof(m));
		m[100] &= (uint8_t)~0x10;
		put("SIR 8 TDI (32);\nSDR 1500 TDI "); put_hex(u, 1500, 0); put(";\nSDR 1500 TDI ");
		put_hex(u, 1500, 0); put(" TDO "); put_hex(u2, 1500, 0); put(" MASK "); put_hex(m, 1500, 0);
		put(";\n");
	}
	CHECK(play() == 0, "the masked bit ignored: %s", S.why ? S.why : "");

	/* 8. syntax errors: the line */
	svf_reset();
	put("SIR 8 TDI (E0);\nSDR 32 TDI (0) TDO (41113043);\nSDR 32 TDI (0G);\n");
	CHECK(play() == SVF_E_SYNTAX && S.line == 3, "bad hex at line %u", S.line);
	svf_reset();
	put("SIR 8 TDI (E0);\nFOO 1;\n");
	CHECK(play() == SVF_E_SYNTAX && S.line == 2, "unknown statement at line %u", S.line);
	svf_reset();
	put("PIOMAP (IN A);\n");
	CHECK(play() == SVF_E_UNSUP, "PIOMAP");
	svf_reset();
	put("SIR 8 TDI (E0)\n");
	CHECK(play() == SVF_E_SYNTAX, "no ';'");
	svf_reset();
	put("ENDDR DRSHIFT;\n");
	CHECK(play() == SVF_E_SYNTAX, "ENDDR in a state that is not stable");

	/* 9. a bitstream through the chain of three, the ECP5 in the middle:
	 * HIR/TIR put the others in BYPASS, HDR/TDR are their DR bits; odd
	 * lengths and chunk boundaries everywhere */
	artix(&taps[0]); ecp5(&taps[1]); plain(&taps[2], 5);
	simchain_init(&chain, taps, 3);
	static uint8_t bits[200003 / 8 + 1];
	uint32_t nbits = 200003;
	fill_rand(bits, nbits, 7);
	/* what the ECP5's configuration logic sees: the Artix-7's BYPASS bit
	 * (captured 0), the header bit (0), then the bitstream; the trailer
	 * bit stays in the Artix-7 */
	{
		uint32_t h = 2166136261u;
		h = (h ^ 0) * 16777619u;
		h = (h ^ 0) * 16777619u;
		for (uint32_t i = 0; i < nbits; i++) h = (h ^ (uint32_t)((bits[i >> 3] >> (i & 7)) & 1)) * 16777619u;
		taps[1].cfg_want = h;
	}
	svf_reset();
	/* nearest TDO first: the header is the part with IR 5 (BYPASS 1 bit),
	 * the trailer the Artix-7 */
	put("HIR 5 TDI (1F);\nTIR 6 TDI (3F);\nHDR 1 TDI (0);\nTDR 1 TDI (0);\n");
	put("SIR 8 TDI (E0);\nSDR 32 TDI (0) TDO (41113043);\n");
	put("SIR 8 TDI (7A);\nSDR %u TDI ", nbits); put_hex(bits, nbits, 1); put(";\n");
	put("RUNTEST 100 TCK;\n");
	put("SIR 8 TDI (3C);\nSDR 32 TDI (0) TDO "); put_u(1u | (nbits + 2) << 8, 32);
	put(" MASK "); put_u(0xffffff01u, 32); put(";\n");
	put("HIR 0;\nTIR 0;\nHDR 0;\nTDR 0;\n");
	e = play();
	CHECK(e == 0, "bitstream: %d at line %u: %s (bit %u)", e, S.line, S.why ? S.why : "", S.fail_bit);
	CHECK(taps[1].cfg_hash == taps[1].cfg_want, "the bitstream arrived intact");
	CHECK(taps[0].ir == 0x3f && taps[2].ir == 0x1f, "others in BYPASS: %x %x", taps[0].ir, taps[2].ir);
	printf("bitstream: %llu bits in %u requests\n", (unsigned long long)jb.bits, jb.shifts);

	/* a bad load: STATUS says so, and the SVF stops there */
	taps[1].cfg_want ^= 1;
	taps[1].cfg_hash = 2166136261u;
	taps[1].cfg_bits = 0;
	e = play();
	CHECK(e == SVF_E_TDO && S.fail_bit == 0 && S.fail_got == 0 && S.fail_want == 1,
	      "STATUS shows the bad load: %d bit %u", e, S.fail_bit);

	/* 10. every shift length around the chunk sizes, TDO back intact (the
	 * USER register of 1500 bits as a delay line) */
	ecp5(&taps[0]);
	simchain_init(&chain, taps, 1);
	jtag_init(&J, &bus);
	int bad = 0;
	static const uint32_t lens[] = { 1, 7, 8, 9, 463, 464, 465, 935, 936, 937, 1500 };
	uint8_t ir = 0x32, out[1500 / 8 + 2];
	for (unsigned k = 0; k < sizeof(lens) / sizeof(lens[0]); k++) {
		uint32_t n = lens[k];
		jtag_scan(&J, 1, &ir, 0, NULL, 8, JTAG_IDLE);
		fill_rand(u, 1500, 100 + k);
		jtag_scan(&J, 0, u, 0, NULL, 1500, JTAG_IDLE);      /* USER = u */
		memset(out, 0, sizeof(out));
		jtag_scan(&J, 0, NULL, 0, out, n, JTAG_IDLE);       /* the first n bits of u */
		for (uint32_t i = 0; i < n; i++)
			if (((out[i >> 3] >> (i & 7)) & 1) != ((u[i >> 3] >> (i & 7)) & 1)) { bad++; break; }
	}
	CHECK(bad == 0, "%d lengths read back wrong", bad);
	/* through the core's own fallback for clock (a bus without clock) */
	bus.clock = NULL;
	uint64_t i0 = taps[0].idle_cycles;
	CHECK(jtag_goto(&J, JTAG_IDLE) == 0 && jtag_run(&J, 777) == 0 &&
	      taps[0].idle_cycles - i0 == 777, "run 777 without JTAG_CLOCK: %llu",
	      (unsigned long long)(taps[0].idle_cycles - i0));

	/* 12. ecppack --svf's own layout (an ECP5 blinky, yosys/nextpnr,
	 * 2026-12): tabs, values continued on the next lines, ENDDR DRPAUSE,
	 * RUNTEST IDLE n TCK t SEC; the burst shortened */
	ecp5(&taps[0]);
	simchain_init(&chain, taps, 1);
	jtagbus_init(&jb, &bus, &cl, 1000);
	svf_reset();
	put("HDR\t0;\nHIR\t0;\nTDR\t0;\nTIR\t0;\nENDDR\tDRPAUSE;\nENDIR\tIRPAUSE;\nSTATE\tIDLE;\n"
	    "SIR\t8\tTDI  (E0);\nSDR\t32\tTDI  (00000000)\n\t\t\tTDO  (41113043)\n\t\t\tMASK (FFFFFFFF);\n"
	    "SIR\t8\tTDI  (1C);\nSDR\t510\tTDI  (3FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF\n"
	    "\t\t\t\tFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF);\n"
	    "SIR\t8\tTDI  (C6);\nSDR\t8\tTDI  (00);\nRUNTEST\tIDLE\t2 TCK\t1.00E-02 SEC;\n"
	    "SIR\t8\tTDI  (7A);\nRUNTEST\tIDLE\t2 TCK\t1.00E-02 SEC;\n"
	    "SDR\t160\tTDI  (0000000000000000000000FF409B0000000000\n\t\t\t0000DCFFFFFFFFCDBDFFFF);\n"
	    "\nSIR\t8\tTDI  (FF);\nRUNTEST\tIDLE\t100 TCK\t1.00E-02 SEC;\n"
	    "\nSIR\t8\tTDI  (3C);\nSDR\t32\tTDI  (00000000)\n\t\t\tTDO  (00000000)\n\t\t\tMASK (00000000);\n");
	e = play();
	CHECK(e == 0, "ecppack layout: %d at line %u: %s", e, S.line, S.why ? S.why : "");
	CHECK(taps[0].cfg_bits == 160 && S.compares == 2 && S.run_cycles == 3 * 10000,
	      "ecppack layout: %u burst bits, %u checks, %llu idle", taps[0].cfg_bits, S.compares,
	      (unsigned long long)S.run_cycles);
	CHECK(taps[0].state == S_IRPA || taps[0].state == S_DRPA, "ecppack layout: ends in a pause state");

	/* 11. off again: pins released, refused */
	CHECK(jtagbus_off(&cl) == MP_ST_OK && !pins_on, "off");
	jtagbus_init(&jb, &bus, &cl, 1000);
	jtag_init(&J, &bus);
	CHECK(jtag_reset(&J) == MP_JTAG_E_OFF, "after off");

	printf("jtag_test: %d checks, %d failures; %llu TCK cycles\n", checks, failures,
	       (unsigned long long)pin_cycles);
	free(ws);
	free(svf);
	return failures != 0;
}
