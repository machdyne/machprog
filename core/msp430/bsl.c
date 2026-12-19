/*
 * bsl: the MSP430 FRAM bootloader over I2C. See bsl.h.
 *
 * Each command is one write transaction (the packet) and one read
 * transaction (the answer), read at the size the answer must have: the
 * BSL holds SCL low until each byte is ready, so the read also waits for
 * the command to finish. An answer shorter than that (a BSL that is still
 * locked answers a data command with a 2-byte message) leaves the read
 * waiting: the programmer gives up after its longest clock stretch and
 * reports it. So data commands are sent only after the password.
 */

#include "bsl.h"

#define HDR         0x80
#define PKT_EXTRA   5                       /* header, length (2), checksum (2) */
#define CORE_MAX    (1 + 3 + BSL_BLOCK)     /* the largest core command sent */
#define RSP_MAX     (1 + BSL_BLOCK)         /* the largest core response read */

void bsl_init(struct bsl *b, struct mp_i2c *bus, uint8_t addr)
{
	b->bus = bus;
	b->addr = addr ? addr : BSL_ADDR;
	b->ack = 0;
	b->msg = 0;
	b->bus_err = 0;
	b->settle_ms = 2;
	b->tries = 3;
	b->trace = 0;
	b->trace_ctx = 0;
	b->read_mode = BSL_READ_ONE;
	b->last_n = 0;
	b->pend_n = 0;
}

uint16_t bsl_crc16(uint16_t crc, const uint8_t *d, uint32_t n)
{
	while (n--) {
		crc ^= (uint16_t)(*d++ << 8);
		for (int i = 0; i < 8; i++)
			crc = (uint16_t)(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1);
	}
	return crc;
}

static void pause(struct bsl *b, unsigned ms)
{
	if (!ms || !b->bus->now_ms || !b->bus->idle) return;
	uint32_t t0 = b->bus->now_ms(b->bus->ctx);
	while ((uint32_t)(b->bus->now_ms(b->bus->ctx) - t0) < ms) b->bus->idle(b->bus->ctx);
}

static int bus_result(struct bsl *b, int k)
{
	b->bus_err = k;
	return k == MP_I2C_R_NAK_ADDR ? BSL_E_ABSENT : BSL_E_BUS;
}

uint32_t bsl_packet(uint8_t *p, uint8_t cmd, const uint8_t *d, uint32_t n)
{
	uint32_t len = 1 + n;
	p[0] = HDR;
	p[1] = (uint8_t)len;
	p[2] = (uint8_t)(len >> 8);
	p[3] = cmd;
	for (uint32_t i = 0; i < n; i++) p[4 + i] = d[i];
	uint16_t c = bsl_crc16(0xFFFF, p + 3, len);
	p[3 + len] = (uint8_t)c;
	p[4 + len] = (uint8_t)(c >> 8);
	return PKT_EXTRA + len;
}

/* the packet: cmd and n bytes of d. BSL_READ_COMBINED keeps it for
 * answer(), which writes it in the same transaction. answers: whether an
 * answer will be read (LOAD PC has none: always written at once). */
static int send_x(struct bsl *b, uint8_t cmd, const uint8_t *d, uint32_t n, int answers)
{
	if (1 + n > CORE_MAX || PKT_EXTRA + 1 + n > b->bus->max_xfer) return BSL_E_ARG;
	uint32_t pn = bsl_packet(b->pend, cmd, d, n);
	if (b->trace) b->trace(b->trace_ctx, 0, b->pend, pn);
	if (answers && b->read_mode == BSL_READ_COMBINED) {
		b->pend_n = pn;
		return 0;
	}
	b->pend_n = 0;
	int k = b->bus->xfer(b->bus->ctx, b->addr, b->pend, pn, 0, 0);
	return k == MP_I2C_R_OK ? 0 : bus_result(b, k);
}

static int send(struct bsl *b, uint8_t cmd, const uint8_t *d, uint32_t n)
{
	return send_x(b, cmd, d, n, 1);
}

/* one read of n bytes into a, as the read mode says. Keeps what came in
 * b->last for diagnosis. */
