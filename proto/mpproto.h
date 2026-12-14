/*
 * The machprog USB protocol: shared by the programmers' firmware
 * (fw/ch32v003: Wolfskralle, Schnecke; later Werkzeug) and the host
 * (host/machprog). See docs/protocol.md.
 *
 * Version 8 is the Wolfskralle protocol (version 7) plus: a board ID per
 * board, a capability bitmap and the button in INFO, the UNSUPPORTED
 * status, and command ranges reserved for the targets still to come.
 *
 * Every request and every reply is one HID feature report of
 * MP_REPORT_LEN bytes (the report ID included):
 *
 *   [0]    report ID (MP_REPORT_ID)
 *   [1]    seq      chosen by the host; a reply carries its request's seq
 *   [2]    cmd      MP_CMD_*; a reply carries its request's cmd
 *   [3]    status   0 in requests; MP_ST_* in replies
 *   [4]    len      payload bytes (0..MP_PAYLOAD_MAX)
 *   [5]    check    0 in requests; in replies, the low byte of the
 *                   request's CRC (ties a reply to one exact request)
 *   [6..7] crc      CRC-16/CCITT-FALSE over bytes 1..5 and the payload,
 *                   little endian
 *   [8..]  payload  little-endian fields
 */

#ifndef MPPROTO_H
#define MPPROTO_H

#include <stdint.h>

#define MP_USB_VID          0x1209
#define MP_USB_PID          0x0001      /* pid.codes test PID: see docs */
#define MP_PROTO_VERSION    8

/* The USB product strings of the boards (the test PID is shared, so the
 * host also matches these) */
#define MP_PRODUCT_NAMES    "Wolfskralle", "Schnecke", "Werkzeug"

#define MP_REPORT_ID        0x01        /* 0xFD belongs to rv003usb (reboot) */
#define MP_REPORT_LEN       128
#define MP_HDR_LEN          8
#define MP_PAYLOAD_MAX      (MP_REPORT_LEN - MP_HDR_LEN)

/* commands */
#define MP_CMD_INFO         0x01
#define MP_CMD_PING         0x02
#define MP_CMD_POWER        0x03
#define MP_CMD_LED          0x04
#define MP_CMD_SWIO         0x10    /* SWIO on/off */
#define MP_CMD_SWIO_TIMING  0x11    /* get or set the SWIO timing */
#define MP_CMD_DMI          0x12    /* debug register reads and writes */
#define MP_CMD_SWIO_TEST    0x13    /* the link alone: write and read back */
#define MP_CMD_SWIO_RAW     0x14    /* one packet, with the measured pulses */
#define MP_CMD_CONNECT      0x20    /* connect, stop the core, identify */
#define MP_CMD_RESUME       0x21    /* restart the target's program */
#define MP_CMD_MEM_READ     0x22    /* read words of a stopped target */
#define MP_CMD_CRC32        0x23    /* CRC-32 of a range, read on the device */
#define MP_CMD_FLASH_BEGIN  0x30    /* unlock the flash of the identified chip */
#define MP_CMD_PAGE_LOAD    0x31    /* data into the device's page buffer */
#define MP_CMD_PAGE_WRITE   0x32    /* make a flash page hold the buffer */
#define MP_CMD_FLASH_END    0x33    /* lock the flash again */
#define MP_CMD_VERIFY_PAGES 0x34    /* which pages differ from their CRCs */
#define MP_CMD_PROFILE      0x40    /* where the time went */
#define MP_CMD_I2C          0x50    /* one I2C transaction on the Sechs bus */
#define MP_CMD_I2C_SCAN     0x51    /* which addresses answer on the Sechs bus */
#define MP_CMD_I2C_CONFIG   0x52    /* the Sechs bus clock (version 8) */
#define MP_CMD_SPI_CONFIG   0x60    /* SPI on the socket on/off, mode, clock */
#define MP_CMD_SPI_XFER     0x61    /* one SPI transaction (or part of one) */
#define MP_CMD_SPI_LOAD     0x62    /* data into the SPI buffer (the MMOD engine) */
#define MP_CMD_SPI_OP       0x63    /* write enable, command, address, buffer, busy poll */
#define MP_CMD_SPI_CRC      0x64    /* CRC-32 of consecutive blocks of the memory */
#define MP_CMD_JTAG_CONFIG  0x80    /* JTAG pins on/off, clock (MP_CAP_JTAG) */
#define MP_CMD_JTAG_SHIFT   0x81    /* clock bits with TMS and TDI, TDO back */
#define MP_CMD_JTAG_CLOCK   0x82    /* clock cycles with TMS and TDI fixed */

