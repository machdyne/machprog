# Architecture

machprog is three layers. The targets (what is programmed) know nothing
about the hosts (what they are programmed from); the buses between them
are small interfaces, so each target's code is written once.

```
  target cores      MMOD (SPI memory)   Sechs (I2C)      CH32 (SWIO)   JTAG (phase 8)
  (portable C)      core/mmod           machdyne/sechs   core/ch32     core/jtag
                         |                   |               |             |
  bus interfaces    mp_spi.h            mp_i2c.h         mp_dmi.h      mp_jtag.h
  (bus/)                 |                   |               |             |
                 +-------+---------+---------+-----+---------+-------------+
                 |                 |               |
  hosts      USB programmer    local bus       (later)
             (Wolfskralle,     Linux spidev /  Werkzeug, Zeitlos
              Schnecke) over   i2c-dev
              proto/mpproto.h
```

**machctl** (phase 6, docs/machctl.md) uses the same programmers the
other way round: not to program a target but to drive pins and buses
directly. Its command language is a fourth kind of core, `core/ctl`
(portable, so it also runs in Werkzeug's console and in Zeitlos), and its
device side is the IO engine of protocol version 9: a batch of
operations run next to the pins. JTAG's primitives are operations of the
same engine. `machprog` and `machctl` share one host library (`host/lib`:
discovery, transports, protocol, locking).

**Status (phase 3):** MMOD and Sechs are in place. `core/mmod` runs on
`bus/mp_spi.h`, which the host implements over the programmer
(`host/mmodbus.c`: SPI transfers, plus the Schnecke's MMOD engine for
programs, erases and CRCs). `core/sechs` and the Sechs master `sechsm`
(from machdyne/sechs, in `ext/sechs`) run on `bus/mp_i2c.h`, which the
host implements over the programmer's I2C commands (`host/sechsi2c.c`).
`mp_dmi.h` is still a draft: the host's CH32 code still talks to the
programmer's commands directly, as it did in `wolfctl`, until phase 4
(docs/roadmap.md).

## Targets

| Target | Core | From |
|---|---|---|
| MMOD | `core/mmod` (docs/mmod.md) | Zeitlos's zmmod, extended: MMOD-D, SFDP, vendor ID formats, SST26, page EEPROM, the CRC-diff writer |
| Sechs | the Sechs master `sechsm` in machdyne/sechs (`ext/sechs`), and `core/sechs`: files through the console (docs/sechs.md) | machdyne/basic, where `sechsctl` and Zeitlos already use it |
| CH32 | `core/ch32` (phase 4) | the Wolfskralle's `flash.c` and `ch32dbg.c`, and BASIC's `ch32prog.c`, converged |

A core is portable, freestanding C99: no allocation, no stdio, no
operating system. It holds the policy (which device this is, what may be
written, the failsafe rules) and calls its bus for everything else.

## Buses: primitives and accelerated operations

Each bus interface has **primitives** (an SPI transfer, an I2C
transaction, a batch of debug register operations) and **optional
accelerated operations** that run next to the target: program an SPI
page and poll the busy flag, compute a CRC-32 over a range, write a CH32
page behind a write gate. A core uses an accelerated operation when the
bus offers it and the primitives when it does not.

That is what makes a slow programmer fast enough. The CH32V003 boards
talk low-speed USB, about 8 bytes per packet, through HID feature reports:
a round trip per SPI byte or per debug register would be hopeless. With
the loop in the programmer, the link carries only data and results:

- the Wolfskralle writes and verifies an LS10A (16 KB) in 8.4 s, with
  page writes and page CRCs done in the programmer;
- MMOD verification sends nothing back but a CRC, and a sector-by-sector
  CRC comparison finds what changed, so rewriting a bitstream only moves
  the sectors that differ.

On a host with its own bus (Linux spidev, Werkzeug) the same core runs on
the primitives alone.

## Hosts

**USB programmers** (Wolfskralle, Schnecke, Werkzeug) speak the
protocol in `proto/mpproto.h` (docs/protocol.md): HID feature reports
(Werkzeug: later also the same frames on a vendor bulk interface, phase
7), each request and reply with a sequence number and a CRC, every
command run exactly once even when packets are lost. The firmware has
the primitives and the accelerated operations, and no target policy (the
CH32V003 has 2 KB of RAM), so the host keeps the images and the rules;
the code that is not about pins is shared between the boards in
`fw/common`. The firmware
keeps its own guards anyway (the CH32 write gate), so a host bug cannot
do the worst.

A board says what it can do: INFO carries a capability bitmap (SWIO,
Sechs bus, SPI, target power, button, ...), and `machprog` offers only
what the attached board supports.

**Local buses** (planned): Linux `spidev` and `i2c-dev` (a Raspberry Pi
with an MMOD or Sechs socket on its header), Werkzeug's own pins, and
Zeitlos.

## The CH32V003 firmware

One firmware, `fw/ch32v003`, for every CH32V003 board. `board.h`
describes each board (pins, `HAVE_TPOWER`, `HAVE_SWIO`, ...); nothing
else names a board. Shared by both:

| Part | Wolfskralle | Schnecke |
|---|---|---|
| USB | rv003usb, PD3/PD4/PD5 | the same |
| LED | PD0 | PD2 |
| Sechs bus | PC5/PC6, 10K pull-ups, about 40 kHz | PC0/PC6, internal pull-ups, about 10 kHz |
| SWIO | PC2 out + PC1 capture (TIM2 CH2/CH4) | PC0 alone (TIM2 CH3 + CH4 on TI3), phase 4 |
| SPI | — | PC5/PC6/PC7 hardware SPI, SS on PC0: transfers, and the MMOD engine (load, op with busy poll, CRC) |
| target power | switched (PD2) | always on |
| button | — | PD7 |

## Repositories

| Repo | Holds |
|---|---|
| machdyne/machprog | the protocol, the firmware for the CH32V003 boards and the Werkzeug, the cores (`core/mmod`, `core/sechs`, `core/jtag`; CH32 in phase 4; `core/ctl` later), the bus interfaces, `machprog` and `machctl`; machdyne/sechs as `ext/sechs` |
| machdyne/werkzeug | hardware, its firmwares, and Werkzeug Toolbelt, the boot manager that keeps several of them on the board (`firmware/toolbelt`); machprog's Werkzeug firmware is built here in machprog, as an app under Werkzeug Toolbelt |
| machdyne/atio | retired by `machctl` and Werkzeug's console (to decide: docs/machctl.md section 10) |
| machdyne/sechs | the Sechs specification, the Sechs master (`sechsm`), the module simulator, `sechsctl` |
| machdyne/wolfskralle, machdyne/schnecke | hardware: schematics, PCB, pinouts (the Schnecke's enclosure is in machprog's `enclosure/` for now, and can move there) |
| machdyne/basic | Machdyne BASIC, including its Werkzeug target and the bridge |
