# Roadmap

machprog grew out of two projects: the Wolfskralle programmer's firmware
and `wolfctl` (now in this repo, see docs/migration.md), and the Schnecke,
a USB stick with an MMOD/Sechs socket that needed the same kind of
software. Machdyne makes two kinds of programmable modules, MMOD and
Sechs, and several hosts that should all be able to program them; machprog
is where the shared code lives.

Since 2026-11 it also covers **JTAG** (FPGAs and anything with a JTAG
port, docs/jtag.md) and **`machctl`**: the same programmers as remote I/O,
switching outputs, reading sensors and talking I2C, SPI, UART and 1-Wire
from scripts, cron jobs and Zeitlos (docs/machctl.md). One project, one
protocol, two programs: `machprog` programs things, `machctl` controls
them.

Every phase ends with documentation updated in `docs/` and a hardware
gate: the bench tests that have to pass before the next phase relies on
it.

## Targets and hosts

| | MMOD | Sechs | CH32 on a module | JTAG | machctl (remote I/O) |
|---|---|---|---|---|---|
| Wolfskralle | — | yes (40 kHz) | LS10/LS11 through the spring contacts | — | its contacts and target power |
| Schnecke | yes | yes (10 kHz, internal pull-ups) | LS11 through pin A (phase 4) | slow, through the socket | the socket's 4 pins: GPIO, I2C, SPI |
| Werkzeug | yes (PMOD) | yes (10 kHz, internal pull-ups) | yes (header pin 1, RESETN on 3) | yes (header 1-4; bit-banged up to about 2.3 MHz, PIO later) | the main device: 24 pins, ADC, PWM, UART, streams |
| Zeitlos | yes (its own app) | yes (its own command) | — | through its GPIO | its own PMOD pins, or a programmer over USB |
| Linux spidev / i2c-dev / gpiochip | yes | yes | — | slow | a Raspberry Pi's header |

## Phases

