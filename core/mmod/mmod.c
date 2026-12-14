/*
 * core/mmod: MMOD memory modules. See mmod.h and docs/mmod.md.
 */

#include <stddef.h>
#include "mmod.h"

/* opcodes */
#define OP_WRSR     0x01
#define OP_PP       0x02
#define OP_READ     0x03
#define OP_WRDI     0x04
#define OP_RDSR     0x05
#define OP_WREN     0x06
#define OP_PGWR     0x0A    /* ST M95P: page write (erase and program) */
#define OP_PP4      0x12
#define OP_READ4    0x13
#define OP_SE       0x20
#define OP_SE4      0x21
#define OP_SFDP     0x5A
#define OP_RBPR     0x72    /* SST26: read the block-protection register */
#define OP_ULBPR    0x98    /* SST26: global block-protection unlock */
#define OP_RDID     0x9F
#define OP_CE       0xC7

#define SR_WIP      0x01
#define SR_WEL      0x02

#define CRC_BATCH   29      /* blocks per CRC call when the bus does not say */

static void mset(void *d, int v, uint32_t n)
{
	uint8_t *p = d;
	while (n--) *p++ = (uint8_t)v;
}

static void mcpy(void *d, const void *s, uint32_t n)
{
	uint8_t *p = d;
	const uint8_t *q = s;
	while (n--) *p++ = *q++;
}

static int all_ff(const uint8_t *p, uint32_t n)
{
	while (n--) if (*p++ != 0xff) return 0;
	return 1;
}

/* ---- CRC-32 ---- */

