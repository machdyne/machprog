/*
 * mmodbus: bus/mp_spi.h over a USB programmer. See mmodbus.h.
 */

#include <string.h>
#include "mpproto.h"
#include "mmodbus.h"
#include "mmod.h"

static int failed(struct mmodbus *mb, int st, int result)
{
	mb->last_status = st;
	mb->last_result = result;
	if (st == MP_ST_OK && result == MP_SPI_TIMEOUT) return MP_SPI_E_TIMEOUT;
	if (st == MP_ST_OK && result == MP_SPI_NO_WEL) return MP_SPI_E_NOWEL;
	return MP_SPI_E_IO;
}

static int xfer(void *ctx, int dev, const uint8_t *w, uint32_t wn, uint8_t *r, uint32_t rn,
                unsigned flags)
{
	struct mmodbus *mb = ctx;
	uint8_t in[MP_PAYLOAD_MAX], out[MP_PAYLOAD_MAX];
	int n = 0;
	if (wn > MP_SPI_WMAX || rn > MP_SPI_RMAX) return MP_SPI_E_RANGE;
	in[0] = (uint8_t)dev;
	in[1] = (uint8_t)((flags & MP_SPI_KEEP ? MP_SPI_F_KEEP : 0) |
	                  (flags & MP_SPI_PULLDOWN ? MP_SPI_F_PULLDOWN : 0));
	in[2] = (uint8_t)rn;
	if (wn) memcpy(in + 3, w, wn);
	mb->xfers++;
	int st = mp_cmd(mb->cl, MP_CMD_SPI_XFER, in, 3 + (int)wn, out, sizeof(out), &n, 2000);
	if (st != MP_ST_OK || n < 1 || out[0] != MP_SPI_OK || n != 1 + (int)rn)
		return failed(mb, st, n >= 1 ? out[0] : -1);
	if (rn) memcpy(r, out + 1, rn);
	return MP_SPI_OK;
}

static int op(void *ctx, int dev, const struct mp_spi_op *o, uint32_t addr,
              const uint8_t *data, uint32_t n)
{
	struct mmodbus *mb = ctx;
	uint8_t in[MP_PAYLOAD_MAX], out[MP_PAYLOAD_MAX];
	int len = 0, st;
	if (n > MP_SPI_BUF) return MP_SPI_E_RANGE;

	/* the data: the tail rides in the SPI_OP request, the rest is loaded */
	uint32_t tail = n > MP_SO_DATA_MAX ? MP_SO_DATA_MAX : n, head = n - tail;
	for (int attempt = 0; attempt < 2; attempt++) {
		for (uint32_t off = 0; off < head; ) {
			uint32_t c = head - off > MP_SPI_LOAD_MAX ? MP_SPI_LOAD_MAX : head - off;
			mp_put16(in, (uint16_t)off);
			memcpy(in + 2, data + off, c);
			mb->loads++;
			st = mp_cmd(mb->cl, MP_CMD_SPI_LOAD, in, 2 + (int)c, out, sizeof(out), &len, 2000);
			if (st != MP_ST_OK || len < 1 || out[0] != MP_SPI_OK)
				return failed(mb, st, len >= 1 ? out[0] : -1);
			off += c;
		}
		memset(in, 0, MP_SO_HDR);
		in[MP_SO_DEV] = (uint8_t)dev;
		in[MP_SO_FLAGS] = (uint8_t)((o->wren ? MP_OP_WREN : 0) | (o->poll ? MP_OP_POLL : 0) |
		                            (o->wren && o->check_wel ? MP_OP_CHECK_WEL : 0));
		in[MP_SO_WREN_CMD] = o->wren;
		in[MP_SO_CMD] = o->cmd;
		in[MP_SO_ADDR_BYTES] = o->addr_bytes;
		in[MP_SO_POLL_CMD] = o->status_cmd;
		in[MP_SO_BUSY_MASK] = o->busy_mask;
		mp_put32(in + MP_SO_TIMEOUT_MS, o->timeout_ms);
		mp_put32(in + MP_SO_ADDR, addr);
		mp_put16(in + MP_SO_LEN, (uint16_t)n);
		mp_put32(in + MP_SO_CRC, n ? mmod_crc32(0, data, n) : 0);
		int inlen = MP_SO_HDR;
		if (tail) {
			mp_put16(in + MP_SO_HDR, (uint16_t)head);
			memcpy(in + MP_SO_HDR + 2, data + head, tail);
			inlen += 2 + (int)tail;
		}
		mb->ops++;
		st = mp_cmd(mb->cl, MP_CMD_SPI_OP, in, inlen, out, sizeof(out), &len,
		            o->timeout_ms + 3000);
		if (st != MP_ST_OK || len < 1) return failed(mb, st, -1);
		if (out[0] == MP_SPI_BAD_BUFFER && attempt == 0) continue;   /* load again */
		if (out[0] != MP_SPI_OK) return failed(mb, st, out[0]);
		return MP_SPI_OK;
	}
	return failed(mb, MP_ST_OK, MP_SPI_BAD_BUFFER);
}