/* Reserved for what is still to come (docs/roadmap.md); a board without
 * the capability answers MP_ST_BAD_CMD:
 *   0x60-0x6F  SPI and the MMOD engine (MP_CAP_SPI)
 *   0x70-0x77  UART on Sechs pins C/D (MP_CAP_UART)
 *   0x83-0x8F  FPGA configuration and JTAG (MP_CAP_JTAG)
 *   0xF0-0xFF  board-specific, never relied on by the host */

/* status in replies */
#define MP_ST_OK            0x00
#define MP_ST_BUSY          0x01    /* still executing: ask again */
#define MP_ST_NO_REPLY      0x02    /* nothing executed since start */
#define MP_ST_BAD_FRAME     0x03    /* the request failed its CRC or length */
#define MP_ST_BAD_CMD       0x04    /* unknown command */
#define MP_ST_BAD_ARG       0x05    /* payload wrong for the command */
#define MP_ST_NO_POWER      0x06    /* SWIO needs target power on */
#define MP_ST_SWIO_ERR      0x07    /* a SWIO packet came back incomplete */
#define MP_ST_UNSUPPORTED   0x08    /* the command exists, but not on this board */

/* boards (INFO MP_INFO_BOARD) */
#define MP_BOARD_WOLFSKRALLE_V0 0x00
#define MP_BOARD_WOLFSKRALLE_V1 0x01
#define MP_BOARD_SCHNECKE       0x10
#define MP_BOARD_WERKZEUG       0x20    /* the RP2040 multi-tool (fw/rp2040) */

/* capabilities (INFO MP_INFO_CAPS): what the board can do; the host shows
 * only the commands a board supports */
#define MP_CAP_TPOWER       (1u << 0)   /* switches target power (POWER) */
#define MP_CAP_TRESET       (1u << 1)   /* drives the target's reset */
#define MP_CAP_SWIO         (1u << 2)   /* SWIO, DMI and the CH32 commands */
#define MP_CAP_I2C          (1u << 3)   /* the Sechs bus (I2C, I2C_SCAN) */
#define MP_CAP_SPI          (1u << 4)   /* SPI and the MMOD engine */
#define MP_CAP_UART         (1u << 5)   /* UART on Sechs pins C/D */
#define MP_CAP_BUTTON       (1u << 6)   /* a button (INFO MP_INFO_BUTTON) */
#define MP_CAP_SWIO_PIN_A   (1u << 7)   /* SWIO is on Sechs pin A (shared with SCL) */
#define MP_CAP_JTAG         (1u << 8)   /* JTAG (JTAG_CONFIG, JTAG_SHIFT, JTAG_CLOCK) */

/* POWER: request payload [op u8][monitor_ms u16] */
#define MP_POWER_OFF        0
#define MP_POWER_ON         1
#define MP_POWER_QUERY      2
#define MP_POWER_MON_MAX_MS 200

/* LED: request payload [mode u8] */
#define MP_LED_OFF          0
#define MP_LED_ON           1
#define MP_LED_AUTO         2
#define MP_LED_BLINK        3   /* fast blink (firmware 0.12): "look here", e.g. FAIL */

/* PING: request payload [delay_ms u16][data...]; the reply echoes data */
#define MP_PING_DELAY_MAX   5000

