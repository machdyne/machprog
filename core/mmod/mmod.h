/*
 * core/mmod: MMOD memory modules (SPI NOR flash, SuperFlash, EEPROM,
 * F-RAM; MMOD and the two-device MMOD-D) over bus/mp_spi.h.
 * See docs/mmod.md.
 *
 * Portable, freestanding C99: no allocation, no stdio. The host runs it
 * through a USB programmer (host/mmodbus.c); a local bus (spidev,
 * Werkzeug, Zeitlos) runs it on mp_spi's xfer alone.
 *
 * Based on Zeitlos's zmmod (sw/common/zmmod.[ch]), whose rules it keeps:
 *
 *  - THE PROFILE IS THE API. Devices differ in whether a write needs an
 *    erase, whether writes stop at a page boundary, whether there is a
 *    busy flag, how many bytes an address takes. struct mmod_profile
 *    says all of it, every operation reads it, and every field may be
 *    corrected by the caller. Detection fills it in when it can.
 *
 *  - DETECTION IS SOMETIMES IMPOSSIBLE. A device without an ID (small
 *    F-RAM, 25xx EEPROMs) and an empty socket both read 00 for RDID.
 *    Unlike zmmod this core can tell them apart without writing: a
 *    device answers WREN/RDSR/WRDI (the write-enable latch goes on and
 *    off again), an empty socket does not. But its class and size still
 *    have to come from the caller: MMOD_E_NOID.
 *
 *  - ADDRESSES ARE 2, 3 OR 4 BYTES, and over 16 MB four bytes are used
 *    through the 4-byte opcodes (0x13, 0x12, 0x21), never EN4B, which
 *    leaves a mode set that outlives this program.
 *
 *  - WRITES REFUSE AN UNCONFIRMED PROFILE (one neither detected nor set
 *    by the caller, m->confirmed) and a chip select that failed its
 *    check (m->select_ok): a device that is always selected takes every
 *    clock edge as a command.
 *
 * Added here: MMOD-D (the device, m->dev), the size and layout from SFDP,
 * Fujitsu and Cypress F-RAM sizes from their IDs, SST26 SuperFlash (the
 * global block-protection unlock), page EEPROM (ST M95P: page write
 * 0x0A, no erase), CRCs computed on the bus, and mmod_write(), the
 * writer that compares sector CRCs and moves only what differs.
 */

#ifndef MMOD_H
#define MMOD_H

#include <stdint.h>
#include "mp_spi.h"

/* results */
#define MMOD_OK             0
#define MMOD_E_IO          -1   /* the bus failed */
#define MMOD_E_NODEV       -2   /* nothing answers */
#define MMOD_E_NOID        -3   /* a device answers, but has no ID: set the profile */
#define MMOD_E_PROFILE     -4   /* the profile is unconfirmed, or does not allow this */
#define MMOD_E_RANGE       -5   /* outside the device */
#define MMOD_E_TIMEOUT     -6   /* the busy flag never cleared */
#define MMOD_E_VERIFY      -7   /* the data read back is not the data written */
#define MMOD_E_SELECT      -8   /* the chip select check failed */
#define MMOD_E_PROTECTED   -9   /* the status register's block protection is on */
#define MMOD_E_NOWEL      -10   /* the device would not enable writing */
#define MMOD_E_ALIGN      -11   /* an erase not on sector boundaries */
#define MMOD_E_READ       -12   /* reads of the memory disagree with its CRC */

/* classes */
#define MMOD_UNKNOWN        0
#define MMOD_NOR            1   /* erase before write; page-limited; busy flag */
#define MMOD_FRAM           2   /* no erase, no page limit, no busy flag */
#define MMOD_EEPROM         3   /* no erase (a page write overwrites); page-limited; busy flag */

/* where the profile came from */
#define MMOD_SRC_NONE       0
#define MMOD_SRC_JEDEC      1   /* the JEDEC ID's capacity byte */
#define MMOD_SRC_SFDP       2   /* the device's SFDP tables */
#define MMOD_SRC_ID         3   /* a vendor's ID format (Fujitsu, Cypress F-RAM; SST26; ST M95P) */
#define MMOD_SRC_USER       4   /* set by the caller */