static int get(struct bsl *b, uint8_t *a, uint32_t n)
{
	int k = MP_I2C_R_IO;
	b->last_n = 0;
	if (b->read_mode == BSL_READ_COMBINED && b->pend_n) {
		k = b->bus->xfer(b->bus->ctx, b->addr, b->pend, b->pend_n, a, n);
		b->pend_n = 0;
		if (k == MP_I2C_R_OK) b->last_n = n;
	} else if (b->read_mode == BSL_READ_BYTES) {
		for (uint32_t i = 0; i < n; i++) {
			k = b->bus->xfer(b->bus->ctx, b->addr, 0, 0, a + i, 1);
			if (k != MP_I2C_R_OK) break;
			b->last_n = i + 1;
		}
	} else if (b->read_mode == BSL_READ_ACK && n > 1) {
		k = b->bus->xfer(b->bus->ctx, b->addr, 0, 0, a, 1);
		if (k == MP_I2C_R_OK) {
			b->last_n = 1;
			if (a[0] != BSL_ACK_OK) return MP_I2C_R_OK;    /* nothing follows */
			k = b->bus->xfer(b->bus->ctx, b->addr, 0, 0, a + 1, n - 1);
			if (k == MP_I2C_R_OK) b->last_n = n;
		}
	} else {
		k = b->bus->xfer(b->bus->ctx, b->addr, 0, 0, a, n);
		if (k == MP_I2C_R_OK) b->last_n = n;
	}
	for (uint32_t i = 0; i < b->last_n && i < sizeof(b->last); i++) b->last[i] = a[i];
	return k;
}

/* the answer: the acknowledgment and, if core, a packet with a core
 * response of exactly core bytes, copied to r. A message (0x3B) where data
 * was expected has 2 bytes and so is only recognised when core is 2. */
static int answer(struct bsl *b, uint8_t *r, uint32_t core)
{
	uint8_t a[1 + PKT_EXTRA - 2 + RSP_MAX + 2];
	uint32_t n = core ? 1 + 3 + core + 2 : 1;
	if (core > RSP_MAX || n > b->bus->max_xfer) return BSL_E_ARG;
	if (!b->pend_n) pause(b, b->settle_ms);
	int k = MP_I2C_R_IO;
	for (unsigned t = 0; t < (b->tries ? b->tries : 1u); t++) {
		if (t) pause(b, 20);
		k = get(b, a, n);
		/* a target that does not take its address yet is busy: ask
		 * again. Anything else may have eaten part of the answer. */
		if (k != MP_I2C_R_NAK_ADDR) break;
	}
	if (k != MP_I2C_R_OK) return bus_result(b, k);
	if (b->trace) b->trace(b->trace_ctx, 1, a, n);
	b->ack = a[0];
	if (a[0] != BSL_ACK_OK) return BSL_E_NAK;
	if (!core) return 0;
	if (a[1] != HDR) return BSL_E_FRAME;
	uint32_t len = (uint32_t)a[2] | (uint32_t)a[3] << 8;
	if (len != core) return BSL_E_ANSWER;
	uint16_t c = bsl_crc16(0xFFFF, a + 4, len);
	if (a[4 + len] != (uint8_t)c || a[5 + len] != (uint8_t)(c >> 8)) return BSL_E_CRC;
	for (uint32_t i = 0; i < len; i++) r[i] = a[4 + i];
	return 0;
}

/* a command answered with a message byte: the message (>= 0) */
static int message(struct bsl *b, uint8_t cmd, const uint8_t *d, uint32_t n)
{
	uint8_t r[2];
	int k = send(b, cmd, d, n);
	if (!k) k = answer(b, r, 2);
	if (k) return k;
	if (r[0] != BSL_RSP_MSG) return BSL_E_ANSWER;
	b->msg = r[1];
	return r[1];
}

/* a command answered with outn bytes of data: BSL_MSG_OK. With outn 1
 * the answer has the size of a message, so a message is told apart and
 * returned (locked, unknown command). */
