/*
 * jtag: the TAP controller, scans, chain detection and known parts.
 * See jtag.h.
 */

#include "jtag.h"

static const uint8_t next_tab[JTAG_NSTATES][2] = {
	[JTAG_RESET]     = { JTAG_IDLE,      JTAG_RESET },
	[JTAG_IDLE]      = { JTAG_IDLE,      JTAG_DRSELECT },
	[JTAG_DRSELECT]  = { JTAG_DRCAPTURE, JTAG_IRSELECT },
	[JTAG_DRCAPTURE] = { JTAG_DRSHIFT,   JTAG_DREXIT1 },
	[JTAG_DRSHIFT]   = { JTAG_DRSHIFT,   JTAG_DREXIT1 },
	[JTAG_DREXIT1]   = { JTAG_DRPAUSE,   JTAG_DRUPDATE },
	[JTAG_DRPAUSE]   = { JTAG_DRPAUSE,   JTAG_DREXIT2 },
	[JTAG_DREXIT2]   = { JTAG_DRSHIFT,   JTAG_DRUPDATE },
	[JTAG_DRUPDATE]  = { JTAG_IDLE,      JTAG_DRSELECT },
	[JTAG_IRSELECT]  = { JTAG_IRCAPTURE, JTAG_RESET },
	[JTAG_IRCAPTURE] = { JTAG_IRSHIFT,   JTAG_IREXIT1 },
	[JTAG_IRSHIFT]   = { JTAG_IRSHIFT,   JTAG_IREXIT1 },
	[JTAG_IREXIT1]   = { JTAG_IRPAUSE,   JTAG_IRUPDATE },
	[JTAG_IRPAUSE]   = { JTAG_IRPAUSE,   JTAG_IREXIT2 },
	[JTAG_IREXIT2]   = { JTAG_IRSHIFT,   JTAG_IRUPDATE },
	[JTAG_IRUPDATE]  = { JTAG_IDLE,      JTAG_DRSELECT },
};

static const char *const names[JTAG_NSTATES] = {
	"RESET", "IDLE", "DRSELECT", "DRCAPTURE", "DRSHIFT", "DREXIT1", "DRPAUSE",
	"DREXIT2", "DRUPDATE", "IRSELECT", "IRCAPTURE", "IRSHIFT", "IREXIT1",
	"IRPAUSE", "IREXIT2", "IRUPDATE",
};

int jtag_next(int s, int tms) { return next_tab[s][tms ? 1 : 0]; }

const char *jtag_state_name(int s)
{
	return (s >= 0 && s < JTAG_NSTATES) ? names[s] : "?";
}

static int upper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }

int jtag_state_parse(const char *name, int len)
{
	for (int s = 0; s < JTAG_NSTATES; s++) {
		const char *n = names[s];
		int i = 0;
		while (i < len && n[i] && upper(name[i]) == n[i]) i++;
		if (i == len && !n[i]) return s;
	}
	return -1;
}

/* breadth first over the 16 states: the shortest path */
int jtag_path(int a, int b, uint8_t *tms)
{
	tms[0] = 0;
	if (a == b) return 0;
	int8_t from[JTAG_NSTATES];
	uint8_t via[JTAG_NSTATES];
	int queue[JTAG_NSTATES], qh = 0, qt = 0;
	for (int s = 0; s < JTAG_NSTATES; s++) from[s] = -1;
	from[a] = (int8_t)a;
	queue[qt++] = a;
	while (qh < qt) {
		int s = queue[qh++];
		if (s == b) break;
		for (int t = 0; t < 2; t++) {
			int n = next_tab[s][t];
			if (from[n] >= 0) continue;
			from[n] = (int8_t)s;
			via[n] = (uint8_t)t;
			queue[qt++] = n;
		}
	}
	uint8_t rev[JTAG_NSTATES];
	int len = 0;
	for (int s = b; s != a; s = from[s]) rev[len++] = via[s];
	for (int i = 0; i < len; i++)
		if (rev[len - 1 - i]) tms[0] |= (uint8_t)(1u << i);
	return len;
}

