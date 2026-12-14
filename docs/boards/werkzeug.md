# Werkzeug: the machprog firmware

[Werkzeug](https://github.com/machdyne/werkzeug) is Machdyne's RP2040 USB
multi-tool. machprog's firmware for it (`fw/rp2040`) makes it a third
programmer beside the Wolfskralle and the Schnecke, with the same
protocol (version 8, HID feature reports), so today's `machprog` drives it
unchanged:

| Target | Where | machprog |
|---|---|---|
| MMOD, MMOD-D | the PMOD's top row (the Sechs socket) | `mmod ...` (with the MMOD engine) |
| Sechs modules | the same pins, A and B | `sechs ...` |
| CH32V003 (LS10, LS11 ...) over SWIO | GPIO header pin 1, RESETN on pin 3 | `ch32 ...`, `expert swio`, `expert dmi` |
| JTAG (FPGAs, anything) | GPIO header pins 1-4 | `jtag scan`, `jtag svf` |

**Status (2026-12):** written, and tested end to end in an emulator
(below): `machprog` talks to the firmware running in rp2040js, with a JTAG
chain, a SPI NOR flash, a Sechs module and a CH32V003's SWIO simulated on
its pins. **Not yet run on a Werkzeug**: the bench tests are in
[werkzeug-hwtest.md](werkzeug-hwtest.md).

## Installing

The firmware is a plain Pico SDK app, `machprog-werkzeug.uf2`:

- **With Werkzeug Toolbelt** (machdyne/werkzeug `firmware/toolbelt`): copy
  it into the WERKZEUG drive's `apps/` folder, type `r` in the menu, and
  start it from there (or make it the default). It sits beside DirtyJTAG,
  Müsli, MicroPython and the rest, and uses no flash of its own.
- **Without Toolbelt:** hold BOOT, press RESET, and copy it onto the
  RPI-RP2 drive.

`machprog bootloader` restarts the Werkzeug into the Toolbelt menu (it
asks Toolbelt for the menu through the watchdog's scratch registers, as
Toolbelt's README describes); without Toolbelt it starts this firmware
again. `machprog update` is for the CH32V003 boards; on the Werkzeug it
says to copy the `.uf2` instead.

The host sees 1209:0001 "Machdyne Werkzeug" with the flash chip's unique
ID as its serial number; `host/99-machprog.rules` gives the user access.
`machprog -p werkzeug` picks it when several programmers are attached.

## Building

```
$ export PICO_SDK_PATH=/path/to/pico-sdk          # 2.1.0
$ cmake -S fw/rp2040 -B fw/rp2040/build
$ make -C fw/rp2040/build                          # fw/rp2040/build/machprog-werkzeug.uf2
```

43.7 KB of flash, 6.8 KB of RAM (with TinyUSB). `-DMP_SINGLE_CORE=ON`
builds the emulator's variant (below), `machprog-werkzeug-emu.uf2`: not
for the board.

## Pins

| Pins | Use | GPIO |
|---|---|---|
| PMOD top row, pin 1 (A) | MMOD SS; Sechs SCL | 19 |
| pin 2 (B) | MMOD MOSI; Sechs SDA | 17 |
| pin 3 (C) | MMOD MISO | 15 |
| pin 4 (D) | MMOD SCK (held low by the pull-down during I2C) | 13 |
| GPIO header pin 1 | SWIO; JTAG TCK | 0 |
| header pin 2 | JTAG TDI | 1 |
| header pin 3 | RESETN (open drain); JTAG TDO | 2 |
| header pin 4 | JTAG TMS | 3 |
| LEDs | green: the machprog LED (`machprog led`); red: lit until USB is set up | 20, 21 (active low) |

The socket's mapping is ldprog's (`ldprog -w`) and Machdyne BASIC's; the
header's is Machdyne BASIC's for SWIO and Machdyne's DirtyJTAG fork
(`BOARD_WERKZEUG`) for JTAG, so the cables people already have fit. (The
fork's `BOARD_WERKZEUG_ALT`, for a 2x3 cable, puts JTAG on GPIO 6, 7, 28
and 29: an option for later.)

**Pins with two uses** are handed over, never shared: JTAG releases
SWIO's pins and SWIO releases JTAG's (a debug session ends); SPI releases
the Sechs pins and I2C releases SPI's. Every pin that no command uses is a
floating input, from the start.

**Power:** the target's power comes from its own connection (the PMOD's
3V3, or header pins 9 and 10). The Werkzeug cannot switch it, so `power
on/off` is refused, `ch32 --restart` uses RESETN instead of a power cycle,
and the supply is "not measured" (the RP2040 has no reference to measure
its own 3V3 against).

## What runs where

USB runs on core 0 (TinyUSB, `fw/rp2040/usb.c`); the commands run on core
1 (`mpdev_poll`, `fw/rp2040/main.c`). The two meet in `fw/common/mpdev.c`
under a spin lock (`MPDEV_PORT_LOCK`), so the host gets BUSY while a long
command runs instead of a USB timeout, as on the CH32V003 boards. TinyUSB
takes the report ID off a SET_REPORT and adds it to a GET_REPORT; the glue
puts it back for `mpdev.c`, which works on whole reports.

Everything else is shared with the CH32V003 boards in `fw/common`: the
protocol, SPI and the MMOD engine, the Sechs bus, the CH32 debug module
and programming, the SWIO link test, and JTAG (`jtagcmds.c`). The
Werkzeug provides the pin hooks:

| | How | Speed |
|---|---|---|
| SPI | bit-banged from RAM, modes 0-3 | up to about 8.3 MHz (`--khz`; the MMOD default 6000 gives 5.95 MHz) |
| Sechs bus | open drain on the internal pull-ups (50-80K), as Machdyne BASIC's bridge | about 10 kHz, as the Schnecke (`expert i2c speed`) |
| SWIO | bit-banged from RAM, interrupts off on core 1 for each packet: Machdyne BASIC's driver (measured on an LS10, 2026-10-04) behind `fw/common/swio.h` | a packet in about 50 us |
| JTAG | bit-banged, TDO read before each rising TCK edge | 10 kHz to about 2.3 MHz (`--khz`; default 1000) |

The clocks a command reports are what the pins do: the loop's own cycles
are counted in (measured in the emulator to within 0.1 %, `mp-measure.ts`;
to confirm with a logic analyzer, W6).

### SWIO timing

`expert swio timing` uses the protocol's units (ticks of 1/48 us), with
this meaning on the Werkzeug:

| Field | | Default |
|---|---|---|
| period - zero | the line high after each pulse (the gap) | 7 (146 ns) |
| one | the low time of a 1 (one-pp is kept but not used) | 9 (188 ns) |
| zero | the low time of a 0 | 43 (896 ns) |
| read | the low time that starts a read bit | 9 |
| thresh | when a read bit is sampled, from its falling edge | 16 (sample 146 ns after the release) |
| mode | 0: the line driven high between bits; 1: released (pulled up) except while pushing an edge | 0 |
| stop | the line high after each packet, us | 4 |

These are Machdyne BASIC's values (1 = 180 ns, 0 = 900 ns, gap and sample
150 ns, 4 us), so the Werkzeug starts from the timing that worked on an
LS10. The pulses come out as BASIC's do: in the emulator a 1 is 288-304
ns low and a 0 832 ns (the busy-wait plus the pin writes), inside the
chip's windows of T to 4T and at least 6T (T about 83 ns). `expert swio
scan` finds the working range on a real module (W8).

The captures (`expert swio raw`, the link test's statistics): written bits
report their low time as set; read bits report when the line was high
again, timed with SysTick, so a 1 shows the release and a 0 how long the
chip held the line.

## Not yet

- **Vendor bulk transport** (about 1 MB/s; docs/roadmap.md): HID feature
  reports came first, so the protocol and `machprog` stay as they are. An
  SVF of an ECP5-25 (4.7 Mbit) is about 5,000 JTAG_SHIFT requests over HID;
  the time is to be measured (W10).
- **PIO** for JTAG and SPI: faster, and frees the CPU.
- **SWIO on socket pin A** (GPIO 19, for an LS11 in programming mode, as
  BASIC's `swio_use_socket`): a board-specific command, with phase 4's
  `sechs update`.
- **`machctl`** and the IO engine (docs/machctl.md), the serial console,
  the UART passthrough.

## Tests

| Test | What |
|---|---|
| `make -C host test` | the shared firmware code against simulated targets, among them `jtag_test` (560 checks: the TAP paths, chain detection, SVF syntax including ecppack's layout, a 200 kbit bitstream through a chain of three, every shift length around the request sizes) |
| `fw/rp2040/test/emu/run.sh` | the firmware itself in rp2040js 1.4.3, driven by the real `machprog` over TCP (`MACHPROG_EMU`, `host/mpemu.c`): 47 checks, from enumeration to the Toolbelt restart |

The emulator runs one core, so it runs the `MP_SINGLE_CORE` build: USB and
the commands take turns on core 0. Everything but the split onto two cores
is the board's code: the USB glue and descriptors, the pin hooks, the
timing. What it has on its pins (`mp-emu.ts`):

- a **JTAG chain**: an ECP5-85 TAP with IDCODE, BYPASS, a 1500-bit USER
  register, a bitstream load and its status register;
- a **SPI NOR flash** (W25Q32) with write enable, busy polls, page
  programs on the chip select's rising edge, erases;
- a **Sechs module** at 0x0C on an open-drain bus with pull-ups;
- a **CH32V003's SWIO**: every pulse timed against the chip's windows, the
  debug module's DATA0, DMCONTROL, DMSTATUS and CFGR, a 0 held for 8T in
  read slots.

`machprog` then runs `info`, `ping`, `led`, `power`, `jtag scan`
(`--json`, `--khz`), `jtag svf` (an SVF with a 20 kbit bitstream, a USER
round trip, RUNTEST, a TDO mismatch, PIO refused), `mmod info`, `write`,
`verify`, `read`, `expert spi`, `sechs scan`, `expert i2c speed`, `expert
swio test`, `expert dmi`, `expert swio raw`, `jtag scan` after SWIO,
`profile` and `bootloader` (the board restarts with Toolbelt's menu
request, and says "started by: software").

Under Werkzeug Toolbelt (its own emulator test, machdyne/werkzeug
`firmware/toolbelt/test/emu`, with this `.uf2` as the default app, 4 MB
and 1 MB layouts): Toolbelt accepts it, copies it into its active area
and starts it; the single-core build then enumerates as "Werkzeug" (the
board build waits there for core 1, which the emulator does not have).

A real ecppack SVF (a yosys/nextpnr blinky for an LFE5U-25F, 1.2 MB, 618
statements) was also played through `core/jtag` into a simulated ECP5:
all four TDO checks passed and the bitstream burst carried exactly the
`.bit` file's 4,658,952 bits.