/* unlock before writing */
#define MMOD_UNLOCK_NONE    0
#define MMOD_UNLOCK_ULBPR   1   /* SST26: WREN, 0x98 (global block-protection unlock) */

#define MMOD_ID_LEN         9   /* the RDID bytes kept: room for 6 continuation codes */

struct mmod_profile {
	uint8_t cls;            /* MMOD_NOR, ... */
	uint8_t source;         /* MMOD_SRC_* */
	const char *family;     /* "SPI NOR flash", "SST26 SuperFlash", ... (static) */
	uint32_t size;          /* bytes; 0 unknown */
	uint8_t addr_bytes;     /* 2, 3 or 4 */
	uint32_t page;          /* program granularity; 0: no limit */
	uint32_t sector;        /* erase granularity; 0: no erase */
	uint8_t read_cmd;       /* 0x03 or 0x13 */
	uint8_t prog_cmd;       /* 0x02, 0x12 (4-byte), 0x0A (M95P page write) */
	uint8_t erase_cmd;      /* 0x20, 0x21 (4-byte), ...; with sector */
	uint8_t has_wip;        /* poll the busy flag after a write */
	uint8_t needs_erase;    /* a 0 bit cannot be written back to 1 */
	uint8_t unlock;         /* MMOD_UNLOCK_* */
	uint8_t bp_mask;        /* status register bits that protect blocks */
	uint32_t prog_ms;       /* timeouts */
	uint32_t erase_ms;
	uint32_t chip_ms;
};

struct mmod {
	const struct mp_spi *bus;
	int dev;                /* 0, or 1: the second device of an MMOD-D */
	uint8_t id[MMOD_ID_LEN];
	struct mmod_profile p;
	uint8_t confirmed;      /* the profile describes the device (detected or set) */
	uint8_t select_ok;      /* mmod_check_select() passed */
	uint8_t sfdp;           /* the device has SFDP tables */
};

/* progress: phase "erase", "write", "verify", "read", ...; done of total bytes */
typedef void (*mmod_progress_fn)(void *ctx, const char *phase, uint32_t done, uint32_t total);

void mmod_init(struct mmod *m, const struct mp_spi *bus, int dev);

/* RDID (0x9F), MMOD_ID_LEN bytes, MISO pulled down (an absent device: 00) */
int mmod_read_id(struct mmod *m, uint8_t id[MMOD_ID_LEN]);

/* Identify the device and fill in m->p: MMOD_OK (confirmed if the size
 * and layout are known), MMOD_E_NODEV, or MMOD_E_NOID (it answers but
 * has no ID: the caller sets the profile, mmod_set_profile()). Also runs
 * mmod_check_select(). */
int mmod_detect(struct mmod *m);

/* the profile of a class, for devices without an ID (or to correct a
 * detection): size and the address width; page and sector 0: the
 * class's defaults. Marks the profile confirmed. */
int mmod_set_profile(struct mmod *m, int cls, uint32_t size, int addr_bytes,
                     uint32_t page, uint32_t sector);

/* correct a detected profile: any of size, address width, page, sector
 * (0: keep); the class and its opcodes stay. Marks it confirmed. */
int mmod_adjust(struct mmod *m, uint32_t size, int addr_bytes, uint32_t page,
                uint32_t sector);

/* The chip select check: WRDI, RDSR (WEL clear), WREN, RDSR (WEL set),
 * WRDI, RDSR (clear). A write enable latches on the deselect edge, so a
 * device whose chip select is stuck (always selected) fails, and so does
 * an empty socket. Sets m->select_ok. Touches only this device. */
int mmod_check_select(struct mmod *m);

/* is something in the socket at this device (an ID, or the check above) */
int mmod_present(struct mmod *m);

int mmod_status(struct mmod *m, uint8_t *sr);          /* RDSR */
/* the block-protection bits set (0: none), from the status register */
int mmod_protection(struct mmod *m, uint8_t *bits);
/* clear the block protection: SST26 ULBPR; otherwise the BP bits of the
 * status register (WRSR, one byte, the other bits kept) */
int mmod_unprotect(struct mmod *m);

/* read n bytes at addr (any n: split into the bus's transfers) */
int mmod_read(struct mmod *m, uint32_t addr, uint8_t *buf, uint32_t n);

