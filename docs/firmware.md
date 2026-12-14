# Firmware

Two firmwares, one per kind of chip, sharing everything that is not
about pins:

| Directory | |
|---|---|
| `fw/common/` | the protocol's device side, SPI and the MMOD engine, the Sechs bus, the CH32 debug module and programming, the SWIO link test, JTAG: hardware-independent, also built by the host tests; each board gives the pin hooks |
| `fw/ch32v003/` | the CH32V003 programmers (Wolfskralle, Schnecke): this document |
| `fw/rp2040/` | the Werkzeug: docs/boards/werkzeug.md (building, installing, pins, tests) |

## The CH32V003 programmers

One firmware for the programmers built around a CH32V003 with rv003usb:
the Wolfskralle and the Schnecke. A board is chosen when building; each
board's pins and `HAVE_*` switches are in `fw/ch32v003/board.h`, and the
rest of the firmware only looks at those.

**Status (phase 1):** the Wolfskralle firmware as it was (USB, protocol,
target power, LED, supply measurement, SWIO, debug access, programming
behind a write gate, the fast paths, the Sechs bus; phases 1-5 work on
hardware, see docs/history/wolfskralle-plan.md), now protocol 8 with an
adjustable Sechs bus clock. The Schnecke build has USB, the protocol, the
LED, the button, the supply measurement, the Sechs bus and SPI on the
socket (MMOD, MMOD-D), and a USB bootloader (docs/bootloader.md); the
MMOD engine comes in phase 2 and SWIO in phase 4 (docs/roadmap.md). None
of the Schnecke's is tested on hardware yet
(docs/boards/schnecke-hwtest.md).

### Building

You need a RISC-V GCC and newlib headers. On Debian or Ubuntu:

```
$ sudo apt install gcc-riscv64-unknown-elf libnewlib-dev picolibc-riscv64-unknown-elf
```

Then:

```
$ cd fw/ch32v003
$ make deps                     # ch32fun and rv003usb at the pinned versions
$ make                          # machprog-wolfskralle.bin
$ make BOARD=schnecke           # machprog-schnecke.bin
$ make all-boards               # both (as the CI does)
```

`make deps` clones into `fw/ch32v003/ch32fun` and `fw/ch32v003/rv003usb`
(ignored by git). The pinned commits are in the Makefile; update them
deliberately.

| Option | |
|---|---|
| `BOARD=wolfskralle` | Wolfskralle v0 (the default) |
| `BOARD=wolfskralle-v1` | Wolfskralle v1 (TRESET connected; set `PIN_TRESET` in `board.h` first) |
| `BOARD=schnecke` | Schnecke |
| `DEBUG=1` | printf over the board's own SWIO (J2), for a WCH-LinkE |

ch32fun names its main source after the target, so the build copies
`main.c` to `machprog-BOARD.c` (ignored by git); edit `main.c`.

Size (firmware 0.12, protocol 8):

| Board | Flash (of 16 KB) | RAM (of 2 KB) |
|---|---|---|
| Wolfskralle | 13,004 bytes (79 %) | 908 bytes (256 of them the page buffer) |
| Schnecke | 8,064 bytes (49 %; the bootloader takes the boot area, not this) | 724 bytes (256 of them the SPI buffer) |

The Schnecke's MMOD engine (phase 2) took 1.2 KB; SWIO (phase 4, about
6.9 KB on the Wolfskralle) still fits beside it. The CI fails the build
if a board does not fit.

### Flashing a board for the first time

The Schnecke also gets its USB bootloader and option bytes in this step,
so that later updates go over USB: see docs/bootloader.md for the
complete sequence.

With a WCH-LinkE on the board's debug header J2 and the board plugged
into USB (which powers it):