| Phase | Content | State |
|---|---|---|
| **0** | machprog repo: the Wolfskralle's firmware and host tool moved in, generalised to boards; protocol 8 with capabilities; `machprog` with command groups; the bus interfaces drafted; the Sechs master moved to machdyne/sechs; one CI | done |
| **1** | Schnecke bring-up: the USB bootloader with button entry and `machprog bootloader` / `update`; SPI primitives with the MMOD-D chip-select rules (`expert spi`); the Sechs bus clock adjustable (`expert i2c speed`); measurements on hardware: USB and SPI throughput, the Sechs bus with internal pull-ups (docs/boards/schnecke-hwtest.md) | code done, tested in simulation; hardware tests next |
| **2** | MMOD: `core/mmod` (from Zeitlos's zmmod: profiles, 2/3/4-byte addressing with 4-byte opcodes; plus MMOD-D, SFDP, Fujitsu and Cypress F-RAM IDs, SST26 unlock, page EEPROM, devices without an ID told from an empty socket, the chip select check by the write-enable latch); `bus/mp_spi.h` final; the MMOD engine in the Schnecke (SPI_LOAD, SPI_OP: write enable, program or erase, busy poll; SPI_CRC: CRCs of 29 blocks per round trip; firmware 0.12); `machprog mmod` (info, read, write with sector CRC diff, partial sectors kept and blank pages skipped, verify, erase, blank, crc, protect, widths, test) with `--factory-loop`; `selftest`; `-y`, `-q`, `--json`, `--dry-run`. **First Schnecke release** once the hardware tests pass | **code done, tested in simulation (docs/mmod.md); hardware tests next, with phase 1's** |
| **3** | Sechs: the Sechs master from machdyne/sechs (`ext/sechs`, a submodule or `make deps`) on `bus/mp_i2c.h` (final); `core/sechs`: files through the console (`sf_command`: echo and quiet; `put`: program lines only, halted first, checked line by line, `SAVE`, read back against the module's `LIST`; `get`, `ls`, `rm`, `verify`); `machprog sechs` CONTROL, `addr`, `label`, `reg`, `console`, `send`, `ls`, `get`, `put` (`--all`, `--run`, `--factory-loop`), `verify`, `rm`, `backup`, `restore` | **code done, tested in simulation (docs/sechs.md); hardware tests next** |
| **4** | CH32: `core/ch32` (the failsafe rules of docs/programming.md, the same on every host); the Schnecke's single-pin SWIO on PC0 (TIM2 CH3 output, CH4 capturing TI3, the same DMA channels as the Wolfskralle); `machprog sechs update`: PROGRAM, flash an LS11 through pin A, check | |
| **5** | The Schnecke enclosure for the production board mmd (`enclosure/schnecke/`: OpenSCAD and STLs; a tray and a lid bolted together with two M2.5 x 10 bolts and nuts through the board's holes; USB-C and the socket open at the ends; LED hole, a flexible tab over the button (its nub 0.5 mm shorter after the first print: the button stayed pressed with the bolts tight), J2 inside; the "///" logo on the lid) | **first print fitted; nub shortened, second print next (enclosure/schnecke/README.md, E1-E8)** |
| **6** | `machctl` on the CH32V003 programmers (docs/machctl.md): protocol 9's IO engine (batches of operations with the programmer's own timing; pin tables; labels, defaults, timed outputs and leases kept in the programmer); `core/ctl`, the command language, portable; the host library split out of `machprog` (`host/lib`: discovery, transports, protocol, locking); `machctl` with `gpio`, `pulse`, `wait`, `watch` (polled), `i2c`, `spi`, `1wire`, `shift`, scripts, `--json`; `machprog expert spi` / `i2c` move to `machctl`. Tested against a simulated device, as before. Hardware gate: the Schnecke drives a relay and reads an I2C sensor from cron | |
| **7** | Werkzeug (RP2040). First **Werkzeug Toolbelt**, Werkzeug's boot manager, in machdyne/werkzeug (`firmware/toolbelt`): stock `.uf2` apps kept as files on a USB drive in flash, a menu over USB serial and the BOOT button, apps started where they were built to run, on 4 MB and 1 MB boards. Then machprog's firmware as one more stock `.uf2` app: the machprog protocol on a **vendor bulk interface** (about 1 MB/s), the targets (MMOD on the PMOD, Sechs, CH32 SWIO), the full IO engine (ADC, PWM, UART, PIO bit-banging, streams; labels and defaults kept in flash: on the Toolbelt drive or in its own area, decided then), the USB serial console with the same command language (docs/machctl.md section 7), the UART passthrough, the JTAG primitives in PIO; `machprog werkzeug list` / `start` / `install`. DirtyJTAG and Müsli stay apps beside it (docs/jtag.md section 4); `basic`'s text bridge retired | **Toolbelt built and tested in the emulator (machdyne/werkzeug); machprog's firmware (`fw/rp2040`, 2026-12) built over HID first (protocol 8, so today's machprog drives it): MMOD, Sechs, CH32 SWIO, JTAG, the Toolbelt restart; tested end to end in the emulator (docs/boards/werkzeug.md); hardware tests next (docs/boards/werkzeug-hwtest.md). Still to come: vendor bulk, PIO, the IO engine, the console, the UART passthrough, `machprog werkzeug`** |
| **8** | JTAG and FPGAs (docs/jtag.md): `bus/mp_jtag.h`, `core/jtag` (TAP, chain scan, SVF player), `machprog jtag scan` / `svf`, `machprog fpga load` / `flash` (ECP5 first, then GateMate and 7-series), MMODs behind an FPGA through bridge gateware; ldprog's iCE40 path over SPI; on Werkzeug fast, on the Schnecke slow | **the base done (2026-12): `bus/mp_jtag.h`, `core/jtag` (TAP, scans, chain detection, known parts, SVF player), JTAG_CONFIG/SHIFT/CLOCK in protocol 8, `machprog jtag scan` / `svf` / `reset` / `off` on the Werkzeug; tested in simulation, in the emulator and with a real ecppack SVF. Next: `fpga load` / `flash`, the Schnecke's socket as a slow JTAG port** |
| **9** | Zeitlos: a machprog transport in its USB host (HID feature reports, vendor bulk), `machctl` and `machprog` built for it, a local backend on its own GPIO (and Linux gpiochip / i2c-dev / spidev for `machctl --local`); whether Zeitlos's own `mmod` and `sechs` move onto machprog's cores | |

The UART console on Sechs pins C/D (9600/115200; TX by timer and DMA,
RX by timestamping edges in TIM2) is a stretch goal on the Schnecke: it
ships only if a test shows no lost bytes, since the I2C console of every
Sechs module with a UART console does the same job, losslessly.

## Decisions

| Decision | |
|---|---|
| The repo is `machprog` | the tool is `machprog`; Wolfskralle and Schnecke repos keep only hardware |
| The Wolfskralle's firmware and host tool moved here | as one copy, renamed (docs/migration.md); `wolfctl` is retired (no users yet) |
| The Sechs master lives in machdyne/sechs | with the specification and `sechsctl` (the small single-purpose tool); machprog, BASIC and Zeitlos use it from there |
| One firmware for the CH32V003 boards | `BOARD=`; the pins and `HAVE_*` switches in `board.h` |
| One protocol | version 8: the Wolfskralle's, plus boards and capabilities; version 9 adds the IO engine (docs/machctl.md section 9) |
| One project, two programs | `machprog` programs things, `machctl` controls them; one repo, one host library, one release (2026-11) |
| C, Linux hidraw and usbfs, no libraries | hidapi (or libusb, for bulk) for macOS/Windows later |
| `mmod write` writes memory; `flash` writes firmware | |
| `sechs get` / `sechs put` | for files on a Sechs module |
| `--help-expert` | shows the expert commands; `--help` does not |
| `--factory-loop` | in the first MMOD release |
| Werkzeug's firmwares | several on one board, through Werkzeug Toolbelt (machdyne/werkzeug, 2026-12), as stock `.uf2` files: machprog's is one app among DirtyJTAG, Müsli, MicroPython, BASIC; no single firmware that does everything |
| One protocol on every programmer | the same frames on two transports: HID feature reports on the CH32V003 boards (low-speed USB has no bulk transfers, so no CDC either) and, first, on Werkzeug too (2026-12: today's machprog drives it unchanged); a vendor bulk interface on Werkzeug later, for speed (2026-11's plan, now the second step). The text bridge over USB serial (basic's `tools/sechs/bridge.*`, `sechsctl -d`) is retired once Werkzeug's new firmware is out. Werkzeug's serial ports are for people: the command line (docs/machctl.md), and a raw passthrough of a module's UART console |
| JTAG over USB | three commands in protocol 8's FPGA/JTAG range (JTAG_CONFIG, JTAG_SHIFT, JTAG_CLOCK, 2026-12): the board clocks bits, everything else runs on the host in `core/jtag`; the IO engine (version 9) can carry the same primitives later |
| Firmware shared between boards | in `fw/common` (2026-12): the protocol, SPI and the MMOD engine, the Sechs bus, the CH32 debug module and programming, the SWIO link test, JTAG; each board (`fw/ch32v003`, `fw/rp2040`) gives the pin hooks |
| Speed for control | from batches and engines in the programmer, not from the transport: a batch of operations is one round trip, and its timing is the programmer's (docs/machctl.md section 3) |
| Safety for outputs | in the programmer: timed outputs, power-up defaults, leases; never only in the host |
| Logic in `machctl` | none: no variables, conditions or loops in its language; logic stays in the shell, cron or Scheme |
| sechsctl | the small Sechs tool in machdyne/sechs: its bridge client goes, and it learns the machprog protocol's I2C commands (HID, and bulk for Werkzeug), so it works with every programmer (a later sechs update) |
| Files on Sechs modules | through the consoles only, as the specification says (Sechs 12.1): no file protocol. `put` sends program lines only and compares the saved file with the module's own `LIST`; data files can be read but not written back |
| Machdyne BASIC's console quirks | not changed for now: stale STATUS while a program runs, `INPUT` not ended by HALT; documented with machprog's workarounds (docs/sechs.md section 9) |
| Where the file handling lives | `core/sechs` in machprog for now (portable, on `sechsm`); it and the time-limited typing may move into machdyne/sechs's master later, so `sechsctl` and Zeitlos share them |
| machdyne/basic | moves to the sechs repo later; it works on its own meanwhile |
| RTC and PSRAM on MMOD-D | not now: detection reports "unknown second device" |
| MMOD parts | recognised by what they report (SFDP, JEDEC ID, vendor ID formats), never from a list of parts; devices without an ID take `-t`/`--size` |
| 4-byte addresses | through the 4-byte opcodes, never EN4B (it would outlive machprog) |
| The MMOD engine | generic SPI operations in the firmware (load, op with poll, CRC); every memory-specific rule stays in core/mmod on the host |

## Open questions

- **USB IDs:** all boards share the pid.codes test PID 1209:0001. One
  real pid.codes PID for the family (told apart by product string and
  INFO's board) is the plan; the bootloader stays on 1209:B003.
- **Schnecke PD7:** the button is a GPIO only with the chip's NRST
  function off (option bytes); to confirm on the first board.
- **I2C EEPROMs** (24Cxx, M24M01): in scope, and on which pins?
- **MMOD IDs to confirm on modules** (docs/mmod.md): M95P32 (`20 00 16`?),
  SST26VF064B, which F-RAMs answer RDID (MB85RS16N, MB85RS64PNF), and
  ZD25WD20C's capacity byte; bench test D0 records them.
- **The default SPI clock** (6 MHz) and the highest that works on the
  socket: measured in the phase 2 bench tests.
- **The Sechs master in machprog:** `ext/sechs` is meant as a git
  submodule (`git submodule add https://github.com/machdyne/sechs
  ext/sechs`); until it is added, `make -C host deps` clones machdyne/sechs
  at the pinned commit. `sechs check` still uses the Wolfskralle's own
  Sechs code (`host/sxcheck.c`); moving it onto `sechsm` is cleanup for
  later.
- **Shared addresses** (a batch at one address): a paced `put` without
  read-back; wanted?
- **machctl and JTAG:** the open questions in docs/machctl.md section 10
  (atio, pin names, Bus Pirate syntax, a daemon, ADC scaling) and
  docs/jtag.md section 6 (FPGA families first, the
  bridge gateware).

## Not planned yet

- **A logic analyzer** on Werkzeug (its README lists one): sigrok already
  has RP2040 firmwares; a mode for it, rather than our own, if wanted.
- **Werkzeug's USB host port** as a bridge.
- **CMSIS-DAP** for OpenOCD (docs/jtag.md section 4), only if someone
  needs it.
