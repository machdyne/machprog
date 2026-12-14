# The machprog USB protocol

**Status: version 8 (machprog phase 0). Version 8 is the Wolfskralle
protocol (version 7) with the additions in sections 7-9 (JTAG, section 9,
since 2026-12). The exchange is tested against a simulated device with
injected faults, and against the Werkzeug firmware in an emulator;
versions up to 7 work on Wolfskralle hardware.**

The definitions are in `proto/mpproto.h`, which the firmware and `machprog`
share. The device side is `fw/common/mpdev.c`, the host side
`host/mpclient.c`.

Version 9 (planned, docs/machctl.md section 9) adds the IO engine for
`machctl`, and a second transport: the same frames on a vendor bulk
interface (Werkzeug), with a 16-bit length. The Werkzeug speaks version 8
over HID until then (docs/boards/werkzeug.md).

## 1. Why it looks like this

The CH32V003 in the Wolfskralle and the Schnecke has no USB peripheral:
rv003usb bit-bangs USB at low speed in an interrupt. Low speed allows only
control and interrupt transfers, so the programmers are HID devices (no driver on any system)
and talks through **feature reports** (control transfers on endpoint 0).

USB itself detects damaged packets and retries them, but a transfer can
still fail as a whole: a host controller gives up after three errors, a
cable moves, the device is slow to answer. The protocol therefore assumes
that any request or reply can be lost, cut short or (in the tests)
corrupted, and makes every command run exactly once anyway.

## 2. USB device

| | |
|---|---|
| VID:PID | 1209:0001 (the pid.codes test PID, until a PID is assigned) |
| Strings | manufacturer "Machdyne", product "Wolfskralle", "Schnecke" or "Werkzeug" (the board), serial: 16 hex digits from the chip's unique ID (the Werkzeug: its flash chip's) |
| Interface | HID, no boot protocol, vendor usage page 0xFF57 |
| Report | feature report ID 1, 128 bytes including the ID |
| Endpoint 1 IN | interrupt, interval 255 ms (Werkzeug: 10 ms, full speed), required by HID and never sent on |
| Report 0xFD | `12 34 AA BB CC DD`: rv003usb's reboot into its bootloader (`machprog bootloader`); on the Werkzeug, a restart into the Toolbelt menu |

The Werkzeug (RP2040, TinyUSB) is a full-speed device with the same
interface and reports; its USB runs on one core and the commands on the
other, so it answers BUSY as the CH32V003 boards do.

## 3. Frames

Every request and every reply is one feature report of up to 128 bytes.
Since version 6 only the bytes in use travel: the 8-byte header and the
payload (the device takes a shorter SET; a reply is as long as its
payload, so a BUSY answer is 8 bytes, one USB packet instead of sixteen).
The USB is bit-banged in the Wolfskralle, so every packet costs its CPU
time; this matters most while it is busy and the host keeps asking.

| Byte | Field | |
|---|---|---|
| 0 | report ID | 1 |
| 1 | seq | chosen by the host, new for every command; a reply carries its request's seq |
| 2 | cmd | a reply carries its request's cmd |
| 3 | status | 0 in requests; in replies, see below |
| 4 | len | payload length, 0 to 120 |
| 5 | check | 0 in requests; in replies, the low byte of the request's CRC |
| 6, 7 | CRC | CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF) over bytes 1-5 and the payload, little endian |
| 8-127 | payload | little-endian fields; unused bytes 0 |

Statuses: 0 ok, 1 busy, 2 no reply (nothing has run since the device
started), 3 bad frame (not sent; reserved), 4 unknown command, 5 bad
argument, 6 no target power, 7 a SWIO packet came back incomplete,
8 unsupported (the command exists, but not on this board; version 8).

## 4. Exchange

The host:

1. Sends the request (SET_REPORT).
2. Fetches a reply (GET_REPORT) until it has its answer:
   - the GET failed, or the reply's length or CRC is wrong: fetch again;
   - status busy: a command is running (its own, or an older one): wait
     (0.2 ms, doubling up to 20 ms) and fetch again. Each fetch costs the
     Wolfskralle's CPU time (its USB is bit-banged), so a busy device is
     asked rarely;
   - the reply has the request's seq, cmd and check byte: done;
   - anything else (another reply, "no reply"): the device is idle and
     does not have the request, so the host sends the same request again
     (step 1).

