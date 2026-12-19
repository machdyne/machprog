/*
 * bslsim: a simulated MSP430FR2433 ROM BSL on an I2C bus (mp_i2c), as
 * SLAU550 describes it: packets with a CRC-CCITT, an acknowledgment byte,
 * the password (the vectors at 0xFFE0), erasing itself on a wrong one,
 * mass erase, RX/TX data block, CRC check, version, load PC.
 *
 * An answer is read in one transaction of any length up to what it has;
 * a read longer than the answer stalls, as a real BSL holding SCL low
 * does, and the bus reports MP_I2C_R_STRETCH.
 *
 * Faults: bsim.busy (NAK the address of that many answer reads), bsim.corrupt (spoil
 * the next answer's checksum), bsim.ack_only_erase (mass erase answers
 * with the acknowledgment only, as some BSLs might).
 */

#ifndef BSLSIM_H
#define BSLSIM_H

#include <stdint.h>
#include <string.h>
#include "mp_i2c.h"

#define BS_INFO_LO  0x1800
#define BS_INFO_HI  0x1A00
#define BS_MAIN_LO  0xC400
#define BS_MAIN_HI  0x10000

static struct {
	int present;            /* the BSL runs (not after LOAD PC) */
	int unlocked;
	uint8_t mem[0x10000];
	uint8_t ans[300];       /* the pending answer */
	int ans_n, ans_pos;
	int busy, corrupt, ack_only_erase;
	int erases, wrong_passwords, packets;
	uint32_t pc;            /* LOAD PC's address, once it jumped */
	int cut_after;          /* > 0: the BSL stops answering after this many packets */
	uint32_t appear_at;     /* ms: nothing answers before (the module plugged in) */
	uint32_t rescue_ms;     /* > 0: an LS30's rescue window answers the first
	                           probe, then nothing for this long (the BSL starting) */
	uint32_t rescued_at;
	uint8_t addr;
} bsim;

static uint32_t bsim_ms;

static int bsim_fram(uint32_t a)
{
	return (a >= BS_INFO_LO && a < BS_INFO_HI) || (a >= BS_MAIN_LO && a < BS_MAIN_HI);
}

static uint16_t bsim_crc(uint16_t crc, const uint8_t *d, int n)
{
	while (n--) {
		crc ^= (uint16_t)(*d++ << 8);
		for (int i = 0; i < 8; i++)
			crc = (uint16_t)(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1);
	}
	return crc;
}

static void bsim_reset(void)
{
	memset(&bsim, 0, sizeof(bsim));
	memset(bsim.mem, 0, sizeof(bsim.mem));
	for (uint32_t a = 0; a < 0x10000; a++) if (bsim_fram(a)) bsim.mem[a] = 0xFF;
	bsim.present = 1;
	bsim.addr = 0x48;
}

static void bsim_erase(void)
{
	for (uint32_t a = 0; a < 0x10000; a++) if (bsim_fram(a)) bsim.mem[a] = 0xFF;
	bsim.erases++;
	bsim.unlocked = 0;
}

/* the answer: ack, and a core response (n bytes) unless n < 0 */
static void bsim_answer(uint8_t ack, const uint8_t *core, int n)
{
	bsim.ans_pos = 0;
	bsim.ans[0] = ack;
	bsim.ans_n = 1;
	if (ack || n < 0) return;
	bsim.ans[1] = 0x80;
	bsim.ans[2] = (uint8_t)n;
	bsim.ans[3] = (uint8_t)(n >> 8);
	memcpy(bsim.ans + 4, core, n);
	uint16_t c = bsim_crc(0xFFFF, core, n);
	if (bsim.corrupt) { c ^= 1; bsim.corrupt = 0; }
	bsim.ans[4 + n] = (uint8_t)c;
	bsim.ans[5 + n] = (uint8_t)(c >> 8);
	bsim.ans_n = 6 + n;
}

static void bsim_msg(uint8_t m)
{
	uint8_t c[2] = { 0x3B, m };
	bsim_answer(0, c, 2);
}