/* INFO reply payload (byte offsets) */
#define MP_INFO_PROTO       0   /* u8  MP_PROTO_VERSION */
#define MP_INFO_BOARD       1   /* u8  MP_BOARD_* */
#define MP_INFO_FW          2   /* u16 firmware version, major<<8 | minor */
#define MP_INFO_UPTIME      4   /* u32 ms since start */
#define MP_INFO_VDD         8   /* u16 mV, measured against the internal reference */
#define MP_INFO_TPOWER      10  /* u8  target power 0/1 */
#define MP_INFO_LED         11  /* u8  MP_LED_* */
#define MP_INFO_CMDS        12  /* u32 commands executed */
#define MP_INFO_DUPS        16  /* u32 repeated requests answered from the kept reply */
#define MP_INFO_BAD         20  /* u32 requests that failed their CRC or length */
#define MP_INFO_REJECTED    24  /* u32 requests that arrived while busy (dropped) */
#define MP_INFO_NAME        28  /* char[16] the board: "Wolfskralle", "Schnecke"; NUL padded */
#define MP_INFO_SWIO        44  /* u8  SWIO on (1) or off (0) */
#define MP_INFO_RESET       45  /* u8  why the programmer last started: MP_RESET_* */
#define MP_INFO_CAPS        46  /* u32 MP_CAP_* */
#define MP_INFO_BUTTON      50  /* u8  the button: 1 pressed (0 without one) */
#define MP_INFO_I2C_KHZ     51  /* u8  the Sechs bus clock, kHz (about) */
#define MP_INFO_LEN         52

#define MP_RESET_POWER      0   /* power-on */
#define MP_RESET_PIN        1   /* its reset pin (or a debugger) */
#define MP_RESET_SOFTWARE   2   /* software (e.g. after flashing) */
#define MP_RESET_WATCHDOG   3   /* the watchdog: the firmware hung */
#define MP_RESET_OTHER      4

/* POWER reply payload (byte offsets) */
#define MP_PWR_STATE        0   /* u8  0/1 after the operation */
#define MP_PWR_VDD_BEFORE   1   /* u16 mV before switching */
#define MP_PWR_VDD_MIN      3   /* u16 lowest mV while monitoring */
#define MP_PWR_VDD_AVG      5   /* u16 average mV while monitoring */
#define MP_PWR_SAMPLES      7   /* u16 samples taken while monitoring */
#define MP_PWR_LEN          9

/* SWIO timing, in timer ticks of 1/48 us (20.8 ns); payload of
 * SWIO_TIMING (8 bytes; empty request: just read it) */
#define MP_TM_PERIOD        0   /* one bit, in ticks */
#define MP_TM_ONE_OD        1   /* low time of a 1, open drain */
#define MP_TM_ONE_PP        2   /* low time of a 1, push-pull (mode 1 writes) */
#define MP_TM_ZERO          3   /* low time of a 0 */
#define MP_TM_READ          4   /* low time that starts a read bit */
#define MP_TM_THRESH        5   /* a read bit whose line rose before this is a 1 */
#define MP_TM_MODE          6   /* 0: open drain; 1: write packets push-pull */
#define MP_TM_STOP_US       7   /* line high after each packet, us */
#define MP_TM_LEN           8

/* SWIO: request [on u8]; reply [on u8] */

/* DMI: request: up to MP_DMI_MAX ops of 6 bytes [op u8][reg u8][value u32];
 * reply: [ops done u8][failed u8: 0, or 1 if a read came back incomplete]
 * then a u32 for each read done, in order */
#define MP_DMI_WRITE        0
#define MP_DMI_READ         1
#define MP_DMI_MAX          20

/* SWIO_TEST: request [count u32] (max MP_SWIO_TEST_MAX); reply below.
 * The pulse statistics are what the Wolfskralle measured on the line: for
 * each kind of bit, the shortest and longest time from the falling edge
 * to the line being high again, in ticks. */
#define MP_SWIO_TEST_MAX    200000
#define MP_LT_RESULT        0   /* u8  0 ok, 1 no chip answered */
#define MP_LT_CFGR          1   /* u32 what the configuration register read */
#define MP_LT_DONE          5   /* u32 round trips done */
#define MP_LT_ERRORS        9   /* u32 round trips that read back wrong */
#define MP_LT_INCOMPLETE    13  /* u32 packets that came back incomplete */
#define MP_LT_BAD_WANT      17  /* u32 the first wrong round trip: written */
#define MP_LT_BAD_GOT       21  /* u32 ... and read */
#define MP_LT_W1            25  /* u8 min, max: 1s in write packets */
#define MP_LT_W0            27  /* u8 min, max: 0s in write packets */
#define MP_LT_H1            29  /* u8 min, max: 1s in read packet headers */
#define MP_LT_H0            31  /* u8 min, max: 0s in read packet headers */
#define MP_LT_R1            33  /* u8 min, max: read bits that should be 1 */
#define MP_LT_R0            35  /* u8 min, max: read bits that should be 0 */
#define MP_LT_LEN           37

