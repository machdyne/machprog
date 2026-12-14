/*
 * jtagcmds: JTAG by bit-banging. See jtagcmds.h.
 */

#include <string.h>
#include "mpproto.h"
#include "jtagcmds.h"

#define TICK_EVERY  4096

static uint8_t on;
static uint16_t khz;

int jtagcmd_is_on(void) { return on; }

void jtagcmd_off(void)
{
	if (!on) return;
	uint16_t k = 0;
	jtagh_enable(0, &k);
	on = 0;
}

static uint8_t jt_config(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen != MP_JC_LEN || in[MP_JC_ON] > 1) return MP_ST_BAD_ARG;
	if (in[MP_JC_ON]) {
		if (!jtagcmd_claim()) return MP_ST_UNSUPPORTED;
		khz = (uint16_t)(in[MP_JC_KHZ] | in[MP_JC_KHZ + 1] << 8);
		jtagh_enable(1, &khz);
		on = 1;
	} else {
		jtagcmd_off();
	}
	out[0] = on;
	out[1] = (uint8_t)khz;
	out[2] = (uint8_t)(khz >> 8);
	*outlen = 3;
	return MP_ST_OK;
}

static int bit(const uint8_t *v, unsigned i) { return (v[i >> 3] >> (i & 7)) & 1; }

static uint8_t jt_shift(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < MP_JS_HDR) return MP_ST_BAD_ARG;
	uint8_t f = in[0];
	unsigned n = in[1] | (unsigned)in[2] << 8;
	unsigned nb = (n + 7) / 8;
	unsigned vecs = !!(f & MP_JS_TMS) + !(f & MP_JS_TDI_CONST);
	if (n == 0 || n > (vecs == 2 ? MP_JS_MAX_BITS2 : MP_JS_MAX_BITS1) || f & ~0x1fu ||
	    inlen != MP_JS_HDR + vecs * nb)
		return MP_ST_BAD_ARG;
	if (!on) {
		out[0] = MP_JT_OFF;
		*outlen = 1;
		return MP_ST_OK;
	}
	const uint8_t *tms = (f & MP_JS_TMS) ? in + MP_JS_HDR : 0;
	const uint8_t *tdi = (f & MP_JS_TDI_CONST) ? 0 : in + MP_JS_HDR + (tms ? nb : 0);
	int tdi_c = !!(f & MP_JS_TDI_ONE);
	uint8_t *tdo = out + 1;
	memset(tdo, 0, nb);
	for (unsigned i = 0; i < n; i++) {
		int m = tms ? bit(tms, i) : 0;
		if (i == n - 1 && (f & MP_JS_LAST_TMS)) m = 1;
		int d = jtagh_cycle(m, tdi ? bit(tdi, i) : tdi_c);
		if (d) tdo[i >> 3] |= (uint8_t)(1u << (i & 7));
	}
	out[0] = MP_JT_OK;
	*outlen = (uint8_t)(1 + ((f & MP_JS_TDO) ? nb : 0));
	return MP_ST_OK;
}

static uint8_t jt_clock(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen != 6 || in[0] > 1 || in[1] > 1) return MP_ST_BAD_ARG;
	uint32_t count = in[2] | (uint32_t)in[3] << 8 | (uint32_t)in[4] << 16 | (uint32_t)in[5] << 24;
	if (count > MP_JCLK_MAX) return MP_ST_BAD_ARG;
	*outlen = 1;
	if (!on) {
		out[0] = MP_JT_OFF;
		return MP_ST_OK;
	}
	for (uint32_t i = 0; i < count; i++) {
		jtagh_cycle(in[0], in[1]);
		if ((i % TICK_EVERY) == TICK_EVERY - 1) jtagh_tick();
	}
	out[0] = MP_JT_OK;
	return MP_ST_OK;
}

int jtagcmd_handle(uint8_t cmd, const uint8_t *in, uint8_t inlen,
                   uint8_t *out, uint8_t *outlen, uint8_t *status)
{
	switch (cmd) {
	case MP_CMD_JTAG_CONFIG: *status = jt_config(in, inlen, out, outlen); return 1;
	case MP_CMD_JTAG_SHIFT:  *status = jt_shift(in, inlen, out, outlen); return 1;
	case MP_CMD_JTAG_CLOCK:  *status = jt_clock(in, inlen, out, outlen); return 1;
	default: return 0;
	}
}