static void bsim_packet(const uint8_t *p, int n)
{
	bsim.packets++;
	if (n < 6 || p[0] != 0x80) { bsim_answer(0x51, 0, -1); return; }
	int len = p[1] | p[2] << 8;
	if (!len) { bsim_answer(0x53, 0, -1); return; }
	if (len > 260) { bsim_answer(0x54, 0, -1); return; }
	if (n != len + 5) { bsim_answer(0x57, 0, -1); return; }
	uint16_t c = bsim_crc(0xFFFF, p + 3, len);
	if (p[3 + len] != (uint8_t)c || p[4 + len] != (uint8_t)(c >> 8)) {
		bsim_answer(0x52, 0, -1);
		return;
	}
	const uint8_t *d = p + 4;
	int dn = len - 1;
	uint8_t cmd = p[3];
	uint32_t a = dn >= 3 ? (uint32_t)(d[0] | d[1] << 8 | d[2] << 16) : 0;
	uint8_t r[300];

	if (cmd == 0x11) {                          /* RX password */
		if (dn != 32) { bsim_msg(0x07); return; }
		if (!memcmp(d, bsim.mem + 0xFFE0, 32)) {
			bsim.unlocked = 1;
			bsim_msg(0x00);
		} else {
			bsim.wrong_passwords++;
			bsim_erase();
			bsim_msg(0x05);
		}
		return;
	}
	if (cmd == 0x15) {                          /* mass erase */
		bsim_erase();
		if (bsim.ack_only_erase) bsim_answer(0, 0, -1);
		else bsim_msg(0x00);
		return;
	}
	if (!bsim.unlocked && (cmd == 0x10 || cmd == 0x1B || cmd == 0x16 || cmd == 0x17 ||
	                       cmd == 0x18 || cmd == 0x19)) {
		bsim_msg(0x04);
		return;
	}
	switch (cmd) {
	case 0x10:                                  /* RX data block */
		if (dn < 4) { bsim_msg(0x07); return; }
		for (int i = 3; i < dn; i++)
			if (a + i - 3 < 0x10000 && bsim_fram(a + i - 3)) bsim.mem[a + i - 3] = d[i];
		/* a write check: what is there now equals what was sent */
		for (int i = 3; i < dn; i++)
			if (a + i - 3 >= 0x10000 || bsim.mem[a + i - 3] != d[i]) {
				bsim_msg(0x01);
				return;
			}
		bsim_msg(0x00);
		return;
	case 0x18: {                                /* TX data block */
		int m = dn >= 5 ? d[3] | d[4] << 8 : 0;
		if (!m || m > 256) { bsim_msg(0x07); return; }
		r[0] = 0x3A;
		for (int i = 0; i < m; i++) r[1 + i] = a + i < 0x10000 ? bsim.mem[a + i] : 0;
		bsim_answer(0, r, 1 + m);
		return;
	}
	case 0x16: {                                /* CRC check */
		int m = dn >= 5 ? d[3] | d[4] << 8 : 0;
		if (!m || a + m > 0x10000) { bsim_msg(0x07); return; }
		uint16_t k = bsim_crc(0xFFFF, bsim.mem + a, m);
		r[0] = 0x3A;
		r[1] = (uint8_t)k;
		r[2] = (uint8_t)(k >> 8);
		bsim_answer(0, r, 3);
		return;
	}
	case 0x19:                                  /* version */
		r[0] = 0x3A; r[1] = 0x00; r[2] = 0x08; r[3] = 0x08; r[4] = 0x1A;
		bsim_answer(0, r, 5);
		return;
	case 0x17:                                  /* load PC: no answer */
		bsim.pc = a;
		bsim.present = 0;
		bsim.ans_n = 0;
		return;
	default:
		bsim_msg(0x07);
	}
}

/* the bus */
static int bsim_xfer(void *ctx, uint8_t addr, const uint8_t *w, uint32_t wn,
                     uint8_t *r, uint32_t rn)
{
	struct mp_i2c *bus = ctx;
	if (wn > bus->max_xfer || rn > bus->max_xfer) return MP_I2C_R_IO;
	if (!bsim.present || addr != bsim.addr || bsim_ms < bsim.appear_at) return MP_I2C_R_NAK_ADDR;
	if (bsim.rescue_ms) {
		if (!bsim.rescued_at) {
			bsim.rescued_at = bsim_ms ? bsim_ms : 1;   /* the firmware: ACK, jump */
			return MP_I2C_R_OK;
		}
		if (bsim_ms < bsim.rescued_at + bsim.rescue_ms) return MP_I2C_R_NAK_ADDR;
	}
	/* still busy with the last command: the answer's address is NAKed */
	if (bsim.busy && rn && !wn) { bsim.busy--; return MP_I2C_R_NAK_ADDR; }
	if (bsim.cut_after && bsim.packets >= bsim.cut_after) { bsim.present = 0; return MP_I2C_R_NAK_ADDR; }
	if (wn) bsim_packet(w, (int)wn);
	if (rn) {
		if (bsim.ans_pos + (int)rn > bsim.ans_n) {     /* waits for bytes never sent */
			bsim.ans_n = 0;
			return MP_I2C_R_STRETCH;
		}
		memcpy(r, bsim.ans + bsim.ans_pos, rn);
		bsim.ans_pos += (int)rn;
	}
	return MP_I2C_R_OK;
}

static uint32_t bsim_now(void *ctx) { (void)ctx; return bsim_ms; }
static void bsim_idle(void *ctx) { (void)ctx; bsim_ms++; }

static void bsim_bus(struct mp_i2c *b)
{
	memset(b, 0, sizeof(*b));
	b->ctx = b;
	b->xfer = bsim_xfer;
	b->now_ms = bsim_now;
	b->idle = bsim_idle;
	b->max_xfer = 112;      /* MP_I2C_MAX */
	b->khz = 10;
}

#endif
