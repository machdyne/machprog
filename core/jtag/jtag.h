/*
 * jtag: the TAP controller, scans, chain detection and known parts, on
 * any bus/mp_jtag.h port. Portable C99, freestanding: no allocation, no
 * stdio. See docs/jtag.md.
 */

#ifndef JTAG_H
#define JTAG_H

#include <stdint.h>
#include "mp_jtag.h"

/* the 16 TAP states (IEEE 1149.1) */
enum jtag_state {
	JTAG_RESET, JTAG_IDLE,
	JTAG_DRSELECT, JTAG_DRCAPTURE, JTAG_DRSHIFT, JTAG_DREXIT1,
	JTAG_DRPAUSE, JTAG_DREXIT2, JTAG_DRUPDATE,
	JTAG_IRSELECT, JTAG_IRCAPTURE, JTAG_IRSHIFT, JTAG_IREXIT1,
	JTAG_IRPAUSE, JTAG_IREXIT2, JTAG_IRUPDATE,
	JTAG_NSTATES
};

/* errors beyond MP_JTAG_* */
#define JTAG_E_STATE    -10     /* not a state this operation can end in */
#define JTAG_E_NOCHAIN  -11     /* TDO stuck: no chain, or a broken one */
#define JTAG_E_TOOMANY  -12     /* more devices than the caller has room for */

struct jtag {
	const struct mp_jtag *bus;
	int state;              /* where the TAP is; -1: unknown (reset first) */
	uint32_t cycles;        /* TCK cycles so far (statistics) */
};

void jtag_init(struct jtag *j, const struct mp_jtag *bus);

/* the next state from s with tms */
int jtag_next(int s, int tms);
/* the TMS path from a to b (LSB first) and its length (0 to 7); a stable
 * state (RESET, IDLE, the pauses) to itself is 0 */
int jtag_path(int a, int b, uint8_t *tms);
const char *jtag_state_name(int s);
/* "IDLE", "DRPAUSE", ... (the SVF names, any case) to a state, or -1 */
int jtag_state_parse(const char *name, int len);

/* five TMS 1 cycles and one TMS 0: Run-Test/Idle, from anywhere */
int jtag_reset(struct jtag *j);
int jtag_goto(struct jtag *j, int state);
/* count cycles in the current state, which must be stable (TMS 1 in
 * RESET, 0 in the others) */
int jtag_run(struct jtag *j, uint32_t count);

/* An IR (ir 1) or DR scan of n bits: TDI from tdi (NULL: all tdi_level),
 * TDO into tdo (NULL: not read); ends in end (IDLE, a pause, RESET). */
int jtag_scan(struct jtag *j, int ir, const uint8_t *tdi, int tdi_level,
              uint8_t *tdo, uint32_t n, int end);

/* ---- the chain ---- */

struct jtag_part {
	uint32_t id, mask;
	uint8_t irlen;
	const char *name;
};

struct jtag_dev {
	uint32_t idcode;        /* 0: in BYPASS after reset (no IDCODE) */
	int irlen;              /* 0: unknown */
	const struct jtag_part *part;   /* NULL: not in the table */
};

/* the devices, the one nearest TDO first (the order the bits come out,
 * and the order OpenOCD declares TAPs in); *ir_total: the sum of the IR
 * lengths (from the IR scan), and each irlen where it can tell. Leaves
 * the TAP in IDLE with every device in BYPASS. */
int jtag_chain(struct jtag *j, struct jtag_dev *devs, int max, int *ndev, int *ir_total);

const struct jtag_part *jtag_part_find(uint32_t idcode);
/* the JEDEC manufacturer of an IDCODE, or NULL */
const char *jtag_vendor(uint32_t idcode);

#endif