static int data(struct bsl *b, uint8_t cmd, const uint8_t *d, uint32_t n, uint8_t *out,
                uint32_t outn)
{
	uint8_t r[RSP_MAX];
	int k = send(b, cmd, d, n);
	if (!k) k = answer(b, r, 1 + outn);
	if (k) return k;
	if (outn == 1 && r[0] == BSL_RSP_MSG) {
		b->msg = r[1];
		return r[1] ? r[1] : BSL_E_ANSWER;
	}
	if (r[0] != BSL_RSP_DATA) return BSL_E_ANSWER;
	for (uint32_t i = 0; i < outn; i++) out[i] = r[1 + i];
	return BSL_MSG_OK;
}

static int range(uint32_t addr, uint32_t n, uint32_t max)
{
	return n && n <= max && addr <= 0xFFFFF && addr + n <= 0x100000;
}

static void addr3(uint8_t *p, uint32_t a)
{
	p[0] = (uint8_t)a;
	p[1] = (uint8_t)(a >> 8);
	p[2] = (uint8_t)(a >> 16);
}

int bsl_probe(struct bsl *b)
{
	int k = b->bus->xfer(b->bus->ctx, b->addr, 0, 0, 0, 0);
	return k == MP_I2C_R_OK ? 0 : bus_result(b, k);
}

int bsl_version(struct bsl *b, uint8_t v[4])
{
	return data(b, BSL_CMD_VERSION, 0, 0, v, 4);
}

void bsl_password_blank(uint8_t pw[32])
{
	for (int i = 0; i < 32; i++) pw[i] = 0xFF;
}

int bsl_password(struct bsl *b, const uint8_t pw[32])
{
	return message(b, BSL_CMD_PASSWORD, pw, 32);
}

int bsl_mass_erase(struct bsl *b)
{
	return message(b, BSL_CMD_MASS_ERASE, 0, 0);
}

int bsl_write(struct bsl *b, uint32_t addr, const uint8_t *d, uint32_t n)
{
	uint8_t p[3 + BSL_BLOCK];
	if (!range(addr, n, BSL_BLOCK)) return BSL_E_ARG;
	addr3(p, addr);
	for (uint32_t i = 0; i < n; i++) p[3 + i] = d[i];
	return message(b, BSL_CMD_RX_BLOCK, p, 3 + n);
}

int bsl_read(struct bsl *b, uint32_t addr, uint8_t *d, uint32_t n)
{
	uint8_t p[5];
	if (!range(addr, n, BSL_BLOCK)) return BSL_E_ARG;
	addr3(p, addr);
	p[3] = (uint8_t)n;
	p[4] = (uint8_t)(n >> 8);
	return data(b, BSL_CMD_TX_BLOCK, p, 5, d, n);
}

int bsl_crc(struct bsl *b, uint32_t addr, uint32_t n, uint16_t *crc)
{
	uint8_t p[5], r[2];
	if (!range(addr, n, 0xFFFF)) return BSL_E_ARG;
	addr3(p, addr);
	p[3] = (uint8_t)n;
	p[4] = (uint8_t)(n >> 8);
	int k = data(b, BSL_CMD_CRC, p, 5, r, 2);
	if (k == BSL_MSG_OK) *crc = (uint16_t)(r[0] | r[1] << 8);
	return k;
}

int bsl_load_pc(struct bsl *b, uint32_t addr)
{
	uint8_t p[3];
	if (addr > 0xFFFFF) return BSL_E_ARG;
	addr3(p, addr);
	return send_x(b, BSL_CMD_LOAD_PC, p, 3, 0);
}

const char *bsl_strerror(int r)
{
	switch (r) {
	case BSL_MSG_OK: return "ok";
	case BSL_MSG_WRITE_CHECK: return "write check failed";
	case BSL_MSG_LOCKED: return "locked (no password yet)";
	case BSL_MSG_PASSWORD: return "wrong password (the chip has erased itself)";
	case BSL_MSG_UNKNOWN: return "unknown command";
	case BSL_E_BUS: return "the I2C transaction failed";
	case BSL_E_ABSENT: return "nobody answers at the address";
	case BSL_E_NAK: return "the BSL refused the packet";
	case BSL_E_FRAME: return "the answer is not a BSL packet";
	case BSL_E_CRC: return "the answer's checksum is wrong";
	case BSL_E_ANSWER: return "an unexpected answer";
	case BSL_E_ARG: return "a length or address out of range";
	default: return r >= 0 ? "unknown message" : "unknown error";
	}
}