/* SWIO_RAW: request [op u8][reg u8][value u32];
 * reply [ok u8][value u32][captures n u8][n captures, u8 ticks] */
#define MP_SWIO_BITS        41  /* bits in every packet */

/* Results inside the replies of CONNECT, RESUME, MEM_READ and CRC32
 * (the frame status is OK when the command ran) */
#define MP_DBG_OK           0
#define MP_DBG_NO_CHIP      1   /* nothing answers on SWIO */
#define MP_DBG_NO_HALT      2   /* it answers, but the core would not stop */
#define MP_DBG_READ_ERR     3   /* a memory read failed */
#define MP_DBG_NOT_HALTED   4   /* connect first */
#define MP_DBG_UNSUPPORTED  5   /* not a CH32V003/CH32V005: never written */
#define MP_DBG_PROTECTED    6   /* read-protected: never written */
#define MP_DBG_LOCKED       7   /* the flash would not unlock */
#define MP_DBG_NOT_STARTED  8   /* FLASH_BEGIN first */
#define MP_DBG_FORBIDDEN    9   /* outside the write gate: refused */
#define MP_DBG_VERIFY       10  /* a page did not verify, three times */
#define MP_DBG_BAD_BUFFER   11  /* the page buffer's CRC is not the one sent */

/* CONNECT: request [mode u8]: 0 auto (attach; if nothing answers, restart
 * the target), 1 attach only, 2 restart first (board v0: power cycle;
 * v1: reset); plus MP_CN_MODE_SLOW: no fast paths. Reply: */
#define MP_CN_MODE_SLOW     0x80
#define MP_CN_RESULT        0   /* u8  MP_DBG_* */
#define MP_CN_HOW           1   /* u8  0 attached, 1 power-cycled, 2 reset */
#define MP_CN_CFGR          2   /* u32 the configuration register */
#define MP_CN_DMSTATUS      6   /* u32 */
#define MP_CN_HARTINFO      10  /* u32 */
#define MP_CN_CHIPID_DM     14  /* u32 debug register 0x7F */
#define MP_CN_CHIPID_MEM    18  /* u32 the word at 0x1FFFF7C4 */
#define MP_CN_OBR           22  /* u32 FLASH_OBR (bit 1: read-protected) */
#define MP_CN_FLACAP        26  /* u32 the word at 0x1FFFF7E0 (low 16 bits: flash KB) */
#define MP_CN_UID           30  /* u32 x3 the unique ID at 0x1FFFF7E8 */
#define MP_CN_PROGBUF       42  /* u8  program buffer words (ABSTRACTCS) */
#define MP_CN_FAST          43  /* u8  fast paths in use: 1 reads, 2 writes */
#define MP_CN_LEN           44

/* RESUME: reply [result u8] */
/* MEM_READ: request [addr u32][words u8, 1..MP_MEM_READ_MAX];
 * reply [result u8][words u32...] */
#define MP_MEM_READ_MAX     29
/* CRC32: request [addr u32][bytes u32, a multiple of 4, max MP_CRC_MAX];
 * reply [result u8][crc u32] (as zlib's crc32) */
#define MP_CRC_MAX          (256u * 1024u)

/* FLASH_BEGIN: reply [result u8][page bytes u16][flash bytes u32]
 * PAGE_LOAD: request [offset u16][data...] (offset + data <= MP_PAGE_MAX);
 *   reply [result u8]
 * PAGE_WRITE: request [addr u32][crc u32 of the page's bytes][flags u8]
 *   [offset u16][data...] (the last two optional: data into the page
 *   buffer first, as PAGE_LOAD); flag 1: the page is blank (all 0xFF):
 *   the buffer is not used.
 *   reply [result u8][written u8: 0 unchanged, 1 erased/written][attempts u8]
 * FLASH_END: reply [result u8] */
