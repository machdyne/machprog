/*
 * memsim: simulated SPI memories at the level of the chip select and the
 * clocked bytes, as an MMOD (or MMOD-D) presents them to the programmer:
 * NOR flash (JEDEC ID, SFDP, 4-byte opcodes, block protection), SST26
 * SuperFlash (locked at power-up, ULBPR), ST M95P page EEPROM (0x0A page
 * write), F-RAM (Fujitsu and Cypress IDs, or none).
 *
 * Like a real device: a command starts with the first byte after the
 * chip select falls; WREN, WRDI, programs, erases and status writes take
 * effect when it rises; a program or erase needs the write-enable latch
 * and clears it; while busy, everything but RDSR is ignored; a device
 * with a stuck chip select never sees it rise.
 */

#ifndef MEMSIM_H
#define MEMSIM_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { SIM_NOR, SIM_SST26, SIM_M95P, SIM_FRAM };

struct mem {
	int present, type;
	uint8_t id[9];
	int no_id;                  /* RDID: MISO not driven */
	uint8_t *mem;
	uint32_t size, page, sector;
	int ab;                     /* address bytes of the 3-byte commands (2 or 3) */
	uint8_t sfdp[256];
	int has_sfdp;
	int stuck;                  /* chip select stuck: always selected */
	uint8_t bp;                 /* status register bits 2-4 (NOR, F-RAM, EEPROM) */
	int locked;                 /* SST26: global block protection */

	/* state */
	int selected, nbytes, driving;
	uint8_t cmd;
	uint32_t addr;
	int nab;                    /* address bytes of this command */
	int wel, wip;
	uint8_t pbuf[512];
	int plen;
	uint32_t paddr;

	/* what it saw */
	int programs, erases, chip_erases, wrsr, ulbpr, stray, ignored_busy, selects;
	int cmd_count[256];
};

static void mem_init(struct mem *m, int type, uint32_t size, const uint8_t *id, int idn)
{
	memset(m, 0, sizeof(*m));
	m->present = 1;
	m->type = type;
	m->size = size;
	m->mem = malloc(size);
	memset(m->mem, 0xff, size);
	if (id) memcpy(m->id, id, idn);
	else m->no_id = 1;
	m->page = type == SIM_M95P ? 512 : 256;
	m->sector = 4096;
	m->ab = size <= 0x10000 && type == SIM_FRAM ? 2 : 3;
	if (type == SIM_SST26) m->locked = 1;
}

static void mem_free(struct mem *m)
{
	free(m->mem);
	m->mem = NULL;
}

static int mem_protected(const struct mem *m)
{
	return m->type == SIM_SST26 ? m->locked : m->bp != 0;
}

static void mem_deselect(struct mem *m)
{
	uint8_t c = m->cmd;
	if (!m->nbytes) return;
	if (m->wip && c != 0x05) return;        /* ignored while busy */
	switch (c) {
	case 0x06: m->wel = 1; break;
	case 0x04: m->wel = 0; break;
	case 0x02: case 0x12: case 0x0A:
		if (!m->wel || m->nbytes <= 1 + m->nab) break;
		m->wel = 0;
		if (mem_protected(m)) break;
		m->programs++;
		for (int i = 0; i < m->plen; i++) {
			uint32_t a;
			if (m->type == SIM_FRAM) a = (m->paddr + i) % m->size;
			else a = ((m->paddr & ~(m->page - 1)) | ((m->paddr + i) & (m->page - 1))) % m->size;
			if (m->type == SIM_FRAM || c == 0x0A) m->mem[a] = m->pbuf[i];
			else m->mem[a] &= m->pbuf[i];
		}
		if (m->type != SIM_FRAM) m->wip = 3;
		break;
	case 0x20: case 0x21:
		if (!m->wel || m->type == SIM_FRAM || m->nbytes < 1 + m->nab) break;
		m->wel = 0;
		if (mem_protected(m)) break;
		m->erases++;
		memset(m->mem + (m->addr % m->size & ~(m->sector - 1)), 0xff, m->sector);
		m->wip = 5;
		break;
	case 0xC7:
		if (!m->wel || m->type == SIM_FRAM) break;
		m->wel = 0;
		if (mem_protected(m)) break;
		m->chip_erases++;
		memset(m->mem, 0xff, m->size);
		m->wip = 8;
		break;
	case 0x01:
		if (!m->wel || m->nbytes < 2) break;
		m->wel = 0;
		m->wrsr++;
		m->bp = (m->pbuf[0] >> 2) & 7;
		if (m->type != SIM_FRAM) m->wip = 2;
		break;
	case 0x98:
		if (m->type != SIM_SST26 || !m->wel) break;
		m->wel = 0;
		m->ulbpr++;
		m->locked = 0;
		break;
	}
}

