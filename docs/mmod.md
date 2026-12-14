# MMOD memory modules

An [MMOD](https://github.com/machdyne/mmod) is a small SPI memory module
on a 6-pin connector (SS, MOSI, MISO, SCK, GND, 3V3). An **MMOD-D**
carries two devices on the same pins: device 0 is selected while SS is
low, device 1 while SS is high (an inverter on the module).

machprog reads, writes, verifies, erases and tests them through a
programmer with SPI on its socket: the **Schnecke** (`machprog mmod ...`).

**Status (phase 2):** written and tested against simulated memories
(`host/test/mmod_test.c`, `host/test/mmodcmd_test.c`); not yet on
hardware. The bench tests are in docs/boards/schnecke-hwtest.md, and
the device IDs below marked "to confirm" come from datasheets, not from
a module.

```
$ machprog mmod info                         # what is in the socket
$ machprog mmod write bitstream.bin          # write what differs, verify
$ machprog mmod write fw.bin 0x100000        # at an address
$ machprog mmod verify bitstream.bin
$ machprog mmod read -o backup.bin           # the whole device
$ machprog mmod read 0x1000 64               # a hex dump
$ machprog mmod crc                          # the same CRC-32 as `crc32 FILE`
$ machprog mmod erase --all -y
$ machprog mmod test --destructive           # module QA: pattern test
$ machprog mmod write image.bin --factory-loop   # production: module after module
$ machprog mmod info --dev 1                 # the second device of an MMOD-D
```

## What it supports

Memories are recognised by what they say about themselves, not from a
list of parts: any SPI NOR flash with a JEDEC ID or SFDP tables, any
Fujitsu or Cypress F-RAM, SST26 SuperFlash, ST's page EEPROMs, and, with
their type and size given, devices that do not identify themselves.

| Class | How it is written | Recognised by | Examples on MMODs |
|---|---|---|---|
| NOR flash | erase (4 KB sectors), then program 256-byte pages; busy flag | SFDP (size, erase, page, address width), or the JEDEC ID's capacity byte (2^n bytes) | W25Q256JV, W25Q128JV, W25Q16JV, W25Q80DV, W25Q20CL, ZD25Q32C, ZD25WQ32C, ZD25WD20C, AT25FF321A (by SFDP: its ID has no capacity byte) |
| SuperFlash | as NOR, after a global unlock | ID `BF 26 xx`; SFDP | SST26VF016B, SST26VF064B (to confirm) |
| page EEPROM | page write `0x0A` (erases and programs up to 512 bytes), no erase needed | ID `20 00 xx` (to confirm on a module) | M95P32 |
| F-RAM | no erase, no pages, no busy flag | Fujitsu `04 7F`, density in the ID; Cypress `7F`... `C2`, density in the ID | MB85RS2MTA, MB85RS4MT, MB85RS64V; FM25V10 |
| F-RAM or EEPROM without an ID | as above | nothing: give `-t` and `--size` | MB85RS16N, MB85RS64PNF and similar (to confirm which answer RDID) |

**Address width.** 2 bytes for F-RAM and EEPROM up to 64 KB, 3 bytes up
to 16 MB, 4 bytes above (W25Q256JV: 32 MB). Four-byte addressing uses
the 4-byte opcodes (`0x13` read, `0x12` program, `0x21` erase) and never
EN4B, which would leave the memory in 4-byte mode for whatever reads it
next (an FPGA's boot loader, for one).

**Not supported:** RTC and PSRAM second devices on an MMOD-D (NOR32+RTC,
NOR32+PSRAM64): `mmod info` reports "an unknown second device", and
nothing writes to it. I2C EEPROMs (24Cxx, M24M01) are an open question
(docs/roadmap.md).

## `mmod info`

```
device 0:   SPI NOR flash, Winbond (ef 40 16)
  size:     4 MB (4194304 bytes), 3-byte addresses
  class:    NOR flash; page 256, sector 4096 (erase 0x20); from the JEDEC ID
  select:   ok (the write enable latches and clears)
  protect:  none (status register 0x00)
device 1:   none (a plain MMOD)
module:     MMOD
```

How it decides:

1. **RDID** (`0x9F`), 9 bytes, with MISO pulled down: an absent device
   reads `00`.
2. The ID's shape: Fujitsu F-RAM (`04 7F`), Cypress F-RAM (continuation
   codes `7F` then `C2`), SST26 (`BF 26`), ST page EEPROM (`20 00`); for
   anything else **SFDP** (`0x5A`, JESD216: density, erase sizes and
   opcodes, address modes, page size), and failing that the capacity
   byte as 2^n bytes (`0x10`-`0x1B`).
3. **The chip select check:** WRDI, read status (the write-enable latch,
   bit 1, clear), WREN, read status (set), WRDI, read status (clear). A
   memory latches a write enable only when its chip select rises, so a
   device whose select is stuck (always selected: a broken SS line)
   fails, and so does an empty socket. A device that answers this but
   has no ID is "a device without an ID", not "nothing there", which a
   read of the ID alone cannot tell apart.
4. Device 1: the same with SS high. On a plain MMOD SS high deselects its
   only memory, MISO floats onto the pull-down, and the ID reads `00`:
   "none". On an MMOD-D with the same memory twice (NOR32+NOR32) both
   read the same ID; each is identified and written on its own.

The **profile** (class, size, address width, page, sector, opcodes,
timeouts) is what every operation follows. It is *confirmed* when it
came from SFDP, a vendor's ID format, the capacity byte, or the command
line; a write, erase or test refuses an unconfirmed profile, and so it
refuses a device whose select check failed.

## Writing: what `mmod write` does

`mmod write FILE [ADDR]` (ADDR default 0; numbers as `4096`, `0x1000`,
`64K`, `2M`):

1. identifies the device and checks that the file fits;
2. unlocks an SST26 (it locks every block at power-up); refuses if the
   status register's block protection is on (`mmod protect off`);
3. for each unit the file touches (the 4 KB sector on flash, 4 KB pieces
   on F-RAM and EEPROM) compares the CRC-32 the programmer computes of
   the memory with the CRC of what it should hold, 29 units per round
   trip, and **skips the units that already hold it**;
4. on flash, for a unit that differs: keeps the bytes of a partial
   sector outside the file (reads them first; `--no-preserve`: they
   become 0xFF), erases the sector unless it is blank already, and
   programs only the pages that are not all 0xFF;
5. on F-RAM and EEPROM, writes the differing piece directly (no erase);
6. **verifies** by CRC on the programmer: nothing is read back over USB
   unless a unit differs, and then only to name the first differing
   byte.

```
written: 3 of 6 units changed: 3 erased, 40 pages programmed (10240 bytes),
2 blank pages skipped, 1 partial sectors kept; verified in 2.1 s
```

| Option | |
|---|---|
| `--full` | rewrite every unit, even unchanged ones |
| `--no-verify` | skip the final CRC comparison |
| `--no-preserve` | partial sectors: the bytes outside the file become 0xFF instead of being kept |
| `--dry-run` | compare and report what would be erased and programmed; change nothing |

So rewriting a slightly changed FPGA bitstream moves only the sectors
that changed, and writing the same image twice moves nothing.

## The other commands

| Command | |
|---|---|
| `mmod read [ADDR [LEN]] [-o FILE]` | a hex dump (default 256 bytes) or into FILE (default the whole device); the data read is checked against a CRC the programmer computes itself |
| `mmod verify FILE [ADDR]` | by CRC; on a difference, its address and file offset |
| `mmod erase ADDR LEN`, `mmod erase --all` | whole sectors (a range that is not on sector boundaries is rounded outwards, after asking); `--all` on flash is one chip erase; F-RAM and EEPROM are filled with 0xFF; checked blank afterwards; asks first unless `-y` |
| `mmod blank [ADDR [LEN]]` | all 0xFF? else the first byte that is not |
| `mmod crc [ADDR [LEN]]` | CRC-32 of the range, as `crc32 FILE` gives for the same bytes |
| `mmod protect [status\|off]` | the status register's block-protection bits; `off` clears them (keeping the register's other bits); on an SST26 the block-protection register, `off` the global unlock |
| `mmod widths [ADDR]` | (expert) 16 bytes read with 2, 3 and 4 address bytes, side by side: for a device without an ID, the width that shows the expected data is its own |
| `mmod test` | read checks: two CRCs of the first megabyte agree, and a read over USB agrees with the programmer's CRC |
| `mmod test --destructive` | module QA: erase all, check blank, write a pseudo-random pattern (a new seed every run) to the whole device, verify; F-RAM and EEPROM also the inverse pattern; erase again and check blank. Leaves the device erased |