#define MP_PAGE_MAX         256
#define MP_PAGE_LOAD_MAX    112
#define MP_PW_BLANK         1
#define MP_PW_DIFFERS       2   /* known to differ (VERIFY_PAGES): not read first */
#define MP_PW_DATA_MAX      (MP_PAYLOAD_MAX - 11)   /* 109 */

/* VERIFY_PAGES: request [addr u32 of the first page][count u8, 1..28]
 *   [crc u32 of each page]; reply [result u8][differs u32: bit i set if
 *   page i does not match its CRC] */
#define MP_VERIFY_PAGES_MAX 28

/* PROFILE: request [reset u8] (1: zero the counters after reading);
 * reply: u32 counters at these offsets */
#define MP_PF_HANDLER_US    0   /* time running commands */
#define MP_PF_COMMANDS      4
#define MP_PF_GETS          8   /* GETs answered */
#define MP_PF_BUSY_GETS     12  /* ... of them BUSY */
#define MP_PF_SWIO_PACKETS  16
#define MP_PF_SWIO_BAD      20  /* packets that came back incomplete */
#define MP_PF_PRECHECK_US   24
#define MP_PF_ERASE_US      28
#define MP_PF_PROGRAM_US    32
#define MP_PF_VERIFY_US     36
#define MP_PF_READ_US       40  /* CRCs */
#define MP_PF_WAITS         44  /* flash controller busy polls */
#define MP_PF_PAGES         48  /* pages erased/written */
#define MP_PF_FALLBACKS     52  /* fast writes given up */
#define MP_PF_LEN           56

/* The Sechs bus: pins A (SCL) and B (SDA), bit-banged (docs/sechs.md):
 * about 40 kHz on the Wolfskralle (10K pull-ups on target power), about
 * 10 kHz on the Schnecke (internal pull-ups only; INFO MP_INFO_I2C_KHZ).
 * Needs target power; switches SWIO off (on an LS11, pin A is also SWIO).
 * I2C: request [addr u8, 7-bit][rlen u8, 0..MP_I2C_MAX][wdata...];
 *   write wdata, then with a repeated start read rlen bytes; neither: an
 *   address-only probe. Reply [result u8][rdata...] (rdata only if ok).
 * I2C_SCAN: request none; reply [result u8][16 bytes: bit a set if address
 *   a (0x08-0x77) acknowledged] */
#define MP_I2C_MAX          112
#define MP_I2C_OK           0
#define MP_I2C_NAK_ADDR     1   /* nobody answered at that address */
#define MP_I2C_NAK_DATA     2   /* a written byte was not acknowledged */
#define MP_I2C_STUCK        3   /* a line stays low: no free bus */
#define MP_I2C_STRETCH      4   /* SCL held low for too long */

/* I2C_CONFIG: request [khz u8, 1..100], or empty to read; reply [khz u8]:
 * the clock now (about). Until the programmer restarts. */
#define MP_I2C_KHZ_MAX      100

/* SPI on the 6-pin socket (MP_CAP_SPI; docs/protocol.md section 8).
 *
 * SPI_CONFIG: request [on u8][mode u8, 0-3][khz u16]; reply [on u8]
 *   [mode u8][khz u16, the clock chosen: the fastest not above khz].
 *   on 0 releases every socket pin (inputs; SS rests on the module's
 *   pull-up). On: SS driven high (nothing selected on an MMOD; on an
 *   MMOD-D device 1 selected, idle), SCK at its idle level.
 * SPI_XFER: request [dev u8, 0 or 1][flags u8][rlen u8][wdata...];
 *   write wdata, then read rlen bytes (sending 0xFF); reply [result u8]
 *   [rdata...]. Device 0 is selected by SS low, device 1 (MMOD-D) by SS
 *   high. Every transaction starts with an edge into the device's level
 *   and, unless KEEP, ends with an edge out of it; SS then rests high.
 *   With KEEP the next SPI_XFER to the same device continues the
 *   transaction (no edge); one to the other device ends it first. */
