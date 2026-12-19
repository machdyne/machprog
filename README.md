# machprog

Programming and talking to Machdyne's programmable modules:

- **MMOD** memory modules (SPI NOR flash, SuperFlash, EEPROM, F-RAM; MMOD
  and the two-device MMOD-D),
- **Sechs** modules (the six-pin module interface, for example the Zwölf
  LS10/LS11 running Machdyne BASIC), and the CH32 microcontrollers on
  them,
- **MSP430** chips through their ROM bootloader on the Sechs bus: the
  LS30 (MSP430FR2433), with no TEST pin and no soldering
  ([docs/msp430.md](docs/msp430.md)),
- **JTAG** devices, above all FPGAs: chain scans and SVF files now, the
  FPGA flows planned ([docs/jtag.md](docs/jtag.md)),

and, with `machctl` (planned: [docs/machctl.md](docs/machctl.md)), using
the same programmers as remote I/O: switching outputs, reading sensors,
talking I2C, SPI, UART and 1-Wire from scripts, cron jobs and Zeitlos,

from several hosts:

| Host | What it is | Status |
|---|---|---|
| [Wolfskralle](https://github.com/machdyne/wolfskralle) | spring-contact programmer for CH32 MCUs and Zwölf modules (CH32V003, USB) | works on hardware: flashes and verifies an LS10A in 8.4 s |
| [Schnecke](https://github.com/machdyne/schnecke) | USB stick with an MMOD/Sechs socket (CH32V003, USB) | phases 1-3: firmware, bootloader, the MMOD and Sechs commands written and tested in simulation; hardware bring-up next |
| [Werkzeug](https://github.com/machdyne/werkzeug) | RP2040 USB multi-tool | MMOD, Sechs, CH32 SWIO and JTAG over the same protocol, as an app under Werkzeug Toolbelt; tested end to end in an emulator, hardware tests next ([docs/boards/werkzeug.md](docs/boards/werkzeug.md)); later the main `machctl` device |
| [Zeitlos](https://github.com/machdyne/zeitlos) | Machdyne's operating system | phase 9: `machctl` on a programmer over USB, or on its own PMOD pins; it has its own mmod and sechs apps meanwhile |

See [ldprog](https://github.com/machdyne/ldprog) for ICE40-based devices.

**Status: phase 3, with the Werkzeug and JTAG (2026-12).** One firmware
for both CH32V003 programmers (`BOARD=wolfskralle` or `BOARD=schnecke`),
one for the Werkzeug (`fw/rp2040`), the code that is not about pins
shared between them (`fw/common`), one protocol (version 8, with board
capabilities) and one command-line tool, `machprog`. The Schnecke
has a USB bootloader for updates, and reads, writes, verifies and tests
MMODs and MMOD-Ds (NOR flash, SuperFlash, page EEPROM, F-RAM): only the
sectors that changed are written, and CRCs computed on the programmer
verify them. Both programmers handle Sechs modules: BASIC programs go up
and are read back, files come down, the console is interactive, and a
whole module can be backed up. The Werkzeug does all of that too, and
JTAG: it scans a chain and plays SVF files (an FPGA's bitstream). See
[docs/roadmap.md](docs/roadmap.md) for what comes next.

```
$ make -C fw/ch32v003 deps
$ make -C host deps                         # machdyne/sechs in ext/sechs (or the submodule)
$ make -C fw/ch32v003 BOARD=schnecke        # fw/ch32v003/machprog-schnecke.bin
$ make -C fw/ch32v003 BOARD=wolfskralle     # fw/ch32v003/machprog-wolfskralle.bin
$ make -C host && make -C host test         # host/machprog, and the tests
$ sudo cp host/99-machprog.rules /etc/udev/rules.d/ && sudo udevadm control --reload
$ host/machprog list
$ host/machprog info
$ host/machprog ch32 flash basic-ls10a.bin  # Wolfskralle: write a module's firmware
$ host/machprog sechs scan                  # the Sechs modules on the bus
$ host/machprog mmod info                   # Schnecke: the MMOD in the socket
$ host/machprog mmod write bitstream.bin    # write what changed, verify
$ host/machprog sechs put blink.bas --run   # a BASIC program onto a module
$ host/machprog msp430 flash blink.txt      # an LS30's firmware through its BSL
$ host/machprog jtag scan                   # Werkzeug: the JTAG chain
$ host/machprog jtag svf blinky.svf         # Werkzeug: configure an FPGA
```

The Werkzeug's firmware needs the Pico SDK (2.1.0):

```
$ cmake -S fw/rp2040 -B fw/rp2040/build && make -C fw/rp2040/build   # machprog-werkzeug.uf2
$ fw/rp2040/test/emu/run.sh                 # machprog against it in an emulator
```

## Layout

| Directory | |
|---|---|
| `proto/` | the USB protocol, shared by the firmware and the host (`mpproto.h`) |
| `fw/common/` | the firmware code every board shares: the protocol, SPI and the MMOD engine, the Sechs bus, the CH32 debug module, JTAG |
| `fw/ch32v003/` | the firmware for the CH32V003 programmers (Wolfskralle, Schnecke); `bootloader/` the USB bootloader |
| `fw/rp2040/` | the firmware for the Werkzeug; `test/emu/` its emulator test |
| `host/` | `machprog` (Linux, no libraries) and the host tests |
| `core/` | the target cores: portable C for every host (`core/mmod`, `core/sechs`, `core/jtag`, `core/msp430`) |
| `ext/sechs` | machdyne/sechs (the Sechs master and module core): a submodule, or `make -C host deps` |
| `bus/` | the bus interfaces the target cores use (`mp_spi.h`, `mp_i2c.h`, `mp_jtag.h`; `mp_dmi.h` still a draft) |
| `enclosure/` | the Schnecke's 3D-printable case (OpenSCAD, STLs) |
| `docs/` | the documentation, below |

## Documentation

| Document | |
|---|---|
| [docs/roadmap.md](docs/roadmap.md) | the phases, the decisions made, what is deferred |
| [docs/architecture.md](docs/architecture.md) | how the pieces fit: targets, buses, hosts, the protocol |
| [docs/machprog.md](docs/machprog.md) | the command-line tool: commands now, and the commands planned |
| [docs/mmod.md](docs/mmod.md) | MMOD memory modules: what is recognised, how writing works, the factory loop |
| [docs/protocol.md](docs/protocol.md) | the USB protocol (version 8) |
| [docs/machctl.md](docs/machctl.md) | proposal: `machctl`, the programmers as remote I/O (GPIO, ADC, buses), and Werkzeug's console |
| [docs/jtag.md](docs/jtag.md) | JTAG: the chain, the SVF player, the FPGA flows planned, and working with openFPGALoader |
| [docs/firmware.md](docs/firmware.md) | the firmware: what is shared, building and flashing the CH32V003 boards |
| [docs/bootloader.md](docs/bootloader.md) | the USB bootloader: installing it, updating a programmer's firmware |
| [docs/boards/schnecke.md](docs/boards/schnecke.md) | the Schnecke as the firmware sees it, and what its hardware allows |
| [docs/boards/schnecke-hwtest.md](docs/boards/schnecke-hwtest.md) | bench tests for the Schnecke |
| [enclosure/schnecke/README.md](enclosure/schnecke/README.md) | the Schnecke's enclosure: printing, assembly, the fit checks |
| [docs/boards/wolfskralle.md](docs/boards/wolfskralle.md) | the Wolfskralle as the firmware sees it |
| [docs/boards/wolfskralle-hwtest.md](docs/boards/wolfskralle-hwtest.md) | the Wolfskralle's hardware test records |
| [docs/boards/werkzeug.md](docs/boards/werkzeug.md) | the Werkzeug: installing, pins, what runs where, the emulator test |
| [docs/boards/werkzeug-hwtest.md](docs/boards/werkzeug-hwtest.md) | bench tests for the Werkzeug |
| [docs/swio.md](docs/swio.md) | SWIO: the link to a CH32 target, its timing, the scan |
| [docs/debug.md](docs/debug.md) | connecting to a CH32, identifying and reading it |
| [docs/programming.md](docs/programming.md) | writing a module's firmware, and the failsafe rules |
| [docs/sechs.md](docs/sechs.md) | Sechs modules: the bus, the console, files, backups, the BASIC check |
| [docs/migration.md](docs/migration.md) | what moved here from the Wolfskralle repo, and the new names |
| [docs/history/](docs/history/) | the Wolfskralle's plan and wolfctl reference, for the record |

## License

The contents of this repo are released under the [Lone Dynamics Open
License](LICENSE.md). ch32fun and rv003usb, fetched by `make deps`, have
their own (MIT) licenses; machdyne/sechs (`ext/sechs`) has its own. The
Werkzeug firmware's SWIO driver is ported from Machdyne BASIC
(machdyne/basic).
