/*
 * spicmds: SPI on the 6-pin socket. See spicmds.h.
 *
 * The chip select rules. On an MMOD, SS low selects the memory. On an
 * MMOD-D, SS low selects device 0 and SS high device 1 (an inverter on
 * the module), so one device is always selected. Therefore:
 *   - SCK only moves inside spih_xfer (the hooks keep it at its idle
 *     level otherwise);
 *   - SS rests high: nothing selected on an MMOD; on an MMOD-D device 1
 *     selected but idle (no clock edges, so it does nothing);
 *   - a transaction on device 0: SS high -> low ... low -> high;
 *   - a transaction on device 1: SS high -> low -> high (the edge that
 *     selects device 1; device 0 sees a select with no clock) ... then
 *     high -> low (deselects device 1: a program or erase starts here)
 *     -> high (rest);
 *   so every transaction starts with a real select edge and ends with a
 *   real deselect edge, which SPI memories need.
 */

#include <string.h>
#include "mpproto.h"
#include "spicmds.h"

#define SS_GAP_US   1       /* chip select high/low time between transactions */

static uint8_t on, mode;
static uint16_t khz;
static int8_t kept = -1;    /* the device left selected (KEEP), or -1 */

static void begin(int dev)
{
	if (dev == 0) {
		spih_ss(0);
	} else {
		spih_ss(0);         /* device 0: selected, no clock */
		spih_delay_us(SS_GAP_US);
		spih_ss(1);         /* device 1: selected */
	}
	spih_delay_us(SS_GAP_US);
}

static void end(int dev)
{
	if (dev == 0) {
		spih_ss(1);
	} else {
		spih_ss(0);         /* device 1 deselected */
		spih_delay_us(SS_GAP_US);
		spih_ss(1);         /* rest */
	}
	spih_delay_us(SS_GAP_US);
	kept = -1;
}

int spicmd_is_on(void) { return on; }

void spicmd_off(void)
{
	if (!on) return;
	if (kept >= 0) end(kept);
	spih_miso_pull(0);
	spih_enable(0, 0, &khz);
	on = 0;
}

static uint8_t cmd_config(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < 4 || in[0] > 1 || in[1] > 3) return MP_ST_BAD_ARG;
	uint16_t want = mp_get16(in + 2);
	if (!want) return MP_ST_BAD_ARG;
	spicmd_off();
	if (in[0]) {
		if (!spicmd_claim()) return MP_ST_NO_POWER;
		mode = in[1];
		khz = want;
		spih_ss(1);                 /* rest: high, before the pins drive */
		spih_enable(1, mode, &khz);
		spih_miso_pull(0);
		spih_delay_us(SS_GAP_US);
		on = 1;
	}
	out[0] = on;
	out[1] = mode;
	mp_put16(out + 2, on ? khz : 0);
	*outlen = 4;
	return MP_ST_OK;
}

static uint8_t cmd_xfer(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < 3 || in[0] > 1 || in[2] > MP_SPI_RMAX) return MP_ST_BAD_ARG;
	int dev = in[0], flags = in[1], rlen = in[2], wlen = inlen - 3;
	if (!on) {
		out[0] = MP_SPI_OFF;
		*outlen = 1;
		return MP_ST_OK;
	}
	if (kept >= 0 && kept != dev) end(kept);
	if (kept < 0) begin(dev);
	if (flags & MP_SPI_F_PULLDOWN) spih_miso_pull(1);
	if (wlen) spih_xfer(in + 3, 0, wlen);
	if (rlen) spih_xfer(0, out + 1, rlen);
	if (flags & MP_SPI_F_PULLDOWN) spih_miso_pull(0);
	if (flags & MP_SPI_F_KEEP) kept = (int8_t)dev;
	else end(dev);
	out[0] = MP_SPI_OK;
	*outlen = (uint8_t)(1 + rlen);
	return MP_ST_OK;
}

/* ---- the MMOD engine ---- */

static uint8_t buf[MP_SPI_BUF];

/* CRC-32 as zlib's, four bits at a time (a 64-byte table) */
static const uint32_t crc_nib[16] = {
	0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4,
	0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
	0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C
};

static uint32_t crc_update(uint32_t crc, const uint8_t *p, uint32_t n)
{
	crc = ~crc;
	while (n--) {
		crc ^= *p++;
		crc = (crc >> 4) ^ crc_nib[crc & 15];
		crc = (crc >> 4) ^ crc_nib[crc & 15];
	}
	return ~crc;
}

/* cmd and n address bytes, most significant first */
static void send_cmd_addr(uint8_t cmd, uint32_t addr, int n)
{
	uint8_t h[5];
	h[0] = cmd;
	for (int i = 0; i < n; i++) h[1 + i] = (uint8_t)(addr >> (8 * (n - 1 - i)));
	spih_xfer(h, 0, 1 + n);
}

static uint8_t read_status(int dev, uint8_t poll_cmd)
{
	uint8_t s;
	begin(dev);
	spih_xfer(&poll_cmd, 0, 1);
	spih_xfer(0, &s, 1);
	end(dev);
	return s;
}