void jtag_init(struct jtag *j, const struct mp_jtag *bus)
{
	j->bus = bus;
	j->state = -1;
	j->cycles = 0;
}

static int tms_bits(struct jtag *j, uint8_t tms, int n)
{
	if (!n) return MP_JTAG_OK;
	j->cycles += (uint32_t)n;
	return j->bus->shift(j->bus->ctx, &tms, 0, 1, 0, (uint32_t)n, 0);
}

int jtag_reset(struct jtag *j)
{
	int r = tms_bits(j, 0x1f, 6);       /* 11111 0 */
	j->state = r ? -1 : JTAG_IDLE;
	return r;
}

int jtag_goto(struct jtag *j, int state)
{
	if (j->state < 0) {
		int r = jtag_reset(j);
		if (r) return r;
	}
	uint8_t tms;
	int n = jtag_path(j->state, state, &tms);
	int r = tms_bits(j, tms, n);
	j->state = r ? -1 : state;
	return r;
}

static int stable(int s)
{
	return s == JTAG_RESET || s == JTAG_IDLE || s == JTAG_DRPAUSE || s == JTAG_IRPAUSE;
}

int jtag_run(struct jtag *j, uint32_t count)
{
	if (j->state < 0 || !stable(j->state)) return JTAG_E_STATE;
	int tms = j->state == JTAG_RESET;
	j->cycles += count;
	if (j->bus->clock) return j->bus->clock(j->bus->ctx, tms, 1, count);
	uint8_t v[32];
	for (int i = 0; i < 32; i++) v[i] = tms ? 0xff : 0;
	while (count) {
		uint32_t k = count > 256 ? 256 : count;
		int r = j->bus->shift(j->bus->ctx, v, 0, 1, 0, k, 0);
		if (r) return r;
		count -= k;
	}
	return MP_JTAG_OK;
}

int jtag_scan(struct jtag *j, int ir, const uint8_t *tdi, int tdi_level,
              uint8_t *tdo, uint32_t n, int end)
{
	if (!stable(end)) return JTAG_E_STATE;
	if (n == 0) return jtag_goto(j, end);
	int r = jtag_goto(j, ir ? JTAG_IRSHIFT : JTAG_DRSHIFT);
	if (r) return r;
	j->cycles += n;
	r = j->bus->shift(j->bus->ctx, 0, tdi, tdi_level, tdo, n, 1);
	if (r) { j->state = -1; return r; }
	j->state = ir ? JTAG_IREXIT1 : JTAG_DREXIT1;
	return jtag_goto(j, end);
}

/* ---- the chain ---- */

static int getbit(const uint8_t *v, uint32_t i) { return (v[i >> 3] >> (i & 7)) & 1; }

#define CHAIN_MAX_DEV   32
#define IR_MAX          (CHAIN_MAX_DEV * 32)