The device:

- receives a request in its USB interrupt, which only copies the bytes;
- runs it in the main loop; meanwhile every GET gets a fixed busy frame
  and every SET is dropped (counted as rejected), so neither the request
  nor the reply can be overwritten halfway;
- keeps the reply until the next request has run, so a lost reply can be
  fetched again;
- answers a request identical to the last one that ran (seq, cmd and
  CRC) from the kept reply, without running it again: if the host sent a
  request twice because the first answer got lost, it still runs once;
- drops a request that fails its CRC (counted as bad) and keeps its
  reply; the host then sees that its request did not arrive and sends it
  again.

A request that arrives while the device is busy is not queued: there is
room for one request in 2 KB of RAM, and the host never needs more,
because it sends the next request only after it has the last reply.

The commands that change something (power, the LED; later flash writes)
are safe to send again in any case, but the protocol does not rely on it.

## 5. Commands

| cmd | Name | Request payload | Reply payload |
|---|---|---|---|
| 0x01 | INFO | none | 52 bytes, below |
| 0x02 | PING | delay_ms u16 (max 5000), then up to 118 bytes | the bytes, after the delay |
| 0x03 | POWER | op u8 (0 off, 1 on, 2 query), monitor_ms u16 (max 200, optional) | 9 bytes, below |
| 0x04 | LED | mode u8 (0 off, 1 on, 2 auto, 3 fast blink: firmware 0.12) | none |
| 0x10 | SWIO | on u8 (needs target power) | on u8 |
| 0x11 | SWIO_TIMING | none (read), or the 8 timing bytes (set) | the 8 timing bytes |
| 0x12 | DMI | up to 20 ops of 6 bytes: op u8 (0 write, 1 read), register u8, value u32 | ops done u8, failed u8 (1: a packet came back incomplete), then a u32 for each read done |
| 0x13 | SWIO_TEST | count u32 (max 200,000) | 37 bytes, below |
| 0x14 | SWIO_RAW | op u8, register u8, value u32 | complete u8, value u32, captures n u8, n captures (u8 ticks) |
| 0x20 | CONNECT | mode u8 (0 auto, 1 attach, 2 restart) | 42 bytes, below |
| 0x21 | RESUME | none | result u8 |
| 0x22 | MEM_READ | address u32 (4-aligned), words u8 (1-29) | result u8, then the words (u32) if it is 0 |
| 0x23 | CRC32 | address u32, bytes u32 (a multiple of 4, max 256 KB) | result u8, CRC-32 u32 (as zlib) |
| 0x30 | FLASH_BEGIN | none | result u8, page bytes u16, flash bytes u32 |
| 0x31 | PAGE_LOAD | offset u16, up to 112 bytes (offset + bytes <= 256) | result u8 |
| 0x32 | PAGE_WRITE | address u32, CRC-32 u32 of the page's bytes, flags u8 (1: the page is blank, all 0xFF: the buffer is not used), then optionally offset u16 and up to 109 bytes for the page buffer (version 5) | result u8, written u8 (0: the page already held this), attempts u8 |
| 0x33 | FLASH_END | none | result u8 |
| 0x34 | VERIFY_PAGES | address u32 of the first page, count u8 (1-28), CRC-32 u32 of each page (version 5) | result u8, differs u32 (bit i: page i does not match) |
| 0x40 | PROFILE | reset u8 (1: zero the counters after reading) | 14 counters (u32), below (version 6) |
| 0x50 | I2C | address u8 (7-bit), rlen u8 (0-112), then the bytes to write | result u8, then rlen bytes if it is 0 (version 7) |
| 0x51 | I2C_SCAN | none | result u8, 16 bytes: bit a set if address a (0x08-0x77) acknowledged (version 7) |

Version 7: the Sechs bus, Zwölf pins 1 (SCL) and 2 (SDA) (docs/sechs.md).
I2C writes the bytes, then reads rlen bytes after a repeated start;
neither: an address-only probe. Results: 0 ok, 1 no answer at the
address, 2 a written byte not acknowledged, 3 the bus is stuck, 4 the
clock was held too long. Both need target power (status 6 otherwise) and
switch SWIO off.