All take `--dev 0|1` (the device on an MMOD-D; default 0) and `--khz N`
(the SPI clock; default 6000: the clock chosen is the fastest of
24 MHz / 2^n not above it, from 24000 down to 188 kHz). `-y` answers yes, `-q` drops progress,
`--json` prints results as JSON objects (`info`, `write`, `verify`,
`blank`, `crc`, `test`, the factory loop), `-v` adds the transfer
counts.

## Devices that do not identify themselves

Small F-RAMs and 25xx EEPROMs have no RDID. `mmod info` says so (it
answers the select check, so it is not an empty socket) and every write
waits for the profile:

```
$ machprog mmod info
device 0:   answers, but has no ID (a small F-RAM or an EEPROM?):
            give its type and size: -t fram|eeprom --size N
$ machprog mmod write cfg.bin -t fram --size 8K
```

| Option | |
|---|---|
| `-t nor\|fram\|eeprom` | the class (and its defaults: NOR page 256, sector 4096; EEPROM page 16, the smallest in use; F-RAM no pages) |
| `--size N` | bytes; the address width follows from it unless given |
| `--addr-bytes 2\|3\|4` | when the size does not say (a 64 KB part with 3-byte addresses) |
| `--page N`, `--sector N` | EEPROM page size (a too large page wraps inside the page and overwrites its start: when unsure, smaller is safe); flash sector size: 4, 32 or 64 KB, the sizes with a standard erase command (`0x20`, `0x52`, `0xD8`), which follows |