| Board | J2 pin | Signal | WCH-LinkE |
|---|---|---|---|
| Wolfskralle | 5 | SWIO (the Wolfskralle's own) | SWDIO |
| Wolfskralle | 8 | GND | GND |
| Schnecke | 1 | SWDIO (PD1) | SWDIO |
| Schnecke | 2 | GND | GND |

```
$ make BOARD=... flash   # builds minichlink from ch32fun if needed
                         # (which needs libusb-1.0-0-dev and libudev-dev)
```

On the Wolfskralle, J2 pins 2, 4 and 6 are the *target* side (TPWR,
TSWIO, TRESET): not these. On the Schnecke, J2 is inside the enclosure:
it is only for this first flash; later updates go through USB (phase 1,
`machprog update`, docs/roadmap.md).

After flashing, the board restarts and enumerates as "Machdyne
Wolfskralle" or "Machdyne Schnecke"; `machprog info` should answer
(docs/machprog.md).

### Files

| File | |
|---|---|
| `fw/ch32v003/main.c` | start-up, commands, rv003usb callbacks, LED, button, supply measurement, the Sechs bus's pin hooks |
| `fw/common/mpdev.c`, `mpdev.h` | the device side of the protocol (hardware-independent, also built by the host tests) |
| `fw/ch32v003/swio.c` | SWIO with TIM2 and DMA (docs/swio.md), behind `fw/common/swio.h` |
| `fw/common/swio.h`, `swio_link.c` | what a board's SWIO provides; the link test (SWIO_TEST) on top of it |
| `fw/common/jtagcmds.c`, `jtagcmds.h` | JTAG_CONFIG, JTAG_SHIFT, JTAG_CLOCK by bit-banging (hardware-independent; the CH32V003 boards do not build it) |
| `fw/common/ch32dbg.c`, `ch32dbg.h` | the target's debug module: connect, stop, identify, read, restart; the write gate and page programming (hardware-independent, also built by the host tests; docs/debug.md, docs/programming.md) |
| `fw/common/dbgcmds.c`, `dbgcmds.h` | the protocol commands for the debug module and the flash (hardware-independent) |
| `fw/common/i2cm.c`, `i2cm.h` | a bit-banged I2C master for the Sechs bus (hardware-independent: pin hooks in `main.c`; docs/sechs.md) |
| `fw/common/i2ccmds.c`, `i2ccmds.h` | the protocol commands for the Sechs bus, and its clock (hardware-independent) |
| `fw/common/spicmds.c`, `spicmds.h` | SPI on the socket with the MMOD and MMOD-D chip-select rules (hardware-independent: hooks in `main.c`; also built by the host tests) |
| `fw/ch32v003/bootloader/` | the USB bootloader: rv003usb's, configured per board (docs/bootloader.md) |
| `fw/common/swio_bits.h` | SWIO packets as pulse widths and back (also built by the host tests) |
| `fw/ch32v003/board.h` | the boards: pins and `HAVE_*` switches |
| `fw/ch32v003/usb_config.h` | rv003usb settings and the USB descriptors |
| `fw/ch32v003/funconfig.h` | ch32fun settings |
| `proto/mpproto.h` | the protocol, shared with `machprog` |

### Behaviour

- **Start:** on the Wolfskralle, target power on (R9 already holds it on
  while the MCU starts); LED on, then USB.
- **LED (auto):** blinks until the host has configured the device, then
  stays lit and goes dark for 40 ms on each command. `machprog led` changes
  the mode.
- **USB:** the interrupt only copies bytes and picks which buffer to send;
  it never waits for the main loop (docs/protocol.md).
- **Target pins:** SWIO and the Sechs bus pins are floating inputs until
  used. The Sechs pins (Wolfskralle PC5/PC6, Schnecke PC0/PC6) are driven
  only low (open drain), only during a Sechs transaction, and only with
  target power on. On the Schnecke, which has no pull-ups on the socket,
  a released line uses the MCU's internal pull-up. SWIO switches on only with target power on, and off
  whenever target power goes off, so the Wolfskralle cannot feed current
  into an unpowered target through them.
- **Button (Schnecke):** read as a GPIO with the internal pull-up (PD7,
  pressed = low; INFO reports it). This needs the chip's NRST function
  off (the option bytes; docs/boards/schnecke.md).
- **Unsupported commands:** a command the board lacks (SWIO on the
  Schnecke for now, POWER on/off without a switch) answers
  `MP_ST_UNSUPPORTED`; machprog checks the capabilities first and says so.
- **Watchdog:** 4 s. The main loop, every SWIO packet and every long
  wait feed it, so only a hang lets it run out; it then restarts the
  board (USB enumerates again). `machprog info` shows why the
  board last started ("started by"); a watchdog restart is a bug
  worth reporting. It stops while a debugger (WCH-LinkE) halts the CPU.
- **SWIO:** TIM2 and DMA make the pulses, so the USB interrupt runs during
  packets; a command that runs SWIO (such as a long `expert swio test`) answers
  BUSY to the host meanwhile (docs/swio.md).
