/*
 * mp_spi: the SPI bus as the target cores see it (core/mmod).
 *
 * Status: in use (phase 2): core/mmod runs on it; the host implements it
 * over a USB programmer (host/mmodbus.c); a Linux spidev or a Werkzeug
 * implementation would provide xfer alone. See docs/architecture.md.
 *
 * A bus offers a primitive (xfer) and, optionally, accelerated operations
 * that run next to the device (op, crc32). A core uses an accelerated
 * operation when the bus has one and falls back to xfer when it does not,
 * so the same core runs:
 *   - on the host through a USB programmer (Schnecke: the accelerated
 *     operations run in the programmer, the slow USB link carries only
 *     data and results),
 *   - on a host with a local bus (Linux spidev, Zeitlos, Werkzeug).
 *
 * Portable C99, freestanding: no allocation, no stdio.
 *
 * -- Devices and the chip select: MMOD and MMOD-D --
 *
 * An MMOD has one device, selected while SS is low. An MMOD-D has two:
 * device 0 is selected while SS is low, device 1 while SS is HIGH (an
 * inverter on the module). So on an MMOD-D one device is ALWAYS
 * selected, and the bus must never clock outside a transaction.
 *
 * The rules every implementation of this interface follows (the
 * Schnecke's in fw/common/spicmds.c, tested in host/test/spi_test.c):
 *   1. SCK is driven to its idle level (mode 0: low) from the moment the
 *      bus is enabled; no edge on SCK outside a transaction.
 *   2. SS rests high: nothing selected on an MMOD; on an MMOD-D device 1
 *      selected but idle.
 *   3. Every transaction starts with an edge into its device's level and
 *      ends with an edge out of it, because SPI memories start a command
 *      on the select edge and run programs and erases on the deselect
 *      edge: device 0 is high -> low ... -> high; device 1 is
 *      high -> low -> high ... -> low -> high (device 0 sees a select with
 *      no clock, which no SPI memory acts on).
 *   4. MP_SPI_KEEP leaves the device selected after the transfer, for
 *      transactions split across calls; the next call on the same
 *      device continues it, one on the other device (or op, crc32) ends
 *      it first.
 *
 * Detecting the second device is the core's job (docs/mmod.md): read the
 * ID with dev 1, with MISO pulled down (MP_SPI_PULLDOWN); a plain MMOD
 * deselects its only device while SS is high, so MISO reads 0x00.
 */

#ifndef MP_SPI_H
#define MP_SPI_H

#include <stdint.h>

/* results */
#define MP_SPI_OK        0
#define MP_SPI_E_IO       -1      /* the bus or the link failed */
#define MP_SPI_E_TIMEOUT  -2      /* the busy flag never cleared */
#define MP_SPI_E_RANGE    -3      /* a length the bus cannot do in one call */
#define MP_SPI_E_NOWEL    -4      /* op: the write enable did not take */

/* xfer flags */
#define MP_SPI_KEEP      (1u << 0)  /* leave the device selected (rule 4) */
#define MP_SPI_PULLDOWN  (1u << 1)  /* MISO pulled down for this transfer */

/* A read command: cmd, addr_bytes of address (most significant first),
 * dummy bytes, then data. */
struct mp_spi_read {
	uint8_t cmd;            /* 0x03, 0x13 (4-byte read), ... */
	uint8_t addr_bytes;     /* 0-4 */
	uint8_t dummy;          /* dummy bytes after the address */
};

/* A write-type operation, as the bus runs it:
 *   if wren: [wren]; if check_wel: [status_cmd] must show bit 1 (WEL) set
 *   [cmd][addr_bytes of addr][n data bytes]   (n may be 0: an erase)
 *   if poll: [status_cmd] -> status until (status & busy_mask) == 0,
 *   for at most timeout_ms */
struct mp_spi_op {
	uint8_t wren;           /* 0x06, or 0 for none */
	uint8_t check_wel;      /* 1: check the write enable took */
	uint8_t cmd;            /* 0x02 page program, 0x20 erase, 0x98 unlock, ... */
	uint8_t addr_bytes;     /* 0-4 */
	uint8_t status_cmd;     /* 0x05 */
	uint8_t poll;           /* 1: wait for the busy flag (0: F-RAM) */
	uint8_t busy_mask;      /* 0x01 (WIP) */
	uint32_t timeout_ms;
};

struct mp_spi {
	void *ctx;

	/* one transaction on device dev (0, or 1 on an MMOD-D): write wn
	 * bytes, then read rn bytes (sending 0xFF); either may be 0 */
	int (*xfer)(void *ctx, int dev, const uint8_t *w, uint32_t wn,
	            uint8_t *r, uint32_t rn, unsigned flags);

	/* optional (NULL if the bus does not offer it): the operation above,
	 * with n <= max_op bytes of data (which must not cross a page) */
	int (*op)(void *ctx, int dev, const struct mp_spi_op *op,
	          uint32_t addr, const uint8_t *data, uint32_t n);

	/* optional: the CRC-32 (as zlib's crc32) of each of count
	 * consecutive blocks of block bytes, from addr; count <= max_crc */
	int (*crc32)(void *ctx, int dev, const struct mp_spi_read *rd,
	             uint32_t addr, uint32_t block, unsigned count, uint32_t *crcs);

	/* needed by the fallbacks for op without the bus's: milliseconds
	 * from any start (for the busy timeout); NULL: count polls instead */
	uint32_t (*now_ms)(void *ctx);

	uint32_t max_xfer;      /* the most one xfer moves each way; 0: no limit */
	uint32_t max_op;        /* the most data one op takes */
	unsigned max_crc;       /* the most blocks one crc32 call does */
};

#endif
