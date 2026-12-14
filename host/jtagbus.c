/*
 * jtagbus: bus/mp_jtag.h over a USB programmer. See jtagbus.h.
 */

#include <string.h>
#include "mpproto.h"
#include "jtagbus.h"

static int config(struct mp_client *cl, int on, unsigned khz, unsigned *got)
{
	uint8_t in[MP_JC_LEN] = { (uint8_t)on, (uint8_t)khz, (uint8_t)(khz >> 8) }, out[8];
	int n = 0;
	int st = mp_cmd(cl, MP_CMD_JTAG_CONFIG, in, sizeof(in), out, sizeof(out), &n, 2000);
	if (st == MP_ST_OK && n < MP_JC_LEN) st = MP_ST_BAD_FRAME;
	if (st == MP_ST_OK && got) *got = (unsigned)(out[1] | out[2] << 8);
	return st;
}

int jtagbus_on(struct mp_client *cl, unsigned khz, unsigned *got)
{
	if (khz > 0xffff) khz = 0xffff;
	return config(cl, 1, khz, got);
}

int jtagbus_off(struct mp_client *cl) { return config(cl, 0, 0, NULL); }

/* a result byte to MP_JTAG_* */
static int result(struct jtagbus *jb, int st, const uint8_t *out, int n)
{
	if (st != MP_ST_OK) { jb->last_status = st; return MP_JTAG_E_IO; }
	if (n < 1) { jb->last_status = MP_ST_BAD_FRAME; return MP_JTAG_E_IO; }
	if (out[0] == MP_JT_OFF) { jb->last_result = out[0]; return MP_JTAG_E_OFF; }
	if (out[0] != MP_JT_OK) { jb->last_result = out[0]; return MP_JTAG_E_IO; }
	return MP_JTAG_OK;
}

static int shift(void *ctx, const uint8_t *tms, const uint8_t *tdi, int tdi_level,
                 uint8_t *tdo, uint32_t n, int last_tms)
{
	struct jtagbus *jb = ctx;
	int vecs = (tms != NULL) + (tdi != NULL);
	uint32_t chunk = vecs == 2 ? MP_JS_MAX_BITS2 : MP_JS_MAX_BITS1;   /* multiples of 8 */
	for (uint32_t off = 0; off < n; off += chunk) {
		uint32_t k = n - off < chunk ? n - off : chunk;
		uint32_t nb = (k + 7) / 8, o = off / 8;
		uint8_t in[MP_PAYLOAD_MAX], out[MP_PAYLOAD_MAX];
		uint8_t f = 0;
		int len = MP_JS_HDR;
		if (tms) { f |= MP_JS_TMS; memcpy(in + len, tms + o, nb); len += nb; }
		if (tdi) { memcpy(in + len, tdi + o, nb); len += nb; }
		else f |= MP_JS_TDI_CONST | (tdi_level ? MP_JS_TDI_ONE : 0);
		if (tdo) f |= MP_JS_TDO;
		if (last_tms && off + k == n) f |= MP_JS_LAST_TMS;
		/* the bits past the end of a partial byte: zeros, not the caller's next bits */
		if (k & 7) {
			uint8_t m = (uint8_t)((1u << (k & 7)) - 1);
			if (tms) in[MP_JS_HDR + nb - 1] &= m;
			if (tdi) in[len - 1] &= m;
		}
		in[0] = f; in[1] = (uint8_t)k; in[2] = (uint8_t)(k >> 8);
		int rn = 0;
		int st = mp_cmd(jb->cl, MP_CMD_JTAG_SHIFT, in, len, out, sizeof(out), &rn, 2000);
		int r = result(jb, st, out, rn);
		if (r) return r;
		if (tdo) {
			if (rn != 1 + (int)nb) { jb->last_status = MP_ST_BAD_FRAME; return MP_JTAG_E_IO; }
			memcpy(tdo + o, out + 1, nb);
		}
		jb->shifts++;
		jb->bits += k;
	}
	return MP_JTAG_OK;
}

/* each request at most about a quarter of a second of clocking */
static int clock_(void *ctx, int tms, int tdi, uint32_t count)
{
	struct jtagbus *jb = ctx;
	uint32_t khz = jb->khz ? jb->khz : 1;
	uint32_t per = khz * 250u;
	if (per < 1000) per = 1000;
	if (per > MP_JCLK_MAX) per = MP_JCLK_MAX;
	while (count) {
		uint32_t k = count < per ? count : per;
		uint8_t in[6] = { (uint8_t)!!tms, (uint8_t)!!tdi, (uint8_t)k, (uint8_t)(k >> 8),
		                  (uint8_t)(k >> 16), (uint8_t)(k >> 24) }, out[4];
		int rn = 0;
		unsigned ms = 2000 + k / khz;
		int st = mp_cmd(jb->cl, MP_CMD_JTAG_CLOCK, in, 6, out, sizeof(out), &rn, ms);
		int r = result(jb, st, out, rn);
		if (r) return r;
		jb->clocks++;
		count -= k;
	}
	return MP_JTAG_OK;
}

void jtagbus_init(struct jtagbus *jb, struct mp_jtag *bus, struct mp_client *cl, unsigned khz)
{
	memset(jb, 0, sizeof(*jb));
	jb->cl = cl;
	jb->khz = khz;
	memset(bus, 0, sizeof(*bus));
	bus->ctx = jb;
	bus->shift = shift;
	bus->clock = clock_;
	bus->khz = khz;
}