uint32_t mmod_crc32(uint32_t crc, const uint8_t *p, uint32_t n)
{
	crc = ~crc;
	while (n--) {
		crc ^= *p++;
		for (int k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
	}
	return ~crc;
}

uint32_t mmod_crc32_ff(uint32_t n)
{
	uint8_t ff[64];
	uint32_t crc = 0;
	mset(ff, 0xff, sizeof(ff));
	while (n) {
		uint32_t c = n > sizeof(ff) ? sizeof(ff) : n;
		crc = mmod_crc32(crc, ff, c);
		n -= c;
	}
	return crc;
}

static uint32_t gf2_times(const uint32_t *mat, uint32_t vec)
{
	uint32_t sum = 0;
	while (vec) {
		if (vec & 1) sum ^= *mat;
		vec >>= 1;
		mat++;
	}
	return sum;
}

static void gf2_square(uint32_t *sq, const uint32_t *mat)
{
	for (int n = 0; n < 32; n++) sq[n] = gf2_times(mat, mat[n]);
}

/* zlib's crc32_combine: the CRC of A followed by B, from both CRCs */
uint32_t mmod_crc32_combine(uint32_t crc1, uint32_t crc2, uint32_t len2)
{
	uint32_t even[32], odd[32], row = 1;
	if (!len2) return crc1;
	odd[0] = 0xEDB88320u;
	for (int n = 1; n < 32; n++) {
		odd[n] = row;
		row <<= 1;
	}
	gf2_square(even, odd);
	gf2_square(odd, even);
	do {
		gf2_square(even, odd);
		if (len2 & 1) crc1 = gf2_times(even, crc1);
		len2 >>= 1;
		if (!len2) break;
		gf2_square(odd, even);
		if (len2 & 1) crc1 = gf2_times(odd, crc1);
		len2 >>= 1;
	} while (len2);
	return crc1 ^ crc2;
}

/* ---- the bus ---- */

static int xf(struct mmod *m, const uint8_t *w, uint32_t wn, uint8_t *r, uint32_t rn,
              unsigned flags)
{
	return m->bus->xfer(m->bus->ctx, m->dev, w, wn, r, rn, flags) ? MMOD_E_IO : MMOD_OK;
}

static int cmd1(struct mmod *m, uint8_t op)
{
	return xf(m, &op, 1, NULL, 0, 0);
}

static int rdsr(struct mmod *m, uint8_t op, uint8_t *sr)
{
	return xf(m, &op, 1, sr, 1, MP_SPI_PULLDOWN);
}

static int hdr(uint8_t *h, uint8_t cmd, uint32_t addr, int ab, int dummy)
{
	int n = 0;
	h[n++] = cmd;
	for (int i = 0; i < ab; i++) h[n++] = (uint8_t)(addr >> (8 * (ab - 1 - i)));
	for (int i = 0; i < dummy; i++) h[n++] = 0xff;
	return n;
}

/* one read transaction of any length: split with KEEP where the bus has a
 * limit */
static int bus_read(struct mmod *m, const struct mp_spi_read *rd, uint32_t addr,
                    uint8_t *buf, uint32_t n, unsigned flags)
{
	uint8_t h[16];
	int hn = hdr(h, rd->cmd, addr, rd->addr_bytes, rd->dummy);
	uint32_t max = m->bus->max_xfer ? m->bus->max_xfer : 0xffffffffu;
	if (n <= max) return xf(m, h, (uint32_t)hn, buf, n, flags);
	int e = xf(m, h, (uint32_t)hn, NULL, 0, MP_SPI_KEEP | flags);
	while (!e && n) {
		uint32_t c = n > max ? max : n;
		n -= c;
		e = xf(m, NULL, 0, buf, c, (n ? MP_SPI_KEEP : 0) | flags);
		buf += c;
	}
	return e;
}

static int map_bus(int r)
{
	if (r == MP_SPI_OK) return MMOD_OK;
	if (r == MP_SPI_E_TIMEOUT) return MMOD_E_TIMEOUT;
	if (r == MP_SPI_E_NOWEL) return MMOD_E_NOWEL;
	return MMOD_E_IO;
}

/* a write-type operation: the bus's own, or from transfers */
static int do_op(struct mmod *m, const struct mp_spi_op *op, uint32_t addr,
                 const uint8_t *data, uint32_t n)
{
	const struct mp_spi *b = m->bus;
	if (b->op) return map_bus(b->op(b->ctx, m->dev, op, addr, data, n));

	int e;
	uint8_t sr, h[8];
	if (op->wren) {
		if ((e = cmd1(m, op->wren))) return e;
		if (op->check_wel) {
			if ((e = rdsr(m, op->status_cmd, &sr))) return e;
			if (!(sr & SR_WEL)) return MMOD_E_NOWEL;
		}
	}
	int hn = hdr(h, op->cmd, addr, op->addr_bytes, 0);
	if (!n) {
		e = xf(m, h, (uint32_t)hn, NULL, 0, 0);
	} else {
		uint32_t max = b->max_xfer ? b->max_xfer : 0xffffffffu;
		e = xf(m, h, (uint32_t)hn, NULL, 0, MP_SPI_KEEP);
		while (!e && n) {
			uint32_t c = n > max ? max : n;
			n -= c;
			e = xf(m, data, c, NULL, 0, n ? MP_SPI_KEEP : 0);
			data += c;
		}
	}
	if (e || !op->poll) return e;

	/* the busy flag, by the clock if the bus has one, else by count */
	uint32_t t0 = b->now_ms ? b->now_ms(b->ctx) : 0, polls = 0;
	for (;;) {
		if ((e = rdsr(m, op->status_cmd, &sr))) return e;
		if (!(sr & op->busy_mask)) return MMOD_OK;
		polls++;
		if (b->now_ms ? b->now_ms(b->ctx) - t0 > op->timeout_ms
		              : polls > op->timeout_ms * 20u + 100u)
			return MMOD_E_TIMEOUT;
	}
}

static void op_init(const struct mmod *m, struct mp_spi_op *op, uint8_t cmd, int ab,
                    uint32_t timeout_ms)
{
	op->wren = OP_WREN;
	op->check_wel = 1;
	op->cmd = cmd;
	op->addr_bytes = (uint8_t)ab;
	op->status_cmd = OP_RDSR;
	op->poll = m->p.has_wip;
	op->busy_mask = SR_WIP;
	op->timeout_ms = timeout_ms;
}

/* ---- profiles ---- */

static void class_defaults(struct mmod_profile *p, int cls)
{
	p->cls = (uint8_t)cls;
	p->read_cmd = OP_READ;
	p->prog_cmd = OP_PP;
	p->erase_cmd = 0;
	p->unlock = MMOD_UNLOCK_NONE;
	switch (cls) {
	case MMOD_NOR:
		p->family = "SPI NOR flash";
		p->page = 256;
		p->sector = 4096;
		p->erase_cmd = OP_SE;
		p->has_wip = 1;
		p->needs_erase = 1;
		p->bp_mask = 0x1C;
		p->prog_ms = 50;
		p->erase_ms = 2000;
		break;
	case MMOD_FRAM:
		p->family = "F-RAM";
		p->page = 0;
		p->sector = 0;
		p->has_wip = 0;
		p->needs_erase = 0;
		p->bp_mask = 0x0C;
		p->prog_ms = 0;
		p->erase_ms = 0;
		break;
	case MMOD_EEPROM:
		p->family = "SPI EEPROM";
		p->page = 16;           /* the smallest in use: --page for more */
		p->sector = 0;
		p->has_wip = 1;
		p->needs_erase = 0;
		p->bp_mask = 0x0C;
		p->prog_ms = 50;
		p->erase_ms = 0;
		break;
	default:
		p->family = "unknown";
		p->page = 256;
		p->sector = 4096;
		p->has_wip = 1;
		p->needs_erase = 1;
		p->bp_mask = 0;
		p->prog_ms = 50;
		p->erase_ms = 2000;
		break;
	}
}

/* the erase command for a sector size (3-byte form), 0 if none is known */
static uint8_t erase_for(uint32_t sector)
{
	switch (sector) {
	case 4096:  return OP_SE;
	case 32768: return 0x52;
	case 65536: return 0xD8;
	default:    return 0;
	}
}

/* the 4-byte form of a 3-byte erase command, and back; 0 if unknown */
static uint8_t erase_to4(uint8_t op)
{
	switch (op) {
	case OP_SE: case OP_SE4: return OP_SE4;
	case 0x52: case 0x5C:    return 0x5C;
	case 0xD8: case 0xDC:    return 0xDC;
	default:                 return 0;
	}
}

static uint8_t erase_to3(uint8_t op)
{
	switch (op) {
	case OP_SE4: return OP_SE;
	case 0x5C:   return 0x52;
	case 0xDC:   return 0xD8;
	default:     return op;
	}
}

/* The address width (from the size if 0) and the opcodes that go with it.
 * 0 if the width cannot reach the whole device: a write above its reach
 * would land at the bottom, and verify would read it back from there. */
static int fix_addr(struct mmod_profile *p)
{
	if (!p->addr_bytes)
		p->addr_bytes = p->size > 0x1000000u ? 4 : (p->size && p->size <= 0x10000u &&
		                p->cls != MMOD_NOR) ? 2 : 3;
	if (p->addr_bytes < 4 && p->size > (1u << (8 * p->addr_bytes))) return 0;
	if (p->cls == MMOD_NOR) {
		p->read_cmd = p->addr_bytes == 4 ? OP_READ4 : OP_READ;
		if (p->prog_cmd == OP_PP || p->prog_cmd == OP_PP4)
			p->prog_cmd = p->addr_bytes == 4 ? OP_PP4 : OP_PP;
		if (p->erase_cmd)
			p->erase_cmd = p->addr_bytes == 4 ? erase_to4(p->erase_cmd)
			                                  : erase_to3(p->erase_cmd);
	}
	p->chip_ms = 10000u + (p->size >> 20) * 15000u;
	return 1;
}

void mmod_init(struct mmod *m, const struct mp_spi *bus, int dev)
{
	mset(m, 0, sizeof(*m));
	m->bus = bus;
	m->dev = dev;
	class_defaults(&m->p, MMOD_UNKNOWN);
	m->p.addr_bytes = 3;
}

int mmod_set_profile(struct mmod *m, int cls, uint32_t size, int addr_bytes,
                     uint32_t page, uint32_t sector)
{
	if (cls < MMOD_NOR || cls > MMOD_EEPROM || !size ||
	    (addr_bytes && (addr_bytes < 2 || addr_bytes > 4)))
		return MMOD_E_PROFILE;
	struct mmod_profile p;
	mset(&p, 0, sizeof(p));
	class_defaults(&p, cls);
	p.size = size;
	p.addr_bytes = (uint8_t)addr_bytes;
	if (page) p.page = page;
	if (sector && cls == MMOD_NOR) {
		/* the erase command must erase exactly a sector */
		if (!(p.erase_cmd = erase_for(sector))) return MMOD_E_PROFILE;
		p.sector = sector;
	}
	p.source = MMOD_SRC_USER;
	if (!fix_addr(&p)) return MMOD_E_PROFILE;
	m->p = p;
	m->confirmed = 1;
	return MMOD_OK;
}

int mmod_adjust(struct mmod *m, uint32_t size, int addr_bytes, uint32_t page,
                uint32_t sector)
{
	struct mmod_profile p = m->p;
	if (p.cls == MMOD_UNKNOWN || (addr_bytes && (addr_bytes < 2 || addr_bytes > 4)))
		return MMOD_E_PROFILE;
	if (size) p.size = size;
	if (page) p.page = page;
	if (sector && p.needs_erase) {
		if (!(p.erase_cmd = erase_for(sector))) return MMOD_E_PROFILE;
		p.sector = sector;
	}
	if (!p.size) return MMOD_E_PROFILE;
	if (addr_bytes || size) p.addr_bytes = (uint8_t)addr_bytes;    /* 0: from the size */
	if (!fix_addr(&p)) return MMOD_E_PROFILE;
	p.source = MMOD_SRC_USER;
	m->p = p;
	m->confirmed = 1;
	return MMOD_OK;
}

int mmod_read_id(struct mmod *m, uint8_t id[MMOD_ID_LEN])
{
	const uint8_t op = OP_RDID;
	return xf(m, &op, 1, id, MMOD_ID_LEN, MP_SPI_PULLDOWN);
}

/* SFDP (JESD216): the size, the address width, the 4 KB erase, the page */
static int read_sfdp(struct mmod *m, struct mmod_profile *p)
{
	const struct mp_spi_read rd = { OP_SFDP, 3, 1 };
	uint8_t h[16], t[64];
	if (bus_read(m, &rd, 0, h, sizeof(h), MP_SPI_PULLDOWN)) return 0;
	if (h[0] != 'S' || h[1] != 'F' || h[2] != 'D' || h[3] != 'P') return 0;
	/* parameter header 0: the basic flash parameter table */
	if (h[8] != 0x00 || h[10] != 1 || h[11] < 9) return 0;
	uint32_t ptr = h[12] | h[13] << 8 | (uint32_t)h[14] << 16;
	uint32_t len = h[11] > 16 ? 16 : h[11];
	if (bus_read(m, &rd, ptr, t, len * 4, MP_SPI_PULLDOWN)) return 0;
	uint32_t dw[16];
	for (uint32_t i = 0; i < len; i++)
		dw[i] = t[4 * i] | t[4 * i + 1] << 8 | (uint32_t)t[4 * i + 2] << 16 |
		        (uint32_t)t[4 * i + 3] << 24;

	uint64_t bits = (dw[1] & 0x80000000u) ? (dw[1] & 0x7fffffffu) < 40 ?
	                (uint64_t)1 << (dw[1] & 0x7fffffffu) : 0 : (uint64_t)dw[1] + 1;
	uint64_t size = bits / 8;
	if (size < 1024 || size > 0x10000000u) return 0;

	class_defaults(p, MMOD_NOR);
	p->size = (uint32_t)size;
	/* the smallest erase: the 4 KB erase if it has one, else the smallest
	 * of the four erase types */
	if ((dw[0] & 3) == 1) {
		p->sector = 4096;
		p->erase_cmd = (uint8_t)(dw[0] >> 8);
	} else {
		uint32_t best = 0;
		for (int i = 0; i < 4; i++) {
			uint32_t d = dw[7 + i / 2] >> (16 * (i & 1));
			uint8_t ex = (uint8_t)d, op = (uint8_t)(d >> 8);
			if (ex && ex < 32 && (!best || (1u << ex) < best)) {
				best = 1u << ex;
				p->erase_cmd = op;
			}
		}
		if (!best) return 0;
		p->sector = best;
	}
	switch ((dw[0] >> 17) & 3) {
	case 0: p->addr_bytes = 3; break;
	case 2: p->addr_bytes = 4; break;
	default: p->addr_bytes = size > 0x1000000u ? 4 : 3; break;
	}
	if (len >= 11) {
		uint32_t pe = (dw[10] >> 4) & 0xf;
		if (pe >= 4) p->page = 1u << pe;
	}
	p->source = MMOD_SRC_SFDP;
	return 1;
}

static int is_zero(const uint8_t *p, int n)
{
	for (int i = 0; i < n; i++) if (p[i]) return 0;
	return 1;
}

static int is_ff(const uint8_t *p, int n)
{
	for (int i = 0; i < n; i++) if (p[i] != 0xff) return 0;
	return 1;
}

int mmod_check_select(struct mmod *m)
{
	uint8_t s1, s2, s3;
	int e;
	m->select_ok = 0;
	if ((e = cmd1(m, OP_WRDI)) || (e = rdsr(m, OP_RDSR, &s1)) ||
	    (e = cmd1(m, OP_WREN)) || (e = rdsr(m, OP_RDSR, &s2)) ||
	    (e = cmd1(m, OP_WRDI)) || (e = rdsr(m, OP_RDSR, &s3)))
		return e;
	if ((s1 & SR_WEL) || !(s2 & SR_WEL) || (s3 & SR_WEL) || s2 == 0xff)
		return MMOD_E_SELECT;
	m->select_ok = 1;
	return MMOD_OK;
}

int mmod_present(struct mmod *m)
{
	uint8_t id[MMOD_ID_LEN];
	if (mmod_read_id(m, id)) return 0;
	if (!is_zero(id, 3) && !is_ff(id, 3)) return 1;
	return mmod_check_select(m) == MMOD_OK;
}

int mmod_detect(struct mmod *m)
{
	struct mmod_profile *p = &m->p;
	uint8_t *id = m->id;
	int e;

	m->confirmed = m->select_ok = m->sfdp = 0;
	mset(p, 0, sizeof(*p));
	class_defaults(p, MMOD_UNKNOWN);
	if ((e = mmod_read_id(m, id))) return e;

	if (is_zero(id, 3) || is_ff(id, 3)) {
		/* no ID: a device that answers the write-enable latch, or nothing */
		if (mmod_check_select(m) == MMOD_OK) return MMOD_E_NOID;
		return MMOD_E_NODEV;
	}

	if (id[0] == 0x04 && id[1] == 0x7F) {
		/* Fujitsu F-RAM: 04 7F, then density in the low 5 bits */
		class_defaults(p, MMOD_FRAM);
		uint8_t d = id[2] & 0x1f;
		if (d >= 1 && d <= 12) {
			p->size = 1u << (d + 10);
			p->source = MMOD_SRC_ID;
			m->confirmed = 1;
		}
		p->family = "F-RAM (Fujitsu)";
	} else if (id[0] == 0x7F) {
		/* JEDEC continuation codes: Cypress/Ramtron F-RAM (7F x6, C2) */
		int k = 0;
		while (k < MMOD_ID_LEN - 2 && id[k] == 0x7F) k++;
		class_defaults(p, MMOD_FRAM);
		if (id[k] == 0xC2) {
			uint8_t d = id[k + 1] & 0x1f;
			if (d >= 1 && d <= 10) {
				p->size = 1u << (d + 13);
				p->source = MMOD_SRC_ID;
				m->confirmed = 1;
			}
			p->family = "F-RAM (Cypress)";
		}
	} else if (id[0] == 0xBF && id[1] == 0x26) {
		/* SST26 SuperFlash: blocks protected at every power-up */
		struct mmod_profile s;
		if (read_sfdp(m, &s)) {
			*p = s;
			m->sfdp = 1;
		} else {
			class_defaults(p, MMOD_NOR);
			uint8_t c = id[2];
			if (c >= 0x41 && c <= 0x43) {
				p->size = 0x200000u << (c - 0x41);
				p->source = MMOD_SRC_ID;
			}
		}
		p->family = "SST26 SuperFlash";
		p->unlock = MMOD_UNLOCK_ULBPR;
		p->bp_mask = 0;         /* its status register has no BP bits */
		p->erase_ms = 100;
		m->confirmed = p->size != 0;
	} else if (id[0] == 0x20 && id[1] == 0x00) {
		/* ST page EEPROM (M95P): page write erases and programs */
		class_defaults(p, MMOD_EEPROM);
		p->family = "page EEPROM (ST M95P)";
		p->prog_cmd = OP_PGWR;
		p->page = 512;
		p->bp_mask = 0x1C;
		if (id[2] >= 0x10 && id[2] <= 0x1b) {
			p->size = 1u << id[2];
			p->source = MMOD_SRC_ID;
			m->confirmed = 1;
		}
	} else {
		struct mmod_profile s;
		if (read_sfdp(m, &s)) {
			*p = s;
			m->sfdp = 1;
			m->confirmed = 1;
		} else if (id[2] >= 0x10 && id[2] <= 0x1b) {
			/* capacity is log2(bytes) on nearly every SPI NOR */
			class_defaults(p, MMOD_NOR);
			p->size = 1u << id[2];
			p->source = MMOD_SRC_JEDEC;
			m->confirmed = 1;
		}
		/* else: it answers, in a shape not known here: unconfirmed */
	}
	if (p->size > 0x1000000u && p->cls == MMOD_NOR) p->addr_bytes = 4;
	if (!fix_addr(p)) m->confirmed = 0;
	mmod_check_select(m);
	return MMOD_OK;
}

uint32_t mmod_unit(const struct mmod *m)
{
	uint32_t u = (m->p.needs_erase && m->p.sector) ? m->p.sector : 4096;
	if (m->p.size && u > m->p.size) u = m->p.size;
	return u;
}

/* ---- status and protection ---- */

int mmod_status(struct mmod *m, uint8_t *sr)
{
	return rdsr(m, OP_RDSR, sr);
}

int mmod_protection(struct mmod *m, uint8_t *bits)
{
	int e;
	*bits = 0;
	if (m->p.unlock == MMOD_UNLOCK_ULBPR) {
		uint8_t bpr[18];
		const uint8_t op = OP_RBPR;
		if ((e = xf(m, &op, 1, bpr, sizeof(bpr), MP_SPI_PULLDOWN))) return e;
		for (unsigned i = 0; i < sizeof(bpr); i++) if (bpr[i]) *bits = 1;
		return MMOD_OK;
	}
	uint8_t sr;
	if ((e = mmod_status(m, &sr))) return e;
	*bits = sr & m->p.bp_mask;
	return MMOD_OK;
}

int mmod_unprotect(struct mmod *m)
{
	struct mp_spi_op op;
	int e;
	if (!m->select_ok) return MMOD_E_SELECT;
	if (m->p.unlock == MMOD_UNLOCK_ULBPR) {
		op_init(m, &op, OP_ULBPR, 0, 100);
		return do_op(m, &op, 0, NULL, 0);
	}
	uint8_t sr, bits;
	if ((e = mmod_status(m, &sr))) return e;
	if (!(sr & m->p.bp_mask)) return MMOD_OK;
	uint8_t v = sr & (uint8_t)~(m->p.bp_mask | SR_WIP | SR_WEL);
	op_init(m, &op, OP_WRSR, 0, 200);
	if ((e = do_op(m, &op, 0, &v, 1))) return e;
	if ((e = mmod_protection(m, &bits))) return e;
	return bits ? MMOD_E_PROTECTED : MMOD_OK;
}

/* may this device be written: the guards of mmod.h */
static int writable(struct mmod *m, uint32_t addr, uint32_t n)
{
	uint8_t bits;
	int e;
	if (!m->confirmed || m->p.cls == MMOD_UNKNOWN || !m->p.size ||
	    m->p.addr_bytes < 2 || m->p.addr_bytes > 4)
		return MMOD_E_PROFILE;
	if (addr >= m->p.size || n > m->p.size - addr) return MMOD_E_RANGE;
	if (!m->select_ok) return MMOD_E_SELECT;
	if (m->p.unlock == MMOD_UNLOCK_ULBPR) {
		struct mp_spi_op op;
		op_init(m, &op, OP_ULBPR, 0, 100);
		return do_op(m, &op, 0, NULL, 0);
	}
	if ((e = mmod_protection(m, &bits))) return e;
	return bits ? MMOD_E_PROTECTED : MMOD_OK;
}

/* ---- read and CRC ---- */

static void read_op(const struct mmod *m, struct mp_spi_read *rd)
{
	rd->cmd = m->p.read_cmd;
	rd->addr_bytes = m->p.addr_bytes;
	rd->dummy = 0;
}

int mmod_read(struct mmod *m, uint32_t addr, uint8_t *buf, uint32_t n)
{
	struct mp_spi_read rd;
	if (!n) return MMOD_OK;
	if (m->p.addr_bytes < 2 || m->p.addr_bytes > 4) return MMOD_E_PROFILE;
	if (m->p.size && (addr >= m->p.size || n > m->p.size - addr)) return MMOD_E_RANGE;
	read_op(m, &rd);
	return bus_read(m, &rd, addr, buf, n, 0);
}

int mmod_crc_blocks(struct mmod *m, uint32_t addr, uint32_t block, unsigned count,
                    uint32_t *crcs)
{
	const struct mp_spi *b = m->bus;
	struct mp_spi_read rd;
	int e;
	if (!count || !block) return MMOD_OK;
	if (m->p.size && (addr >= m->p.size || (uint64_t)block * count > m->p.size - addr))
		return MMOD_E_RANGE;
	read_op(m, &rd);
	if (b->crc32) {
		unsigned max = b->max_crc ? b->max_crc : count;
		/* at most 1 MB per call, so a call never runs for long */
		unsigned bymb = block >= 0x100000u ? 1 : (unsigned)(0x100000u / block);
		if (max > bymb) max = bymb;
		while (count) {
			unsigned c = count > max ? max : count;
			if (b->crc32(b->ctx, m->dev, &rd, addr, block, c, crcs)) return MMOD_E_IO;
			count -= c;
			crcs += c;
			addr += block * c;
		}
		return MMOD_OK;
	}
	/* no CRC on the bus: read and compute */
	for (unsigned i = 0; i < count; i++) {
		uint8_t t[256];
		uint32_t crc = 0, left = block, a = addr + block * i;
		while (left) {
			uint32_t c = left > sizeof(t) ? sizeof(t) : left;
			if ((e = mmod_read(m, a, t, c))) return e;
			crc = mmod_crc32(crc, t, c);
			a += c;
			left -= c;
		}
		crcs[i] = crc;
	}
	return MMOD_OK;
}

#define CRC_PIECE   0x40000u    /* a CRC range is asked for in pieces, for progress */

int mmod_crc(struct mmod *m, uint32_t addr, uint32_t n, uint32_t *crc,
             mmod_progress_fn fn, void *ctx)
{
	uint32_t total = 0, done = 0;
	int e;
	while (done < n) {
		uint32_t c = n - done > CRC_PIECE ? CRC_PIECE : n - done, pc;
		if ((e = mmod_crc_blocks(m, addr + done, c, 1, &pc))) return e;
		total = done ? mmod_crc32_combine(total, pc, c) : pc;
		done += c;
		if (fn) fn(ctx, "crc", done, n);
	}
	*crc = total;
	return MMOD_OK;
}

/* Walks [addr, addr+n) in pieces: the partial unit at each end alone,
 * the whole units between them in batches, each with the CRC the device
 * has for it. cb returns nonzero to stop (and that is returned). */
typedef int (*piece_fn)(struct mmod *m, void *ctx, uint32_t a, uint32_t len, uint32_t crc);

static int pieces(struct mmod *m, uint32_t addr, uint32_t n, uint32_t unit,
                  piece_fn cb, void *cbctx, const char *phase, mmod_progress_fn fn, void *ctx)
{
	uint32_t a = addr, end = addr + n, crcs[CRC_BATCH];
	int e;
	while (a < end) {
		uint32_t ua = a - a % unit;
		if (a != ua || end - a < unit) {
			uint32_t len = (ua + unit < end ? ua + unit : end) - a;
			if ((e = mmod_crc_blocks(m, a, len, 1, crcs))) return e;
			if ((e = cb(m, cbctx, a, len, crcs[0]))) return e;
			a += len;
		} else {
			uint32_t k = (end - a) / unit;
			if (k > CRC_BATCH) k = CRC_BATCH;
			if ((e = mmod_crc_blocks(m, a, unit, k, crcs))) return e;
			for (uint32_t i = 0; i < k; i++)
				if ((e = cb(m, cbctx, a + i * unit, unit, crcs[i]))) return e;
			a += k * unit;
		}
		if (fn) fn(ctx, phase, a - addr, n);
	}
	return MMOD_OK;
}

/* the first offset in [a, a+len) where the device differs from want (NULL:
 * from 0xFF), found by reading */
static int find_diff(struct mmod *m, uint32_t a, uint32_t len, const uint8_t *want,
                     uint32_t *off)
{
	uint8_t t[256];
	uint32_t done = 0;
	int e;
	while (done < len) {
		uint32_t c = len - done > sizeof(t) ? sizeof(t) : len - done;
		if ((e = mmod_read(m, a + done, t, c))) return e;
		for (uint32_t i = 0; i < c; i++)
			if (t[i] != (want ? want[done + i] : 0xff)) {
				*off = done + i;
				return MMOD_OK;
			}
		done += c;
	}
	*off = len;     /* it matches now: read differently than the CRC */
	return MMOD_OK;
}

struct vctx {
	uint32_t base;
	const uint8_t *data;    /* NULL: blank check */
	uint32_t ff_unit, unit;
	uint32_t *first_bad;
};

static int verify_piece(struct mmod *m, void *c, uint32_t a, uint32_t len, uint32_t crc)
{
	struct vctx *v = c;
	const uint8_t *want = v->data ? v->data + (a - v->base) : NULL;
	uint32_t exp = want ? mmod_crc32(0, want, len)
	                    : len == v->unit ? v->ff_unit : mmod_crc32_ff(len);
	if (crc == exp) return MMOD_OK;
	uint32_t off;
	int e = find_diff(m, a, len, want, &off);
	if (e) return e;
	if (v->first_bad) *v->first_bad = a - v->base + off;
	return MMOD_E_VERIFY;
}

int mmod_verify(struct mmod *m, uint32_t addr, const uint8_t *data, uint32_t n,
                uint32_t *first_bad, mmod_progress_fn fn, void *ctx)
{
	struct vctx v = { addr, data, 0, mmod_unit(m), first_bad };
	if (!n) return MMOD_OK;
	if (m->p.size && (addr >= m->p.size || n > m->p.size - addr)) return MMOD_E_RANGE;
	return pieces(m, addr, n, v.unit, verify_piece, &v, "verify", fn, ctx);
}

int mmod_blank(struct mmod *m, uint32_t addr, uint32_t n, uint32_t *first_bad,
               mmod_progress_fn fn, void *ctx)
{
	struct vctx v = { addr, NULL, 0, mmod_unit(m), first_bad };
	if (!n) return MMOD_OK;
	if (m->p.size && (addr >= m->p.size || n > m->p.size - addr)) return MMOD_E_RANGE;
	v.ff_unit = mmod_crc32_ff(v.unit);
	return pieces(m, addr, n, v.unit, verify_piece, &v, "blank", fn, ctx);
}

/* ---- program and erase ---- */

/* program, split at pages and at the bus's limit; no guards */
static int program(struct mmod *m, uint32_t addr, const uint8_t *data, uint32_t n)
{
	struct mp_spi_op op;
	uint32_t max = m->bus->op && m->bus->max_op ? m->bus->max_op : 256;
	op_init(m, &op, m->p.prog_cmd, m->p.addr_bytes, m->p.prog_ms);
	while (n) {
		uint32_t c = n > max ? max : n;
		if (m->p.page) {
			uint32_t room = m->p.page - addr % m->p.page;
			if (c > room) c = room;
		}
		int e = do_op(m, &op, addr, data, c);
		if (e) return e;
		addr += c;
		data += c;
		n -= c;
	}
	return MMOD_OK;
}

int mmod_program(struct mmod *m, uint32_t addr, const uint8_t *data, uint32_t n)
{
	int e;
	if (!n) return MMOD_OK;
	if ((e = writable(m, addr, n))) return e;
	return program(m, addr, data, n);
}

static int erase_sector(struct mmod *m, uint32_t addr)
{
	struct mp_spi_op op;
	op_init(m, &op, m->p.erase_cmd, m->p.addr_bytes, m->p.erase_ms);
	return do_op(m, &op, addr, NULL, 0);
}

int mmod_erase_sector(struct mmod *m, uint32_t addr)
{
	int e;
	if (!m->p.sector || !m->p.erase_cmd) return MMOD_E_PROFILE;
	if (addr % m->p.sector) return MMOD_E_ALIGN;
	if ((e = writable(m, addr, m->p.sector))) return e;
	return erase_sector(m, addr);
}

struct ectx {
	uint32_t ff;
	uint32_t erased;
};

static int erase_piece(struct mmod *m, void *c, uint32_t a, uint32_t len, uint32_t crc)
{
	struct ectx *x = c;
	(void)len;
	if (crc == x->ff) return MMOD_OK;       /* blank already */
	x->erased++;
	return erase_sector(m, a);
}

int mmod_erase(struct mmod *m, uint32_t addr, uint32_t n, mmod_progress_fn fn, void *ctx)
{
	int e;
	if (!n) return MMOD_OK;
	if ((e = writable(m, addr, n))) return e;
	if (m->p.needs_erase) {
		uint32_t s = m->p.sector;
		if (!s || !m->p.erase_cmd) return MMOD_E_PROFILE;
		if (addr % s || (n % s && addr + n != m->p.size)) return MMOD_E_ALIGN;
		struct ectx x = { mmod_crc32_ff(s), 0 };
		return pieces(m, addr, n, s, erase_piece, &x, "erase", fn, ctx);
	}
	/* no erase command: write 0xFF */
	uint8_t ff[256];
	mset(ff, 0xff, sizeof(ff));
	for (uint32_t done = 0; done < n; ) {
		uint32_t c = n - done > sizeof(ff) ? sizeof(ff) : n - done;
		if ((e = program(m, addr + done, ff, c))) return e;
		done += c;
		if (fn && (!(done & 0xffff) || done == n)) fn(ctx, "erase", done, n);
	}
	return MMOD_OK;
}

int mmod_erase_chip(struct mmod *m)
{
	struct mp_spi_op op;
	int e;
	if (!m->p.needs_erase) return MMOD_E_PROFILE;
	if ((e = writable(m, 0, m->p.size))) return e;
	op_init(m, &op, OP_CE, 0, m->p.chip_ms);
	return do_op(m, &op, 0, NULL, 0);
}

/* ---- the writer ---- */

int mmod_write(struct mmod *m, uint32_t addr, const uint8_t *data, uint32_t n,
               unsigned flags, uint8_t *scratch, struct mmod_write_stats *st,
               uint32_t *first_bad, mmod_progress_fn fn, void *ctx)
{
	struct mmod_write_stats dummy;
	int e, dry = (flags & MMOD_W_DRY_RUN) != 0, full = (flags & MMOD_W_FULL) != 0;
	if (!st) st = &dummy;
	mset(st, 0, sizeof(*st));
	if (!n) return MMOD_OK;
	if (dry) {
		if (!m->confirmed || !m->p.size) return MMOD_E_PROFILE;
		if (addr >= m->p.size || n > m->p.size - addr) return MMOD_E_RANGE;
	} else if ((e = writable(m, addr, n))) {
		return e;
	}

	const int erasable = m->p.needs_erase;
	if (erasable && (!m->p.sector || !m->p.erase_cmd)) return MMOD_E_PROFILE;
	const uint32_t unit = mmod_unit(m), end = addr + n, u0 = addr - addr % unit;
	uint32_t uend = end % unit ? end - end % unit + unit : end;
	if (uend > m->p.size) uend = m->p.size;     /* a device not a multiple of the unit */
	const uint32_t ff = mmod_crc32_ff(unit), page = m->p.page ? m->p.page : unit;
	uint32_t crcs[CRC_BATCH];

	for (uint32_t ua = u0; ua < uend; ) {
		/* the device's CRCs of the next units (a unit cut short by the end
		 * of the device alone) */
		uint32_t k = (uend - ua) / unit, ulen = unit;
		if (k > CRC_BATCH) k = CRC_BATCH;
		if (k > (m->p.size - ua) / unit) k = (m->p.size - ua) / unit;
		if (!k) {
			k = 1;
			ulen = m->p.size - ua;      /* > 0: ua < uend <= size */
		}
		if ((e = mmod_crc_blocks(m, ua, ulen, k, crcs))) return e;

		for (uint32_t i = 0; i < k; i++, ua += ulen) {
			uint32_t lo = ua > addr ? ua : addr, hi = ua + ulen < end ? ua + ulen : end;
			int partial = lo > ua || hi < ua + ulen, kept = 0;
			uint32_t devcrc = crcs[i], ucrc = ulen == unit ? ff : mmod_crc32_ff(ulen);
			st->units++;

			if (erasable) {
				/* the sector as it must be afterwards */
				if (partial) {
					if ((flags & MMOD_W_NO_PRESERVE) || devcrc == ucrc) {
						mset(scratch, 0xff, ulen);
					} else {
						/* the bytes to keep: read until the read agrees with
						 * the device's CRC, or they would be erased and
						 * written back with a bit error, outside the range
						 * that verify checks */
						int tries = 0;
						do {
							if ((e = mmod_read(m, ua, scratch, ulen))) return e;
						} while (mmod_crc32(0, scratch, ulen) != devcrc && ++tries < 3);
						if (tries == 3) return MMOD_E_READ;
						kept = 1;
					}
				}
				if (partial) mcpy(scratch + (lo - ua), data + (lo - addr), hi - lo);
				const uint8_t *t = partial ? scratch : data + (ua - addr);
				if (!full && mmod_crc32(0, t, ulen) == devcrc) {
					st->same++;
					continue;
				}
				st->preserved += kept;
				if (devcrc != ucrc || full) {
					st->erased++;
					if (!dry && (e = erase_sector(m, ua))) return e;
				}
				for (uint32_t p = 0; p < ulen; p += page) {
					uint32_t c = ulen - p < page ? ulen - p : page;
					if (all_ff(t + p, c)) {
						st->blank_skipped++;
						continue;
					}
					st->programmed++;
					st->bytes += c;
					if (!dry && (e = program(m, ua + p, t + p, c))) return e;
				}
			} else {
				/* no erase: compare and write only the range itself */
				if (partial && (e = mmod_crc_blocks(m, lo, hi - lo, 1, &devcrc))) return e;
				const uint8_t *t = data + (lo - addr);
				if (!full && mmod_crc32(0, t, hi - lo) == devcrc) {
					st->same++;
					continue;
				}
				st->programmed += (hi - lo + page - 1) / page;
				st->bytes += hi - lo;
				if (!dry && (e = program(m, lo, t, hi - lo))) return e;
			}
			if (fn) fn(ctx, dry ? "compare" : "write", ua + ulen - u0, uend - u0);
		}
		if (fn) fn(ctx, dry ? "compare" : "write", ua - u0, uend - u0);
	}
	if (dry || (flags & MMOD_W_NO_VERIFY)) return MMOD_OK;
	return mmod_verify(m, addr, data, n, first_bad, fn, ctx);
}

int mmod_probe_widths(struct mmod *m, uint32_t addr, uint8_t out[3][16])
{
	static const struct mp_spi_read rd[3] = {
		{ OP_READ, 2, 0 }, { OP_READ, 3, 0 }, { OP_READ4, 4, 0 }
	};
	for (int i = 0; i < 3; i++) {
		int e = bus_read(m, &rd[i], addr, out[i], 16, 0);
		if (e) return e;
	}
	return MMOD_OK;
}

/* ---- names ---- */

const char *mmod_strerror(int e)
{
	switch (e) {
	case MMOD_OK:          return "ok";
	case MMOD_E_IO:        return "the programmer or the bus failed";
	case MMOD_E_NODEV:     return "nothing answers (no module, or it is not seated)";
	case MMOD_E_NOID:      return "a device answers but has no ID: give its type and size (-t, --size)";
	case MMOD_E_PROFILE:   return "the device is not identified well enough for this (-t, --size)";
	case MMOD_E_RANGE:     return "outside the device";
	case MMOD_E_TIMEOUT:   return "the device stayed busy (timed out)";
	case MMOD_E_VERIFY:    return "the data read back differs";
	case MMOD_E_SELECT:    return "the chip select check failed: the device does not latch a write enable";
	case MMOD_E_PROTECTED: return "the memory is write-protected (machprog mmod protect off)";
	case MMOD_E_NOWEL:     return "the device would not enable writing";
	case MMOD_E_ALIGN:     return "not on sector boundaries";
	case MMOD_E_READ:      return "reads of the memory disagree with its CRC (a bad contact? try a lower --khz)";
	default:               return "unknown error";
	}
}

const char *mmod_class_name(int cls)
{
	switch (cls) {
	case MMOD_NOR:    return "NOR flash";
	case MMOD_FRAM:   return "F-RAM";
	case MMOD_EEPROM: return "EEPROM";
	default:          return "unknown";
	}
}

const char *mmod_source_name(int src)
{
	switch (src) {
	case MMOD_SRC_JEDEC: return "JEDEC ID";
	case MMOD_SRC_SFDP:  return "SFDP";
	case MMOD_SRC_ID:    return "vendor ID";
	case MMOD_SRC_USER:  return "given";
	default:             return "none";
	}
}

const char *mmod_vendor(const uint8_t id[MMOD_ID_LEN])
{
	if (id[0] == 0x04 && id[1] == 0x7F) return "Fujitsu";
	if (id[0] == 0x7F) {
		int k = 0;
		while (k < MMOD_ID_LEN - 1 && id[k] == 0x7F) k++;
		if (id[k] == 0xC2) return "Cypress (Ramtron)";
		return "JEDEC continuation";
	}
	switch (id[0]) {
	case 0x01: return "Cypress/Spansion";
	case 0x0B: return "XTX";
	case 0x1F: return "Adesto/Renesas";
	case 0x20: return "ST/Micron";
	case 0x5E: return "Zbit";
	case 0x85: return "Puya";
	case 0x9D: return "ISSI";
	case 0xBA: return "Zetta";
	case 0xBF: return "Microchip (SST)";
	case 0xC2: return "Macronix";
	case 0xC8: return "GigaDevice";
	case 0xEF: return "Winbond";
	default:   return "unknown";
	}
}