static int crc32(void *ctx, int dev, const struct mp_spi_read *rd, uint32_t addr,
                 uint32_t block, unsigned count, uint32_t *crcs)
{
	struct mmodbus *mb = ctx;
	uint8_t in[MP_SPI_CRC_REQ], out[MP_PAYLOAD_MAX];
	int len = 0;
	if (!count || count > MP_SPI_CRC_MAX) return MP_SPI_E_RANGE;
	in[0] = (uint8_t)dev;
	in[1] = rd->cmd;
	in[2] = rd->addr_bytes;
	in[3] = rd->dummy;
	mp_put32(in + 4, addr);
	mp_put32(in + 8, block);
	in[12] = (uint8_t)count;
	/* the programmer reads and CRCs about khz/8 bytes per ms at most, and
	 * less when its CPU is the limit: assume khz/32, and no more than 200 */
	uint64_t bytes = (uint64_t)block * count;
	unsigned per_ms = mb->khz / 32;
	if (per_ms > 200) per_ms = 200;
	if (!per_ms) per_ms = 1;
	unsigned tmo = (unsigned)(bytes / per_ms) + 3000;
	mb->crcs++;
	int st = mp_cmd(mb->cl, MP_CMD_SPI_CRC, in, sizeof(in), out, sizeof(out), &len, tmo);
	if (st != MP_ST_OK || len < 1 || out[0] != MP_SPI_OK || len != 1 + 4 * (int)count)
		return failed(mb, st, len >= 1 ? out[0] : -1);
	for (unsigned i = 0; i < count; i++) crcs[i] = mp_get32(out + 1 + 4 * i);
	return MP_SPI_OK;
}

void mmodbus_init(struct mmodbus *mb, struct mp_spi *bus, struct mp_client *cl,
                  unsigned khz, int engine)
{
	memset(mb, 0, sizeof(*mb));
	memset(bus, 0, sizeof(*bus));
	mb->cl = cl;
	mb->khz = khz;
	bus->ctx = mb;
	bus->xfer = xfer;
	bus->max_xfer = MP_SPI_WMAX;
	if (engine) {
		bus->op = op;
		bus->crc32 = crc32;
		bus->max_op = MP_SPI_BUF;
		bus->max_crc = MP_SPI_CRC_MAX;
	}
}

int mmodbus_on(struct mp_client *cl, unsigned khz, unsigned *got)
{
	if (khz > 0xffff) khz = 0xffff;
	uint8_t in[4] = { 1, 0, (uint8_t)khz, (uint8_t)(khz >> 8) }, out[8];
	int n = 0;
	int st = mp_cmd(cl, MP_CMD_SPI_CONFIG, in, 4, out, sizeof(out), &n, 2000);
	if (st == MP_ST_OK && got) *got = n >= 4 ? (unsigned)(out[2] | out[3] << 8) : 0;
	return st;
}

int mmodbus_off(struct mp_client *cl)
{
	uint8_t in[4] = { 0, 0, 0xe8, 0x03 }, out[8];
	int n = 0;
	return mp_cmd(cl, MP_CMD_SPI_CONFIG, in, 4, out, sizeof(out), &n, 2000);
}
