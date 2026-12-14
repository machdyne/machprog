# Werkzeug: bench tests

The machprog firmware on a Werkzeug (docs/boards/werkzeug.md). Record the
board (4 MB V3C or 1 MB), the firmware (`machprog info`), Toolbelt's
version if used, and the date with each result.

Before these, the emulator test should pass on the same commit:
`fw/rp2040/test/emu/run.sh`.

## Installing, USB

| # | Test | Expected | Result |
|---|---|---|---|
| W1 | Copy `machprog-werkzeug.uf2` onto RPI-RP2 (BOOT held, RESET) | the red LED goes out once USB is set up, the green one lights; `dmesg`: "Machdyne Werkzeug", 1209:0001 | |
| W1b | With Toolbelt: copy it into `apps/`, `r`, start it from the menu | as W1; Toolbelt lists it as runnable (INFO.TXT) | |
| W2 | `machprog list`; `machprog info` | the Werkzeug with a 16-digit serial; board Werkzeug, firmware 1.0, protocol 8, "can do: target reset, SWIO, Sechs/I2C, SPI/MMOD, JTAG", supply not measured, "started by" power-on (or software, after Toolbelt) | |
| W3 | `machprog ping 100000` | 0 failed | |
| W4 | `machprog ping 20 -w 1500` | 0 failed: the host gets BUSY meanwhile and no USB errors (core 1 runs the command, core 0 answers) | |
| W5 | `machprog led off`, `on`, `blink`, `auto` | the green LED follows | |

## Clocks (a logic analyzer on the pins)

| # | Test | Expected | Result |
|---|---|---|---|
| W6 | `machprog jtag scan --khz N` for N = 100, 1000, 2000, 20000, TCK on header pin 1; `machprog expert spi on --khz N` then `expert spi bench 64` for N = 1000, 6000, 20000, SCK on PMOD pin 4 | the measured clock within about 5 % of the one machprog prints, never above the one asked (the loop overheads in `main.c` are from the emulator: correct them if not) | |

## MMOD (PMOD top row)

| # | Test | Expected | Result |
|---|---|---|---|
| W7 | An MMOD, then an MMOD-D: `mmod info`; `mmod test --destructive`; `mmod write` of 1 MB, `verify`, `read -o`, compared | as on the Schnecke (docs/boards/schnecke-hwtest.md, phase 2); record the write and read times | |

## SWIO (header pin 1, RESETN on pin 3, GND)

| # | Test | Expected | Result |
|---|---|---|---|
| W8 | An LS10 wired as for Machdyne BASIC's programmer: `machprog expert swio scan` | a working range around the defaults (1 = 9 ticks, 0 = 43); record it | |
| W9 | `machprog expert swio test 100000`; `ch32 id`; `ch32 read -o x.bin`; `ch32 flash basic-ls10a.bin`; `ch32 verify` | 0 errors; the chip identified; flashed and verified; record the time against the Wolfskralle's 8.4 s | |
| W9b | `ch32 id --restart` | the module restarted through RESETN, caught and identified | |

## JTAG (header pins 1-4, as DirtyJTAG's `BOARD_WERKZEUG`)

| # | Test | Expected | Result |
|---|---|---|---|
| W10 | An ECP5 board: `machprog jtag scan` | its IDCODE, part and IR 8 | |
| W11 | `machprog jtag svf blinky.svf` (`ecppack --svf`) | done, the 4 checks pass, the design runs; record the time at 1000 kHz and at the fastest | |
| W12 | The same SVF with DirtyJTAG and openFPGALoader | for comparison: the time | |
| W13 | `jtag scan` with nothing connected; with TDI and TDO swapped | "no JTAG chain (TDO stuck ...)", exit 1 | |
| W14 | `jtag scan`, then `ch32 id`, then `jtag scan` again (SWIO and JTAG share pins 1 and 3) | each works; nothing left driven by the other | |

## Sechs (PMOD top row, pins A and B)

| # | Test | Expected | Result |
|---|---|---|---|
| W15 | A Zwölf with BASIC: `sechs scan`; `sechs check --no-restart`; `sechs put blink.bas --run`; `sechs console` | as on the Schnecke (phase 3 tests) at about 10 kHz | |
| W16 | `mmod info` with an MMOD, then `sechs scan` with the Zwölf, then `mmod info` again | the pins change hands both ways | |

## Restart

| # | Test | Expected | Result |
|---|---|---|---|
| W17 | With Toolbelt: `machprog bootloader` | the Toolbelt menu, held open | |
| W18 | Without Toolbelt: `machprog bootloader` | the firmware starts again; `info` "started by: software" | |
| W19 | `machprog update x.bin` | refused: copy the `.uf2` instead | |