#define MP_SPI_F_KEEP       0x01    /* leave the device selected */
#define MP_SPI_F_PULLDOWN   0x02    /* MISO pulled down for this transfer */
#define MP_SPI_WMAX         (MP_PAYLOAD_MAX - 3)    /* 117 */
#define MP_SPI_RMAX         (MP_PAYLOAD_MAX - 1)    /* 119 */
#define MP_SPI_OK           0
#define MP_SPI_OFF          1       /* SPI_CONFIG on first */
#define MP_SPI_TIMEOUT      2       /* SPI_OP: the busy flag never cleared */
#define MP_SPI_BAD_BUFFER   3       /* SPI_OP: the buffer's CRC is not the one sent */
#define MP_SPI_NO_WEL       4       /* SPI_OP: the write enable did not take */

/* The MMOD engine (firmware 0.12; docs/protocol.md section 8): the loops
 * that would cost a USB round trip per step run next to the memory.
 *
 * SPI_LOAD: request [offset u16][data...] (offset + data <= MP_SPI_BUF);
 *   reply [result u8]. Fills the buffer SPI_OP sends from.
 * SPI_OP: one write-type operation, on device dev:
 *   if MP_OP_WREN: a transaction [wren]; if MP_OP_CHECK_WEL, then
 *     [poll_cmd] must read the write-enable latch (bit 1) set;
 *   a transaction [cmd][addr_bytes of addr, MSB first][len bytes of the
 *     buffer]: a page program (len > 0), an erase or an unlock (len 0);
 *   if MP_OP_POLL: transactions [poll_cmd] -> status until
 *     (status & busy_mask) == 0, for at most timeout_ms.
 *   The buffer's CRC-32 is checked first (len > 0), so a lost SPI_LOAD
 *   cannot write stale data. Optional tail [offset u16][data...]: loaded
 *   into the buffer first, as SPI_LOAD (one round trip less per page).
 *   Request (offsets below); reply [result u8][status u8, the last read]
 *   [ms u32, the time the poll took].
 * SPI_CRC: request [dev u8][cmd u8][addr_bytes u8][dummy u8][addr u32]
 *   [block u32][count u8, 1..MP_SPI_CRC_MAX]; for each of count
 *   consecutive blocks, one read transaction [cmd][addr][dummy bytes]
 *   then block bytes, CRC-32 (as zlib's crc32). Reply [result u8]
 *   [crc u32 x count]. */
#define MP_SPI_BUF          256
#define MP_SPI_LOAD_MAX     (MP_PAYLOAD_MAX - 2)    /* 118 */
#define MP_OP_WREN          0x01
#define MP_OP_POLL          0x02
#define MP_OP_CHECK_WEL     0x04
#define MP_SO_DEV           0   /* u8  0 or 1 */
#define MP_SO_FLAGS         1   /* u8  MP_OP_* */
#define MP_SO_WREN_CMD      2   /* u8  usually 0x06 */
#define MP_SO_CMD           3   /* u8 */
#define MP_SO_ADDR_BYTES    4   /* u8  0-4 */
#define MP_SO_POLL_CMD      5   /* u8  usually 0x05 */
#define MP_SO_BUSY_MASK     6   /* u8  usually 0x01 */
#define MP_SO_TIMEOUT_MS    7   /* u32 */
#define MP_SO_ADDR          11  /* u32 */
#define MP_SO_LEN           15  /* u16 bytes of the buffer sent, 0..MP_SPI_BUF */
#define MP_SO_CRC           17  /* u32 CRC-32 of those bytes */
#define MP_SO_HDR           21
#define MP_SO_DATA_MAX      (MP_PAYLOAD_MAX - MP_SO_HDR - 2)    /* 97 */
#define MP_SPI_CRC_REQ      13
#define MP_SPI_CRC_MAX      29

static inline uint16_t mp_crc16(uint16_t crc, const uint8_t *p, unsigned n)
{
	while (n--) {
		crc ^= (uint16_t)(*p++) << 8;
		for (int i = 0; i < 8; i++)
			crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021)
			                     : (uint16_t)(crc << 1);
	}
	return crc;
}