static void mem_select(struct mem *m, int sel)
{
	if (m->stuck && m->selected) return;    /* never sees the rise */
	if (sel == m->selected) return;
	m->selected = sel;
	if (sel) {
		m->nbytes = 0;
		m->selects++;
		return;
	}
	mem_deselect(m);
}

/* one byte clocked; *drv set if the device drives MISO */
static uint8_t mem_byte(struct mem *m, uint8_t in, int *drv)
{
	int k = m->nbytes++;
	*drv = 0;
	if (k == 0) {
		m->cmd = in;
		m->cmd_count[in]++;
		m->addr = 0;
		m->plen = 0;
		m->nab = (in == 0x13 || in == 0x12 || in == 0x21) ? 4 : (in == 0x5A ? 3 : m->ab);
		if (m->wip && in != 0x05) m->ignored_busy++;
		return 0xff;
	}
	if (m->wip && m->cmd != 0x05) return 0xff;
	switch (m->cmd) {
	case 0x9F:
		if (m->no_id) return 0xff;
		*drv = 1;
		return k - 1 < 9 ? m->id[k - 1] : 0x00;
	case 0x05: {
		*drv = 1;
		uint8_t sr = (uint8_t)((m->wip ? 1 : 0) | (m->wel ? 2 : 0));
		if (m->type != SIM_SST26) sr |= (uint8_t)(m->bp << 2);
		if (m->wip) m->wip--;
		return sr;
	}
	case 0x72:
		if (m->type != SIM_SST26) return 0xff;
		*drv = 1;
		return m->locked ? 0xff : 0x00;
	case 0x03: case 0x13: case 0x5A:
		if (k <= m->nab) {
			m->addr = (m->addr << 8) | in;
			return 0xff;
		}
		if (m->cmd == 0x5A) {
			if (!m->has_sfdp) return 0xff;
			if (k == m->nab + 1) return 0xff;       /* dummy */
			*drv = 1;
			return m->sfdp[(m->addr + (k - m->nab - 2)) & 0xff];
		}
		*drv = 1;
		return m->mem[(m->addr + (uint32_t)(k - m->nab - 1)) % m->size];
	case 0x02: case 0x12: case 0x0A:
		if (k <= m->nab) {
			m->paddr = (m->paddr << 8) | in;
			if (k == 1) m->paddr = in;
			return 0xff;
		}
		if (m->plen < (int)sizeof(m->pbuf)) m->pbuf[m->plen++] = in;
		return 0xff;
	case 0x20: case 0x21:
		if (k <= m->nab) m->addr = (m->addr << 8) | in;
		return 0xff;
	case 0x01:
		if (m->plen < 1) m->pbuf[m->plen++] = in;
		return 0xff;
	default:
		m->stray++;
		return 0xff;
	}
}

/* An SFDP table: size bytes, the 4 KB erase with 0x20, page 256, 3-byte */
static inline void mem_sfdp(struct mem *m)
{
	uint8_t *t = m->sfdp;
	memset(t, 0xff, sizeof(m->sfdp));
	t[0] = 'S'; t[1] = 'F'; t[2] = 'D'; t[3] = 'P';
	t[4] = 6; t[5] = 1; t[6] = 0; t[7] = 0xff;
	t[8] = 0x00; t[9] = 6; t[10] = 1; t[11] = 16;
	t[12] = 0x30; t[13] = 0; t[14] = 0; t[15] = 0xff;
	uint32_t dw[16];
	memset(dw, 0, sizeof(dw));
	dw[0] = 0x00002001;                     /* 4 KB erase, 0x20; 3-byte only */
	dw[1] = m->size * 8u - 1;
	dw[7] = 0x520F200C;
	dw[8] = 0x0000D810;
	dw[10] = 0x80;                          /* page 2^8 */
	for (int i = 0; i < 16; i++)
		for (int b = 0; b < 4; b++) t[0x30 + 4 * i + b] = (uint8_t)(dw[i] >> (8 * b));
	m->has_sfdp = 1;
}

#endif
