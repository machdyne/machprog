/*
 * bsl: the MSP430 FRAM bootloader (ROM BSL) over I2C, as the host of
 * TI's protocol (SLAU550, "MSP430 FRAM Devices Bootloader (BSL)").
 *
 * The BSL is an I2C target at 0x48. On an MSP430FR2433 its pins are
 * P1.3 (SCL) and P1.2 (SDA): on the LS30 these are the Sechs pins A and B,
 * so a programmer's Sechs bus reaches it with no other wires. The BSL
 * runs when the chip is blank (reset vector 0xFFFF), when firmware jumps
 * to 0x1000, or after the TEST/RST entry sequence. It goes to sleep after
 * about 10 s without traffic (a power cycle starts it again).
 *
 * A packet is 0x80, the length (low byte first), the core command (CMD
 * and its data), and a CRC-CCITT (0x1021, seed 0xFFFF) of the core
 * command, low byte first. The host writes a packet in one transaction,
 * then reads the BSL's answer in another: an acknowledgment byte (0x00:
 * the packet was good), then, for most commands, a packet of its own.
 *
 * Most commands work only after the password: the 32 bytes at 0xFFE0-
 * 0xFFFF (the interrupt vectors) of what is on the chip. A blank chip's
 * password is 32 x 0xFF. A WRONG PASSWORD ERASES THE CHIP (all code FRAM
 * and the information memory). Mass erase needs no password.
 *
 * Status: works on an LS30 from a Werkzeug (probe, password, version,
 * read, write, CRC, flash); tested further against a simulated BSL
 * (host/test/bslsim.h).
 *
 * Portable C99, freestanding: no allocation, no stdio.
 */

#ifndef MSP430_BSL_H
#define MSP430_BSL_H

#include <stdint.h>
#include "mp_i2c.h"

#define BSL_ADDR            0x48    /* the BSL's default I2C address */

/* the core commands (SLAU550 section 4) */
#define BSL_CMD_RX_BLOCK    0x10    /* write memory; answers a message */
#define BSL_CMD_PASSWORD    0x11
#define BSL_CMD_MASS_ERASE  0x15
#define BSL_CMD_CRC         0x16    /* CRC-CCITT of a memory range */
#define BSL_CMD_LOAD_PC     0x17    /* jump; no answer */
#define BSL_CMD_TX_BLOCK    0x18    /* read memory */
#define BSL_CMD_VERSION     0x19

#define BSL_RSP_DATA        0x3A    /* the answer carries data */
#define BSL_RSP_MSG         0x3B    /* the answer carries one message byte */

/* message bytes (after BSL_RSP_MSG) */
#define BSL_MSG_OK          0x00
#define BSL_MSG_WRITE_CHECK 0x01    /* written, but the CRC after it differs */
#define BSL_MSG_LOCKED      0x04    /* the password has not been given */
#define BSL_MSG_PASSWORD    0x05    /* wrong password: the chip is erased */
#define BSL_MSG_UNKNOWN     0x07    /* unknown command */

/* acknowledgment bytes (0x00 is ACK) */
#define BSL_ACK_OK          0x00
#define BSL_ACK_HEADER      0x51
#define BSL_ACK_CHECKSUM    0x52
#define BSL_ACK_SIZE_ZERO   0x53
#define BSL_ACK_SIZE_BIG    0x54
#define BSL_ACK_UNKNOWN     0x55
#define BSL_ACK_BAUD        0x56
#define BSL_ACK_SIZE        0x57

/* the most data per RX or TX block: the BSL takes up to 256, but a
 * programmer moves at most MP_I2C_MAX (112) bytes per read and 118 per
 * write, and a packet adds 7 (TX) or 9 (RX) bytes */
#define BSL_BLOCK           96

/* results of the bsl_* functions: >= 0 a BSL message byte (BSL_MSG_*),
 * below 0 one of these */