Version 6: PAGE_WRITE flag 2: the page is known to differ (VERIFY_PAGES
said so), so the Wolfskralle does not read it before erasing; it still
verifies it afterwards. PROFILE counts, since the last reset: time
running commands (us), commands, GETs answered, of them BUSY, SWIO
packets, of them incomplete, then time (us) reading pages before writing,
erasing, programming, reading pages back, computing CRCs, then flash
controller busy polls, pages erased or written, fast writes given up.

Version 4: programming (docs/programming.md). FLASH_BEGIN unlocks the
flash of a chip that CONNECT stopped and identified as a CH32V003 or
CH32V005, if it is not read-protected; it reports the page and flash size
the Wolfskralle's write gate uses. PAGE_LOAD fills the Wolfskralle's
256-byte page buffer; PAGE_WRITE checks the buffer against the CRC-32
sent, then makes the page hold it (leaving it alone if it already does;
otherwise erase, program, verify, up to three times). FLASH_END and RESUME
lock the flash. New results: 5 not a supported chip, 6 read-protected,
7 the flash would not unlock, 8 FLASH_BEGIN first, 9 refused by the write
gate, 10 did not verify, 11 the page buffer's CRC differs.

Version 3: the debug commands (docs/debug.md). Their result byte: 0 ok,
1 no chip answers, 2 the core would not stop, 3 a memory read failed,
4 not connected (CONNECT first). They need target power (status 6
otherwise) and switch SWIO on themselves. MEM_READ and CRC32 work only on
a chip stopped by CONNECT; RESUME, POWER off and a restart end that.

CONNECT reply:

| Offset | Size | |
|---|---|---|
| 0 | 1 | result |
| 1 | 1 | how: 0 attached, 1 power-cycled, 2 reset (board v1) |
| 2 | 4 | configuration register (0x5AA5xxxx from a chip) |
| 6 | 4 | DMSTATUS |
| 10 | 4 | HARTINFO |
| 14 | 4 | chip ID (debug register 0x7F) |
| 18 | 4 | the word at 0x1FFFF7C4 |
| 22 | 4 | FLASH_OBR (bit 1: read-protected) |
| 26 | 4 | the word at 0x1FFFF7E0 (low 16 bits: flash KB) |
| 30 | 12 | the unique ID at 0x1FFFF7E8 |
| 42 | 1 | program buffer words, from ABSTRACTCS (version 5) |
| 43 | 1 | fast paths in use: 1 reads, 2 writes (version 5) |

Version 5: CONNECT's mode may add 0x80: no fast paths (`--slow`).

New statuses in version 2: 6 no power (SWIO needs target power on),
7 SWIO error (reserved). DMI, SWIO_TEST and SWIO_RAW switch SWIO on when
needed; POWER off switches it off. The timing bytes are, in ticks of
20.8 ns: period, one, one-pp, zero, read, thresh, then mode (0/1) and stop
(us); docs/swio.md explains them. SWIO_TIMING refuses (bad argument) a
timing that cannot work: needs one, one-pp, read < zero <= period - 2,
read < thresh < period, 20 <= period <= 250, mode 0 or 1, 1 <= stop <= 200.

SWIO_TEST reply:

| Offset | Size | |
|---|---|---|
| 0 | 1 | 0 ok, 1 no chip answered |
| 1 | 4 | what the configuration register read |
| 5 | 4 | round trips done |
| 9 | 4 | round trips that read back wrong |
| 13 | 4 | packets that came back incomplete |
| 17 | 4 | the first wrong round trip: the value written |
| 21 | 4 | ... and the value read |
| 25 | 12 | min, max (u8 ticks) of the measured low times of: written 1s, written 0s, 1s and 0s in read headers, read slots that should be 1, and 0 |

INFO reply:

| Offset | Size | |
|---|---|---|
| 0 | 1 | protocol version (8) |
| 1 | 1 | board (section 7) |
| 2 | 2 | firmware version, major << 8 \| minor |
| 4 | 4 | uptime in ms |
| 8 | 2 | supply voltage in mV |
| 10 | 1 | target power (0/1) |
| 11 | 1 | LED mode |
| 12 | 4 | commands run |
| 16 | 4 | repeated requests answered from the kept reply |
| 20 | 4 | requests dropped for a bad CRC or length |
| 24 | 4 | requests rejected because a command was running |
| 28 | 16 | the board's name ("Wolfskralle", "Schnecke"), NUL padded |
| 44 | 1 | SWIO on (version 2) |
| 45 | 1 | why the programmer last started: 0 power-on, 1 reset pin or debugger, 2 software, 3 watchdog (the firmware hung), 4 other (firmware 0.5) |
| 46 | 4 | capabilities (version 8, section 7) |
| 50 | 1 | button pressed (version 8) |
| 51 | 1 | Sechs bus clock, about, in kHz (version 8) |

POWER reply:

| Offset | Size | |
|---|---|---|
| 0 | 1 | target power after the operation |
| 1 | 2 | supply mV before switching |
| 3 | 2 | lowest supply mV while monitoring |
| 5 | 2 | average supply mV while monitoring |
| 7 | 2 | samples taken while monitoring (about 3 us each) |

The supply voltage is measured against the CH32V003's internal 1.2 V
reference, so it is only as accurate as that reference (a few percent).
It is meant for finding dips, such as the one when target power switches
on (docs/history/wolfskralle-plan.md, H3), not for calibration.

## 6. Tests

`make -C host test` runs `host/test/proto_test`: the real `mpdev.c` in one
thread as the device's main loop, the real `mpclient.c` in another, and a
simulated USB between them that moves 8-byte packets and injects faults:
a lost SETUP, a SET aborted halfway, a corrupted SET, a SET whose status
stage is lost (the device has it, the host sees an error), a SET sent
twice, a lost GET, a truncated GET and a corrupted GET. Commands take
random times, so GETs often find the device busy.

It checks that every command completes with the right reply, that every
request runs exactly once, that every corruption is noticed (as many bad
requests and bad replies as were injected), and that the fixed busy and
no-reply frames are valid. It runs 5,000 commands without faults, 20,000
with 5% and 5,000 with 30%.

The test was checked by breaking the device on purpose: without the
repeat check, requests run twice; with replies allowed while a request
waits to run, the host sees torn and stale replies. Both make it fail.

## 7. Version 8: boards and capabilities

Version 8 makes the protocol shared by several programmers. Everything
above is unchanged; these are the additions.

**Boards.** INFO's board byte names the board:

| Value | Board |
|---|---|
| 0x00 | Wolfskralle v0 |
| 0x01 | Wolfskralle v1 |
| 0x10 | Schnecke |
| 0x20 | Werkzeug (fw/rp2040, 2026-12) |