int jtag_chain(struct jtag *j, struct jtag_dev *devs, int max, int *ndev, int *ir_total)
{
	uint8_t v[(CHAIN_MAX_DEV + 1) * 4 * 2];
	*ndev = 0;
	*ir_total = 0;
	if (max > CHAIN_MAX_DEV) max = CHAIN_MAX_DEV;

	/* 1. after a reset every device has IDCODE (32 bits, bit 0 set) or
	 * BYPASS (one 0 bit) in its DR; shift ones in and read until 32 ones
	 * in a row come out: the ones shifted in */
	int r = jtag_reset(j);
	if (r) return r;
	uint32_t nbits = (uint32_t)(max + 1) * 32;
	r = jtag_scan(j, 0, 0, 1, v, nbits, JTAG_IDLE);
	if (r) return r;
	uint32_t pos = 0;
	int n = 0;
	for (;;) {
		if (pos + 32 > nbits) return n >= max ? JTAG_E_TOOMANY : JTAG_E_NOCHAIN;
		if (!getbit(v, pos)) {
			/* TDO stuck low reads as a chain of devices in BYPASS */
			if (n >= max) return pos == (uint32_t)n ? JTAG_E_NOCHAIN : JTAG_E_TOOMANY;
			devs[n].idcode = 0; devs[n].irlen = 0; devs[n].part = 0;
			n++; pos++;
			continue;
		}
		uint32_t id = 0;
		for (int i = 0; i < 32; i++) id |= (uint32_t)getbit(v, pos + i) << i;
		if (id == 0xffffffffu) break;
		if (n >= max) return JTAG_E_TOOMANY;
		devs[n].idcode = id;
		devs[n].part = jtag_part_find(id);
		devs[n].irlen = devs[n].part ? devs[n].part->irlen : 0;
		n++; pos += 32;
	}
	if (n == 0) return JTAG_E_NOCHAIN;   /* TDO stuck high, or TDI to TDO direct */

	/* 2. the IR length in total: fill every IR with ones, then shift a 0
	 * and ones: the 0 comes out after ir_total bits (IRs full of ones:
	 * BYPASS in every device) */
	uint32_t irn = IR_MAX;
	r = jtag_scan(j, 1, 0, 1, 0, irn, JTAG_IRPAUSE);
	if (r) return r;
	uint8_t w[IR_MAX / 8];
	for (unsigned i = 0; i < sizeof(w); i++) w[i] = 0xff;
	w[0] = 0xfe;
	r = jtag_scan(j, 1, w, 1, w, irn, JTAG_IDLE);
	if (r) return r;
	int total = -1;
	for (uint32_t i = 0; i < irn; i++)
		if (!getbit(w, i)) { total = (int)i; break; }
	if (total <= 0) return JTAG_E_NOCHAIN;
	*ir_total = total;

	/* each device's IR length: from the table, and the one left over */
	int known = 0, unknown = -1, nunknown = 0;
	for (int i = 0; i < n; i++) {
		if (devs[i].irlen) known += devs[i].irlen;
		else { unknown = i; nunknown++; }
	}
	if (nunknown == 1 && total > known) devs[unknown].irlen = total - known;

	*ndev = n;
	return MP_JTAG_OK;
}

/* ---- known parts ---- */

static const struct jtag_part parts[] = {
	/* Lattice ECP5 (IR 8) */
	{ 0x21111043, 0xffffffff, 8, "LFE5U-12F" },
	{ 0x41111043, 0xffffffff, 8, "LFE5U-25F" },
	{ 0x41112043, 0xffffffff, 8, "LFE5U-45F" },
	{ 0x41113043, 0xffffffff, 8, "LFE5U-85F" },
	{ 0x01111043, 0xffffffff, 8, "LFE5UM-25F" },
	{ 0x01112043, 0xffffffff, 8, "LFE5UM-45F" },
	{ 0x01113043, 0xffffffff, 8, "LFE5UM-85F" },
	{ 0x81111043, 0xffffffff, 8, "LFE5UM5G-25F" },
	{ 0x81112043, 0xffffffff, 8, "LFE5UM5G-45F" },
	{ 0x81113043, 0xffffffff, 8, "LFE5UM5G-85F" },
	/* Xilinx Artix-7 (IR 6; bits 31:28 are the silicon revision) */
	{ 0x0362D093, 0x0fffffff, 6, "XC7A35T" },
	{ 0x0362C093, 0x0fffffff, 6, "XC7A50T" },
	{ 0x03631093, 0x0fffffff, 6, "XC7A100T" },
	{ 0x03636093, 0x0fffffff, 6, "XC7A200T" },
};

const struct jtag_part *jtag_part_find(uint32_t idcode)
{
	for (unsigned i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
		if ((idcode & parts[i].mask) == parts[i].id) return &parts[i];
	return 0;
}

const char *jtag_vendor(uint32_t idcode)
{
	switch ((idcode >> 1) & 0x7ff) {
	case 0x021: return "Lattice";
	case 0x049: return "Xilinx";
	case 0x06e: return "Altera";
	case 0x23b: return "ARM";
	case 0x40d: return "Gowin";
	case 0x01f: return "Microchip (Atmel)";
	case 0x015: return "NXP (Philips)";
	case 0x020: return "STMicroelectronics";
	default: return 0;
	}
}