/* CRC-32 (as zlib's crc32) of count blocks of block bytes from addr */
int mmod_crc_blocks(struct mmod *m, uint32_t addr, uint32_t block, unsigned count,
                    uint32_t *crcs);
/* CRC-32 of one range of any length */
int mmod_crc(struct mmod *m, uint32_t addr, uint32_t n, uint32_t *crc,
             mmod_progress_fn fn, void *ctx);

/* program n bytes (split at pages; no erase; no checks of what is there) */
int mmod_program(struct mmod *m, uint32_t addr, const uint8_t *data, uint32_t n);
/* erase the sector at addr (which must be its start) */
int mmod_erase_sector(struct mmod *m, uint32_t addr);
/* erase [addr, addr+n): whole sectors (MMOD_E_ALIGN otherwise); on a
 * device without erase, write 0xFF */
int mmod_erase(struct mmod *m, uint32_t addr, uint32_t n, mmod_progress_fn fn, void *ctx);

/* is [addr, addr+n) all 0xFF? MMOD_OK if so, MMOD_E_VERIFY if not, with
 * the first offset that is not */
int mmod_blank(struct mmod *m, uint32_t addr, uint32_t n, uint32_t *first_bad,
               mmod_progress_fn fn, void *ctx);

/* does [addr, addr+n) hold data? MMOD_E_VERIFY and the first differing
 * offset if not. CRCs on the bus; only a differing block is read. */
int mmod_verify(struct mmod *m, uint32_t addr, const uint8_t *data, uint32_t n,
                uint32_t *first_bad, mmod_progress_fn fn, void *ctx);

/* the writer's unit: the sector of an erasable device, else 4096 */
uint32_t mmod_unit(const struct mmod *m);

#define MMOD_W_FULL         (1u << 0)   /* rewrite every unit, even unchanged ones */
#define MMOD_W_NO_VERIFY    (1u << 1)
#define MMOD_W_NO_PRESERVE  (1u << 2)   /* partial sectors: the rest becomes 0xFF */
#define MMOD_W_DRY_RUN      (1u << 3)   /* plan only: compare, change nothing */

struct mmod_write_stats {
	uint32_t units;         /* units the range touches */
	uint32_t same;          /* ... already holding the data: skipped */
	uint32_t erased;        /* sectors erased */
	uint32_t programmed;    /* pages (or pieces) programmed */
	uint32_t blank_skipped; /* pages all 0xFF after an erase: not programmed */
	uint32_t preserved;     /* partial sectors whose other bytes were kept */
	uint32_t bytes;         /* bytes programmed */
};

/* Write data to [addr, addr+n): for each unit (mmod_unit), compare the
 * CRC on the device with the new contents and skip it if equal; on an
 * erasable device, keep the bytes of partial sectors outside the range
 * (read first; MMOD_W_NO_PRESERVE: 0xFF instead), erase only sectors
 * that are not blank, and program only pages that are not all 0xFF; then
 * verify by CRC. scratch: mmod_unit() bytes. Refuses an unconfirmed
 * profile, a failed chip select check and block protection. */
int mmod_write(struct mmod *m, uint32_t addr, const uint8_t *data, uint32_t n,
               unsigned flags, uint8_t *scratch, struct mmod_write_stats *st,
               uint32_t *first_bad, mmod_progress_fn fn, void *ctx);

/* the erase of the whole device in one command (NOR: 0xC7) */
int mmod_erase_chip(struct mmod *m);

/* read 16 bytes at addr with 2, 3 and 4 address bytes */
int mmod_probe_widths(struct mmod *m, uint32_t addr, uint8_t out[3][16]);

/* CRC-32 as zlib's: crc32(crc, p, n); and crc32_combine */
uint32_t mmod_crc32(uint32_t crc, const uint8_t *p, uint32_t n);
uint32_t mmod_crc32_ff(uint32_t n);         /* of n bytes of 0xFF */
uint32_t mmod_crc32_combine(uint32_t crc1, uint32_t crc2, uint32_t len2);

const char *mmod_strerror(int e);
const char *mmod_class_name(int cls);
const char *mmod_source_name(int src);
const char *mmod_vendor(const uint8_t id[MMOD_ID_LEN]);

#endif