The product string (and INFO's name field) is the board's name. All
boards share VID:PID 1209:0001 until a PID is assigned, so the host
matches the product string too (`MP_PRODUCT_NAMES`).

**INFO additions** (the reply grows from 46 to 52 bytes; a host reading
an older device sees the shorter reply and assumes a Wolfskralle v0):

| Offset | Field | |
|---|---|---|
| 46 | u32 caps | what the board can do, `MP_CAP_*` below |
| 50 | u8 button | 1 while the button is pressed (0 on boards without one) |
| 51 | u8 i2c_khz | about how fast the board runs the Sechs bus |

**Capabilities:**

| Bit | Name | |
|---|---|---|
| 0 | TPOWER | switches target power (POWER on/off) |
| 1 | TRESET | drives the target's reset |
| 2 | SWIO | SWIO, DMI and the CH32 commands (0x10-0x14, 0x20-0x34) |
| 3 | I2C | the Sechs bus (I2C, I2C_SCAN) |
| 4 | SPI | SPI and the MMOD engine (0x60-0x6F, from phase 1/2) |
| 5 | UART | UART on Sechs pins C/D (0x70-0x77, if it proves reliable) |
| 6 | BUTTON | a button (INFO byte 50) |
| 7 | SWIO_PIN_A | SWIO is on Sechs pin A, shared with SCL (Schnecke, phase 4) |
| 8 | JTAG | JTAG_CONFIG, JTAG_SHIFT, JTAG_CLOCK (0x80-0x82, section 9) |

A board answers a command it lacks with status 8 (unsupported) if the
command is defined in this protocol, or 4 (unknown command) otherwise.
`machprog` reads the capabilities first and refuses with a clear message,
so these statuses only reach the user through a bug.

**Reserved command ranges:** 0x60-0x6F SPI and MMOD, 0x70-0x77 UART,
0x83-0x8F FPGA (0x80-0x82: JTAG, section 9), 0xF0-0xFF board-specific
(never relied on by the host).

## 8. The socket: Sechs bus clock and SPI (version 8)

**I2C_CONFIG (0x52)**: request `[khz u8]` (1-100), or empty to read;
reply `[khz u8]`: the Sechs bus clock now, about (the bit-banged master
waits a quarter bit of 250/khz us; the pin changes add a little). Until
the programmer restarts; the default is the board's (INFO byte 51).

**SPI (capability SPI: the Schnecke).** The socket's pins 1-4 are SS,
MOSI, MISO and SCK for an MMOD. SPI and the Sechs bus share them: an I2C
command switches SPI off first, and SPI_CONFIG on takes the pins from the
Sechs bus.

| Cmd | Name | Request | Reply |
|---|---|---|---|
| 0x60 | SPI_CONFIG | `[on u8][mode u8 0-3][khz u16]` | `[on u8][mode u8][khz u16]`: the clock chosen, the fastest of 48 MHz / 2^n (n 1-8) not above khz |
| 0x61 | SPI_XFER | `[dev u8 0/1][flags u8][rlen u8][wdata...]` (up to 117 bytes) | `[result u8][rdata...]` (rlen up to 119) |

SPI_XFER writes wdata, then reads rlen bytes (sending 0xFF), on device 0
(selected by SS low) or device 1 (an MMOD-D's second device, selected by
SS high). Flags: 1 KEEP (leave the device selected: the next SPI_XFER to
it continues the transaction; one to the other device ends it first),
2 PULLDOWN (MISO pulled down for this transfer: an absent device reads
0x00, for detection). Results: 0 ok, 1 SPI is off.

The chip select rules (fw/common/spicmds.c, bus/mp_spi.h): SS rests
high; SCK only moves inside a transfer; every transaction starts with an
edge into its device's level and ends with one out of it (device 1:
high, low, high ... low, high), because SPI memories start commands on
the select edge and programs and erases on the deselect edge. With SPI
off, all four pins are inputs and SS rests on the module's pull-up.

`host/test/spi_test.c` checks these against a simulated MMOD-D (two
memories on one SS, one through an inverter) and a plain MMOD, at the
level of what each memory sees.

### The MMOD engine (firmware 0.12)

Over low-speed USB a round trip costs milliseconds, so the loops that
would need one per step run in the programmer, next to the memory: the
write enable and the busy poll of a program or an erase, and the CRC of
what is in the memory. The host keeps the policy (core/mmod, docs/mmod.md);
these three commands are generic SPI and know nothing about memory types.

| Cmd | Name | Request | Reply |
|---|---|---|---|
| 0x62 | SPI_LOAD | `[offset u16][data...]` (up to 118 bytes; offset + data <= 256) | `[result u8]` |
| 0x63 | SPI_OP | 21 bytes, below, then optionally `[offset u16][data...]` (up to 97 bytes, loaded first, as SPI_LOAD) | `[result u8][status u8][ms u32]` |
| 0x64 | SPI_CRC | `[dev u8][cmd u8][addr_bytes u8 0-4][dummy u8 0-8][addr u32][block u32][count u8 1-29]` | `[result u8][crc u32 x count]` |

SPI_LOAD fills the programmer's 256-byte SPI buffer. SPI_OP runs one
write-type operation on device dev:

| Offset | Field | |
|---|---|---|
| 0 | dev u8 | 0, or 1 (MMOD-D) |
| 1 | flags u8 | 1 WREN first; 2 POLL afterwards; 4 CHECK_WEL after the WREN |
| 2 | wren_cmd u8 | usually 0x06 |
| 3 | cmd u8 | 0x02 page program, 0x20 sector erase, 0x98 SST26 unlock, ... |
| 4 | addr_bytes u8 | 0-4 address bytes after cmd, most significant first |
| 5 | poll_cmd u8 | the status command, usually 0x05 |
| 6 | busy_mask u8 | usually 0x01 (WIP) |
| 7 | timeout_ms u32 | for the poll |
| 11 | addr u32 | |
| 15 | len u16 | bytes of the buffer sent after the address (0-256; 0: an erase) |
| 17 | crc u32 | CRC-32 (as zlib's) of those bytes |

In order: the optional data goes into the buffer; if len > 0, the
buffer's CRC must match crc (result 3 otherwise: a lost SPI_LOAD cannot
write stale data, the host loads again); WREN as its own transaction;
with CHECK_WEL, a transaction `[poll_cmd]` that must read bit 1 (the
write-enable latch) set (result 4 otherwise); the transaction
`[cmd][address][len bytes of the buffer]`, whose deselect edge starts the
program or erase; with POLL, transactions `[poll_cmd]` until
`status & busy_mask` is 0 (result 2 after timeout_ms). The reply carries
the last status read and the time the poll took. A 256-byte page program
is three round trips: two SPI_LOADs and an SPI_OP carrying the last 97
bytes.

SPI_CRC reads count consecutive blocks of block bytes from addr, each as
its own transaction `[cmd][address][dummy bytes][data]`, and returns each
block's CRC-32. The host compares 29 sectors per round trip this way, and
a whole device in one (a block of the device's size); the firmware feeds
its watchdog and blinks the LED while it runs.

Results for SPI_XFER, SPI_LOAD, SPI_OP and SPI_CRC: 0 ok, 1 SPI is off,
2 timeout (the busy flag never cleared), 3 bad buffer (its CRC is not
the one sent), 4 no WEL (the write enable did not take). A KEEP
transaction still open is ended first by SPI_OP and SPI_CRC.

These commands are new in firmware 0.12, within protocol 8 (they were
reserved): the host uses them when INFO says 0.12 or later, and runs the
same operations from SPI_XFERs otherwise (`machprog mmod --no-engine`).
`host/test/mmod_test.c` runs every case both ways.

## 9. JTAG (version 8, 2026-12)

Three commands, for boards with the JTAG capability (the Werkzeug:
header pins 1-4, TCK, TDI, TDO, TMS). Everything else about JTAG (the TAP
state machine, scans, the chain, SVF) runs on the host, in `core/jtag`,
on `bus/mp_jtag.h`; the board only clocks bits. The device side is
`fw/common/jtagcmds.c`, the host side `host/jtagbus.c` (docs/jtag.md).

Bit vectors are LSB first: bit i is `(v[i / 8] >> (i % 8)) & 1`, and bit
0 is clocked first. Each bit: TMS and TDI set, TDO read, then TCK high and
low (the target samples TMS and TDI on the rising edge and changes TDO on
the falling one).

**JTAG_CONFIG (0x80)**: request `[on u8][khz u16]`; reply `[on u8][khz
u16]`. On drives TCK low and TMS and TDI high, TDO an input; off makes
every JTAG pin an input. The clock is the fastest the board can make not
above khz (0: its slowest), and the reply says which. A board whose JTAG
pins are in use for something else (SWIO) releases them first.

**JTAG_SHIFT (0x81)**: request `[flags u8][bits u16][TMS vector][TDI
vector]`, each vector `(bits + 7) / 8` bytes; reply `[result u8][TDO
vector]`.

| Flag | | |
|---|---|---|
| 0x01 | TMS | a TMS vector follows (else TMS is 0) |
| 0x02 | LAST_TMS | TMS 1 on the last bit, whatever the vector says (leaves Shift-DR or Shift-IR) |
| 0x04 | TDO | reply with the bits read on TDO |
| 0x08 | TDI_CONST | no TDI vector: TDI held at TDI_ONE |
| 0x10 | TDI_ONE | |

bits is 1 to 936 with at most one vector, 1 to 464 with two (the 120-byte
payload). The host splits longer shifts at multiples of 8 bits, with
LAST_TMS only on the last request.

**JTAG_CLOCK (0x82)**: request `[tms u8][tdi u8][count u32]`; reply
`[result u8]`. count cycles (up to 10^8) with TMS and TDI held: waits in
Run-Test/Idle (SVF's RUNTEST). The host keeps each request to about a
quarter of a second of clocking, so the board answers BUSY meanwhile and
the request's timeout stays short.

Results: 0 ok, 1 JTAG is off (JTAG_CONFIG first). A request with a wrong
length, too many bits or unknown flags is a bad argument (status 5).
