/*
 * jtagsim: a JTAG scan chain at the level of TCK, TMS, TDI and TDO, for
 * the host tests. Each TAP follows IEEE 1149.1: TMS and TDI sampled on
 * the rising edge, TDO from the shift register's bit 0 while shifting
 * (pulled up otherwise). Instructions: BYPASS (all ones), IDCODE (the
 * reset instruction where the TAP has one), USER (a register of any
 * length: shifted in, latched on Update-DR, captured back), CFG (an
 * FPGA's bitstream load: every bit shifted in is hashed) and STATUS (32
 * bits: 1 if the hash matches the one expected, and the bits loaded).
 */

#ifndef JTAGSIM_H
#define JTAGSIM_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SIM_REG_MAX 8192

enum { S_RESET, S_IDLE, S_DRSEL, S_DRCAP, S_DRSH, S_DREX1, S_DRPA, S_DREX2, S_DRUP,
       S_IRSEL, S_IRCAP, S_IRSH, S_IREX1, S_IRPA, S_IREX2, S_IRUP };

static const uint8_t sim_next[16][2] = {
	{ S_IDLE, S_RESET }, { S_IDLE, S_DRSEL }, { S_DRCAP, S_IRSEL }, { S_DRSH, S_DREX1 },
	{ S_DRSH, S_DREX1 }, { S_DRPA, S_DRUP }, { S_DRPA, S_DREX2 }, { S_DRSH, S_DRUP },
	{ S_IDLE, S_DRSEL }, { S_IRCAP, S_RESET }, { S_IRSH, S_IREX1 }, { S_IRSH, S_IREX1 },
	{ S_IRPA, S_IRUP }, { S_IRPA, S_IREX2 }, { S_IRSH, S_IRUP }, { S_IDLE, S_DRSEL },
};

struct simtap {
	/* what it is */
	int irlen;
	uint32_t idcode;        /* 0: none (BYPASS after reset) */
	uint32_t i_idcode, i_user, i_cfg, i_status;
	int userlen;
	uint32_t cfg_want;      /* the hash a good bitstream gives */

	/* state */
	int state;
	uint32_t ir, ir_sh;
	uint8_t sh[SIM_REG_MAX]; /* the DR shift register, a ring: bit i at (head + i) % len */
	int len, head;
	uint8_t user[SIM_REG_MAX];
	uint32_t cfg_hash, cfg_bits;

	/* what it saw */
	uint64_t idle_cycles, cycles;
	uint32_t updates_user, irupdates;
};

static int dr_len(struct simtap *t)
{
	if (t->idcode && t->ir == t->i_idcode) return 32;
	if (t->i_user && t->ir == t->i_user) return t->userlen;
	if (t->i_status && t->ir == t->i_status) return 32;
	return 1;   /* BYPASS, CFG (the hash sees each bit) */
}

static void dr_capture(struct simtap *t)
{
	t->len = dr_len(t);
	t->head = 0;
	memset(t->sh, 0, (size_t)t->len);
	if (t->idcode && t->ir == t->i_idcode)
		for (int i = 0; i < 32; i++) t->sh[i] = (t->idcode >> i) & 1;
	else if (t->i_user && t->ir == t->i_user)
		memcpy(t->sh, t->user, (size_t)t->len);
	else if (t->i_status && t->ir == t->i_status) {
		uint32_t v = (t->cfg_hash == t->cfg_want ? 1u : 0u) | (t->cfg_bits << 8);
		for (int i = 0; i < 32; i++) t->sh[i] = (v >> i) & 1;
	}
}

static int sim_out(struct simtap *t)
{
	if (t->state == S_DRSH) return t->sh[t->head];
	if (t->state == S_IRSH) return t->ir_sh & 1;
	return 1;
}

/* one rising edge with tms and the TAP's input */
static void sim_edge(struct simtap *t, int tms, int in)
{
	t->cycles++;
	switch (t->state) {
	case S_IDLE: t->idle_cycles++; break;
	case S_DRCAP: dr_capture(t); break;
	case S_DRSH:
		if (t->i_cfg && t->ir == t->i_cfg) {
			t->cfg_hash = (t->cfg_hash ^ (uint32_t)in) * 16777619u;
			t->cfg_bits++;
		}
		t->sh[t->head] = (uint8_t)in;
		t->head = (t->head + 1) % t->len;
		break;
	case S_DRUP:
		if (t->i_user && t->ir == t->i_user) {
			for (int i = 0; i < t->len; i++) t->user[i] = t->sh[(t->head + i) % t->len];
			t->updates_user++;
		}
		break;
	case S_IRCAP: t->ir_sh = 1; break;          /* ...01 */
	case S_IRSH: t->ir_sh = (t->ir_sh >> 1) | ((uint32_t)in << (t->irlen - 1)); break;
	case S_IRUP: t->ir = t->ir_sh & ((1u << t->irlen) - 1); t->irupdates++; break;
	}
	t->state = sim_next[t->state][tms];
	if (t->state == S_RESET) {
		t->ir = t->idcode ? t->i_idcode : (1u << t->irlen) - 1;
	}
}

struct simchain {
	struct simtap *tap;     /* tap[0] nearest TDI */
	int n;
	int stuck;              /* -1: TDO driven by the chain; 0 or 1: TDO stuck there */
};

static void simchain_init(struct simchain *c, struct simtap *taps, int n)
{
	c->tap = taps;
	c->n = n;
	c->stuck = -1;
	for (int i = 0; i < n; i++) {
		taps[i].state = S_RESET;
		taps[i].ir = taps[i].idcode ? taps[i].i_idcode : (1u << taps[i].irlen) - 1;
		taps[i].len = 1;
		taps[i].cfg_hash = 2166136261u;
	}
}

/* a whole TCK cycle: TDO as it was before the rising edge */
static int simchain_cycle(struct simchain *c, int tms, int tdi)
{
	int outs[16] = { 0 };
	for (int i = 0; i < c->n; i++) outs[i] = sim_out(&c->tap[i]);
	int tdo = c->n ? outs[c->n - 1] : 1;
	if (c->stuck >= 0) tdo = c->stuck;
	for (int i = 0; i < c->n; i++) sim_edge(&c->tap[i], tms, i ? outs[i - 1] : tdi);
	return tdo;
}

#endif