#define BSL_E_BUS          -1       /* the I2C transaction failed */
#define BSL_E_ABSENT       -2       /* nobody answers at the address */
#define BSL_E_NAK          -3       /* the BSL refused the packet (bsl.ack) */
#define BSL_E_FRAME        -4       /* the answer is not a valid packet */
#define BSL_E_CRC          -5       /* the answer's checksum is wrong */
#define BSL_E_ANSWER       -6       /* a valid packet, but not the expected one */
#define BSL_E_ARG          -7       /* a length or address the BSL cannot take */

/* how the answer is read (bsl.read_mode): SLAU550 leaves it open, so
 * the first hardware tests try each (machprog msp430 diag) */
#define BSL_READ_ONE        0   /* the whole answer in one read transaction */
#define BSL_READ_ACK        1   /* the acknowledgment alone, then the rest */
#define BSL_READ_BYTES      2   /* one transaction per byte */
#define BSL_READ_COMBINED   3   /* packet and answer in one transaction
                                 * (repeated start), the answer in one go */

struct bsl {
	struct mp_i2c *bus;
	int read_mode;          /* BSL_READ_* */
	uint8_t last[64];       /* the bytes of the last answer read (diagnosis) */
	uint32_t last_n;        /* how many arrived before it ended or failed */
	uint8_t pend[112];      /* BSL_READ_COMBINED: the packet not yet written */
	uint32_t pend_n;
	uint8_t addr;
	uint8_t ack;            /* the last acknowledgment byte (BSL_ACK_*) */
	uint8_t msg;            /* the last message byte, if there was one */
	int bus_err;            /* the last MP_I2C_R_* that failed */
	unsigned settle_ms;     /* the pause between a packet and its answer */
	unsigned tries;         /* how often an answer is read before giving up */
	/* optional: every packet out (dir 0) and every answer in (dir 1) */
	void (*trace)(void *ctx, int dir, const uint8_t *b, uint32_t n);
	void *trace_ctx;
};

void bsl_init(struct bsl *b, struct mp_i2c *bus, uint8_t addr);

/* the packet checksum and the CRC Check command's CRC: CRC-CCITT, 0x1021 */
uint16_t bsl_crc16(uint16_t crc, const uint8_t *d, uint32_t n);

/* is anyone at the address? 0 yes, BSL_E_ABSENT, BSL_E_BUS */
int bsl_probe(struct bsl *b);

/* the version: vendor, command interpreter, API, peripheral interface.
 * Like bsl_read and bsl_crc it needs the password first: a locked BSL
 * answers with a shorter message, the read waits for bytes that never
 * come, and the result is BSL_E_BUS (bus_err MP_I2C_R_STRETCH). */
int bsl_version(struct bsl *b, uint8_t v[4]);

/* the password: 32 bytes (bsl_password_blank() for a blank chip).
 * BSL_MSG_OK, or BSL_MSG_PASSWORD: the chip has erased itself. */
int bsl_password(struct bsl *b, const uint8_t pw[32]);
void bsl_password_blank(uint8_t pw[32]);

/* all code FRAM and the information memory; the password becomes blank */
int bsl_mass_erase(struct bsl *b);

/* n (1..BSL_BLOCK) bytes into memory at addr (20 bits) */
int bsl_write(struct bsl *b, uint32_t addr, const uint8_t *d, uint32_t n);

/* n (1..BSL_BLOCK) bytes from memory */
int bsl_read(struct bsl *b, uint32_t addr, uint8_t *d, uint32_t n);

/* the BSL's CRC of n (1..65535) bytes at addr */
int bsl_crc(struct bsl *b, uint32_t addr, uint32_t n, uint16_t *crc);

/* jump to addr (the reset vector's value starts the firmware); the BSL
 * does not answer */
int bsl_load_pc(struct bsl *b, uint32_t addr);

/* the packet for a command (cmd, then n bytes of d) into p, which holds
 * at least 5 + 1 + n bytes; its length */
uint32_t bsl_packet(uint8_t *p, uint8_t cmd, const uint8_t *d, uint32_t n);

/* a short English name for a result (for messages) */
const char *bsl_strerror(int r);

#endif