/* the CRC of a frame: header bytes 1..5, then the payload */
static inline uint16_t mp_frame_crc(const uint8_t *f)
{
	unsigned len = f[4] <= MP_PAYLOAD_MAX ? f[4] : MP_PAYLOAD_MAX;
	uint16_t crc = mp_crc16(0xffff, f + 1, 5);
	return mp_crc16(crc, f + MP_HDR_LEN, len);
}

static inline void mp_frame_seal(uint8_t *f)
{
	uint16_t crc = mp_frame_crc(f);
	f[6] = crc & 0xff;
	f[7] = crc >> 8;
}

/* 1 if the frame's report ID, length field and CRC are right */
static inline int mp_frame_ok(const uint8_t *f)
{
	if (f[0] != MP_REPORT_ID || f[4] > MP_PAYLOAD_MAX) return 0;
	uint16_t crc = mp_frame_crc(f);
	return f[6] == (crc & 0xff) && f[7] == (crc >> 8);
}

static inline void mp_put16(uint8_t *p, uint16_t v)
{ p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void mp_put32(uint8_t *p, uint32_t v)
{ p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline uint16_t mp_get16(const uint8_t *p)
{ return (uint16_t)(p[0] | p[1] << 8); }
static inline uint32_t mp_get32(const uint8_t *p)
{ return p[0] | p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* JTAG (version 8, MP_CAP_JTAG; docs/jtag.md). Bit vectors are LSB first:
 * bit i is (byte[i / 8] >> (i % 8)) & 1, the first bit clocked is bit 0.
 * Each bit: TMS and TDI set, TDO read, then a rising and a falling TCK
 * edge (the target samples TMS and TDI on the rise, changes TDO on the
 * fall).
 *
 * The Werkzeug's JTAG pins are header pins 1-4: TCK, TDI, TDO, TMS
 * (GPIO0-3, as dirtyJTAG); other boards say so in docs/boards/.
 *
 * JTAG_CONFIG: request [on u8][khz u16]; on 0 releases the pins (inputs),
 *   on 1 drives TCK low, TMS high, TDI high. reply [on u8][khz u16]: the
 *   clock chosen, the fastest not above khz (khz 0: the slowest).
 * JTAG_SHIFT and JTAG_CLOCK reply [result u8] first: MP_JT_*. */
#define MP_JC_ON            0
#define MP_JC_KHZ           1
#define MP_JC_LEN           3

/* JTAG_SHIFT: request [flags u8][bits u16][TMS vector][TDI vector], the
 * TMS vector only with MP_JS_TMS, the TDI vector unless MP_JS_TDI_CONST,
 * each (bits + 7) / 8 bytes; reply [result u8][TDO vector, with
 * MP_JS_TDO]. bits 1..MP_JS_MAX_BITS1 (MP_JS_MAX_BITS2 with two vectors) */
#define MP_JS_TMS           (1u << 0)   /* a TMS vector follows (else TMS is 0) */
#define MP_JS_LAST_TMS      (1u << 1)   /* TMS 1 on the last bit (else as the vector says) */
#define MP_JS_TDO           (1u << 2)   /* reply with the bits read on TDO */
#define MP_JS_TDI_CONST     (1u << 3)   /* no TDI vector: TDI held at MP_JS_TDI_ONE */
#define MP_JS_TDI_ONE       (1u << 4)
#define MP_JS_HDR           3
/* the most bits in one JTAG_SHIFT: with one vector, and with two */
#define MP_JS_MAX_BITS1     ((MP_PAYLOAD_MAX - MP_JS_HDR) * 8)
#define MP_JS_MAX_BITS2     ((MP_PAYLOAD_MAX - MP_JS_HDR) / 2 * 8)

/* JTAG_CLOCK: request [tms u8][tdi u8][count u32]: count cycles (waits
 * in Run-Test/Idle, SVF RUNTEST); at most MP_JCLK_MAX in one request */
#define MP_JCLK_MAX         100000000u

#define MP_JT_OK            0
#define MP_JT_OFF           1       /* JTAG_CONFIG on first */

#endif