A profile whose address width cannot reach its size (`--size 32M
--addr-bytes 3`) is refused: writes above the reach would land at the
bottom of the memory, and a verify would read them back from there.

Without `-t`, `--size` and the others correct a detected profile (a
Cypress F-RAM of a density this does not know, say) and keep its class
and opcodes. **A wrong width is asymmetric:** with 3 address bytes on a
2-byte device, the third byte is taken as data, which is harmless when
reading and destroys data when writing. `mmod widths` shows which width
reads sensibly before anything is written.

## The factory loop

```
$ machprog mmod write image.bin --factory-loop
factory loop: write and verify each module; insert a module (Ctrl-C to stop)
#1 PASS: SPI NOR flash, 4 MB, 3.2 s
remove the module
#2 FAIL: verify at 0x1234: the data read back differs (2.9 s)
remove the module
^C
2 modules: 1 passed, 1 failed
```

`--factory-loop` with `mmod write` or `mmod test [--destructive]`: wait
for a module (probed four times a second, with SPI switched on only for
the probe, so a module goes in and out of an idle socket; present twice
in a row counts as seated), identify it, run the job, show PASS or FAIL
on the terminal and on the LED (steady: pass; fast blink: fail), wait
for its removal, repeat. Ctrl-C prints the totals; `--json` prints one
object per module and the totals. A profile given with `-t`/`--size`
applies to every module. The exit status is 1 if any module failed.

## Speed

The link is the limit: low-speed USB moves a 128-byte HID report as 16
packets of 8 bytes. So the programmer does what would need a round trip
per step: the busy polling of a program or an erase, and CRCs of the
memory (protocol section 8). What crosses USB:

| Operation | Round trips |
|---|---|
| compare 29 sectors (116 KB) with the image | 1 |
| erase a sector, including the busy poll | 1 |
| program a 256-byte page | 3 |
| skip an unchanged sector, a blank page | 0 |
| read | 1 per 117 bytes |
| verify a written range | 1 per 29 sectors |

The bench tests measure the real figures (`machprog -v` shows the counts).

## Safety

- Writes refuse an unconfirmed profile, a failed chip select check, and
  block protection that is on.
- Every page program and erase checks that the write enable took (WEL)
  before it is sent, so a device that ignores WREN fails cleanly instead
  of "succeeding" without writing.
- A program never crosses a page boundary (where a memory wraps to the
  start of the page).
- The programmer checks the CRC of its buffer before each program, so a
  lost USB packet cannot program stale data.
- The bytes kept from a partial sector are read until they match the
  CRC the programmer computes of that sector (three tries), before the
  sector is erased: a read error would otherwise be written back for
  good, outside the range that verify checks.
- Ctrl-C (or SIGTERM) releases the socket's pins before machprog exits.
- MMOD-D: SCK never moves outside a transaction and every transaction
  begins and ends with a real edge on its device's select (bus/mp_spi.h),
  so the device not addressed sees selects without clocks, which no SPI
  memory acts on.
- No EN4B; no status-register writes except `mmod protect off`.

`mmod protect off` writes one byte to the status register. On a few
older Winbond parts (W25Q80DV and earlier) a one-byte status write also
clears the second status register, including the quad-enable bit, which
matters if an FPGA reads the memory in quad mode: rewrite it with the
FPGA's tools, or check its datasheet first.

## For other hosts: core/mmod

All of the above except the command line is `core/mmod` (portable,
freestanding C99, no allocation; based on Zeitlos's zmmod) on the bus
interface `bus/mp_spi.h`. A host provides `xfer` (one SPI transaction on
device 0 or 1, with KEEP and PULLDOWN) and, if it can run them next to
the memory, `op` (write enable, command, data, busy poll) and `crc32`.
Without them the core runs the same operations from transfers: Linux
spidev, Werkzeug or Zeitlos need only `xfer` (and `now_ms` for the busy
timeouts). The host side over USB is `host/mmodbus.c`.

```c
struct mmod m;
mmod_init(&m, &bus, 0);
if (mmod_detect(&m) == MMOD_OK && m.confirmed)
	mmod_write(&m, 0, image, len, 0, scratch /* mmod_unit() bytes */, &stats,
	           &first_bad, progress, NULL);
```

The tests run every case twice, through the programmer's engine and
through transfers only: NOR (with partial sectors, unchanged, one
changed byte, dry run, no preserve, verify errors, protection, chip
erase), 32 MB NOR (4-byte opcodes only, no EN4B), SFDP, SST26 (locked at
power-up), M95P (page write over data, no erase), Fujitsu and Cypress
F-RAM, F-RAM without an ID, MMOD-D (NOR+F-RAM, NOR+NOR), a plain MMOD's
missing device 1, an empty socket and a stuck chip select.