static uint8_t load(const uint8_t *in, uint8_t inlen)
{
	if (inlen < 2) return 0;
	uint16_t off = mp_get16(in);
	uint8_t n = (uint8_t)(inlen - 2);
	if (off + n > MP_SPI_BUF) return 0;
	memcpy(buf + off, in + 2, n);
	return 1;
}

static uint8_t cmd_load(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (!load(in, inlen)) return MP_ST_BAD_ARG;
	out[0] = MP_SPI_OK;
	*outlen = 1;
	return MP_ST_OK;
}

static uint8_t cmd_op(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < MP_SO_HDR || in[MP_SO_DEV] > 1 || in[MP_SO_ADDR_BYTES] > 4)
		return MP_ST_BAD_ARG;
	int dev = in[MP_SO_DEV];
	uint8_t flags = in[MP_SO_FLAGS], poll = in[MP_SO_POLL_CMD], mask = in[MP_SO_BUSY_MASK];
	uint16_t len = mp_get16(in + MP_SO_LEN);
	if (len > MP_SPI_BUF) return MP_ST_BAD_ARG;
	if (inlen > MP_SO_HDR && !load(in + MP_SO_HDR, (uint8_t)(inlen - MP_SO_HDR)))
		return MP_ST_BAD_ARG;
	*outlen = 6;
	out[1] = 0;
	mp_put32(out + 2, 0);
	if (!on) {
		out[0] = MP_SPI_OFF;
		return MP_ST_OK;
	}
	if (len && crc_update(0, buf, len) != mp_get32(in + MP_SO_CRC)) {
		out[0] = MP_SPI_BAD_BUFFER;
		return MP_ST_OK;
	}
	if (kept >= 0) end(kept);

	if (flags & MP_OP_WREN) {
		begin(dev);
		spih_xfer(in + MP_SO_WREN_CMD, 0, 1);
		end(dev);
		if (flags & MP_OP_CHECK_WEL) {
			out[1] = read_status(dev, poll);
			if (!(out[1] & 0x02)) {
				out[0] = MP_SPI_NO_WEL;
				return MP_ST_OK;
			}
		}
	}
	begin(dev);
	send_cmd_addr(in[MP_SO_CMD], mp_get32(in + MP_SO_ADDR), in[MP_SO_ADDR_BYTES]);
	if (len) spih_xfer(buf, 0, len);
	end(dev);                       /* a program or an erase starts here */

	out[0] = MP_SPI_OK;
	if (flags & MP_OP_POLL) {
		uint32_t t0 = spih_ms(), tmo = mp_get32(in + MP_SO_TIMEOUT_MS), t;
		for (;;) {
			out[1] = read_status(dev, poll);
			t = spih_ms() - t0;
			if (!(out[1] & mask)) break;
			if (t > tmo) {
				out[0] = MP_SPI_TIMEOUT;
				break;
			}
		}
		mp_put32(out + 2, t);
	}
	return MP_ST_OK;
}

static uint8_t cmd_crc(const uint8_t *in, uint8_t inlen, uint8_t *out, uint8_t *outlen)
{
	if (inlen < MP_SPI_CRC_REQ || in[0] > 1 || in[2] > 4 || in[3] > 8 ||
	    !in[12] || in[12] > MP_SPI_CRC_MAX)
		return MP_ST_BAD_ARG;
	int dev = in[0], count = in[12];
	uint32_t addr = mp_get32(in + 4), block = mp_get32(in + 8);
	*outlen = 1;
	if (!on) {
		out[0] = MP_SPI_OFF;
		return MP_ST_OK;
	}
	if (kept >= 0) end(kept);
	uint32_t since = 0;
	for (int i = 0; i < count; i++) {
		uint8_t b[32];
		uint32_t crc = 0, left = block;
		begin(dev);
		send_cmd_addr(in[1], addr, in[2]);
		if (in[3]) spih_xfer(0, 0, in[3]);
		while (left) {
			uint32_t n = left > sizeof(b) ? sizeof(b) : left;
			spih_xfer(0, b, (int)n);
			crc = crc_update(crc, b, n);
			left -= n;
			if ((since += n) >= 4096) {
				spih_ms();      /* the watchdog, the LED */
				since = 0;
			}
		}
		end(dev);
		spih_ms();              /* the watchdog, also between small blocks */
		mp_put32(out + 1 + 4 * i, crc);
		addr += block;
	}
	out[0] = MP_SPI_OK;
	*outlen = (uint8_t)(1 + 4 * count);
	return MP_ST_OK;
}

int spicmd_handle(uint8_t cmd, const uint8_t *in, uint8_t inlen,
                  uint8_t *out, uint8_t *outlen, uint8_t *status)
{
	if (cmd == MP_CMD_SPI_CONFIG) *status = cmd_config(in, inlen, out, outlen);
	else if (cmd == MP_CMD_SPI_XFER) *status = cmd_xfer(in, inlen, out, outlen);
	else if (cmd == MP_CMD_SPI_LOAD) *status = cmd_load(in, inlen, out, outlen);
	else if (cmd == MP_CMD_SPI_OP) *status = cmd_op(in, inlen, out, outlen);
	else if (cmd == MP_CMD_SPI_CRC) *status = cmd_crc(in, inlen, out, outlen);
	else return 0;
	return 1;
}
