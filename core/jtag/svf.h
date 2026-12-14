/*
 * svf: plays Serial Vector Format files (the subset FPGA tools write:
 * ecppack --svf, Diamond, Vivado's write_svf via openFPGALoader...) on a
 * jtag.h TAP. Portable C99, freestanding: the caller gives the text and
 * a workspace.
 *
 * Supported: SIR, SDR, HIR, HDR, TIR, TDR (TDI, TDO, MASK, SMASK, with
 * the SVF rules for values carried over from the previous scan of the
 * same length), ENDIR, ENDDR, STATE, RUNTEST (cycles, times, MAXIMUM,
 * ENDSTATE), FREQUENCY, TRST (ignored: no TRST pin), comments (! and
 * //). Not supported: PIO, PIOMAP. TDO in HIR/HDR/TIR/TDR is not
 * checked. See docs/jtag.md.
 */

#ifndef SVF_H
#define SVF_H

#include <stddef.h>
#include <stdint.h>
#include "jtag.h"

#define SVF_HT_MAX      256     /* the longest header or trailer, in bits */

#define SVF_E_SYNTAX    -20     /* a statement it cannot read */
#define SVF_E_UNSUP     -21     /* a statement it does not support */
#define SVF_E_TOOLONG   -22     /* a scan longer than the workspace allows */
#define SVF_E_TDO       -23     /* TDO did not match */

struct svf_reg {
	uint32_t len;
	uint8_t *tdi, *mask;
};

struct svf {
	struct jtag *j;
	uint32_t max_bits;      /* the longest scan, header and trailer included */
	uint8_t *full_tdi, *full_exp, *full_mask, *full_tdo, *tmp;

	struct svf_reg reg[6];  /* HIR SIR TIR HDR SDR TDR */
	uint8_t ht[4][2][SVF_HT_MAX / 8];   /* the headers' and trailers' tdi, mask */

	int endir, enddr, run_state, run_end;
	double freq_hz;         /* the last FREQUENCY (0: none) */

	/* progress (optional): called after each statement */
	void (*progress)(void *ctx, size_t done, size_t total);
	void *progress_ctx;

	/* after an error */
	uint32_t line;          /* the line the failing statement starts on */
	const char *why;
	uint32_t fail_bit;      /* SVF_E_TDO: the first bit that differed */
	int fail_got, fail_want;

	/* statistics */
	uint32_t statements, scans, compares;
	uint64_t scan_bits, run_cycles;
};

/* the workspace for scans of up to max_bits (header and trailer
 * included); max_bits 4 times the file's length is always enough */
size_t svf_workspace(uint32_t max_bits);
void svf_init(struct svf *s, struct jtag *j, void *ws, uint32_t max_bits);
/* plays text; 0, or an error (MP_JTAG_*, JTAG_E_*, SVF_E_*) with line,
 * why and, for SVF_E_TDO, the bit */
int svf_run(struct svf *s, const char *text, size_t len);

#endif
