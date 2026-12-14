# machprog: the command-line tool

`machprog` drives the Machdyne programmers (Wolfskralle, Schnecke,
Werkzeug) and, through them, their targets: MMOD memory modules, Sechs
modules, the CH32 microcontrollers on Sechs modules, and JTAG devices. It runs on Linux and needs no
libraries (it uses hidraw). macOS and Windows support (through hidapi) is
planned.

**Status (phase 3):** the programmer commands, `sechs scan|info|check`,
the `ch32` commands and the SWIO expert commands are the Wolfskralle's,
tested on Wolfskralle hardware and against simulations. Tested against
simulations only so far: `bootloader`, `update`, `expert spi`,
`expert i2c speed` (phase 1); `mmod`, `selftest`, `led blink` and the
global options `-y`, `-q`, `--json`, `--dry-run` (phase 2); the rest of
`sechs` (phase 3). `sechs update` and `sechs uart` are planned: see
"Planned" below and docs/roadmap.md. New in 2026-12, tested against
simulations and the Werkzeug firmware in an emulator only: the Werkzeug
as a programmer (docs/boards/werkzeug.md) and `jtag`.

## Building and access

```
$ make -C host                 # host/machprog
$ make -C host test            # the host tests
$ sudo cp host/99-machprog.rules /etc/udev/rules.d/
$ sudo udevadm control --reload
```

Then unplug and plug in the programmer. Without the rule, `machprog` only
works as root.

## Use

```
machprog [-p PROGRAMMER] [-v] [-y] [-q] [--json] [--dry-run] GROUP COMMAND [ARGS] [OPTIONS]
```

With one programmer attached, `machprog` finds it. With several, choose
one with `-p`: a board name (`schnecke`, `wolfskralle`, `werkzeug`), a
serial number (see `list`), or a `/dev/hidrawN` path. Only one `machprog` at a time can
use a programmer. `-v` adds the transfer counters (below) to any command.

| Global option | |
|---|---|
| `-y` | do not ask before destructive operations (without a terminal, machprog never asks: it refuses unless `-y`) |
| `-q` | less output: no progress |
| `--json` | results as JSON, one object per line (the `mmod` commands; more groups later) |
| `--dry-run` | show what would change and change nothing (`mmod write`, `mmod erase`) |

Addresses and lengths take `4096`, `0x1000`, `64K` and `2M`.

`machprog` reads what the programmer can do (its capabilities,
docs/protocol.md section 7) and refuses commands it cannot do, saying
which board it is: `ch32` on a Schnecke before phase 4, for example.

`--help` lists the commands; `--help-expert` adds the expert commands.

Exit status: 0 done, 1 the target or the programmer failed, 2 a usage
error (or a command the programmer cannot do).

### The programmer

| Command | |
|---|---|
| `list` | the programmers attached: hidraw path, name, serial number |
| `info` | board, firmware, protocol, uptime, supply voltage, target power, LED, capabilities, Sechs bus clock, button, counters, why it last started |
| `led on\|off\|auto\|blink` | the LED (auto: lit, dark briefly on each command, blinking during long MMOD operations; blinks slowly until USB is configured; blink: fast, as for a failed module in the factory loop) |
| `power [on\|off\|status] [-m ms]` | switch target power or show it (on boards that switch it: the Wolfskralle); `-m` watches the supply voltage for up to 200 ms after switching |
| `ping [count] [-l bytes] [-w ms] [--cycle n]` | round trips with random data, each checked; `-l` fixes the payload size (0-118), `-w` makes the programmer wait in each, `--cycle` power-cycles the target every n pings |
| `profile [--reset]` | where the programmer's time went |
| `bootloader` | restart the programmer into its USB bootloader (docs/bootloader.md); the Werkzeug restarts into the Werkzeug Toolbelt menu instead |
| `selftest` | the production test of a programmer, with the socket empty: protocol, supply (3.0-3.6 V), not restarted by the watchdog, 300 round trips of every size, the socket's lines free (Sechs bus not stuck, MISO not stuck high), the LED (blinks for 2 s: by eye), the button (press and release; skipped with `-y` or without a terminal), the protocol counters; PASS or FAIL |
| `update FW.bin [--force]` | write the programmer's own firmware through its bootloader: checks that the image is for this board (`--force` skips that), restarts into the bootloader, runs minichlink, waits for the programmer to come back; also works with only the bootloader attached (then with `--force`). Not for the Werkzeug: its firmware is a `.uf2` to copy (docs/boards/werkzeug.md) |

### `mmod`: MMOD memory modules (Schnecke, Werkzeug)

docs/mmod.md has the details: what is recognised and how, what `write`
does, devices without an ID, the factory loop.

| Command | |
|---|---|
| `mmod info` | MMOD or MMOD-D; for each device its ID, vendor, class, size, address width, page and sector, where the profile came from, the chip select check, block protection |
| `mmod read [ADDR [LEN]] [-o FILE]` | a hex dump (default 256 bytes), or into FILE (default the whole device); checked against the programmer's CRC |
| `mmod write FILE [ADDR]` | compare sector CRCs and skip identical sectors, keep the rest of partial sectors, erase only what is not blank, skip blank pages, verify by CRC; `--full`, `--no-verify`, `--no-preserve`, `--dry-run`, `--factory-loop` |
| `mmod verify FILE [ADDR]` | by CRC on the programmer; on a difference the first differing address |
| `mmod erase ADDR LEN`, `mmod erase --all` | whole sectors (asks before rounding outwards, and before erasing at all unless `-y`); checked blank afterwards |
| `mmod blank [ADDR [LEN]]` | is it erased? |
| `mmod crc [ADDR [LEN]]` | CRC-32 (the same as `crc32 FILE`), computed on the programmer |
| `mmod protect [status\|off]` | the block-protection bits; `off` clears them (SST26: the global unlock) |
| `mmod test [--destructive]` | read checks; `--destructive`: a pattern test of the whole device, left erased; `--factory-loop` |

Options: `--dev 0|1` (the device on an MMOD-D; default 0), `--khz N`
(default 6000).

### `sechs`: Sechs modules

docs/sechs.md has the details.

| Command | |
|---|---|
| `sechs scan` | what answers on the Sechs bus (pins A and B), with each module's `mod`, `fw` and `label` |
| `sechs info [ADDR]` | a module's status, OK, fault, CAPS and INFO |
| `sechs check [IMAGE] [--no-restart] [--no-console]` | is Machdyne BASIC installed and running (docs/sechs.md); restarts the module first where the programmer switches target power |
| `sechs halt\|run\|reset` | CONTROL: stop the program, run the program in memory, restart the module |
| `sechs hold\|identify\|program` | CONTROL, where CAPS says the module can (`program`: its programming mode) |
| `sechs addr [OLD] NEW` | move a module to another address (stored on the module) |
| `sechs label TEXT` | the module's label (CAPS bit 3) |
| `sechs reg N [VALUE]` | program register N (0-15; BASIC's `REG N`), read or write |
| `sechs console` | the I2C console, interactive; Ctrl-C sends a break, twice (or Ctrl-D) leaves |
| `sechs send FILE` | type FILE's lines at the console and show the output; the last line's success is the exit status |
| `sechs ls` | the files (`DIR`) |
| `sechs get NAME [-o FILE]` | a file (`TYPE`) |
| `sechs put FILE.bas [--as NAME]` | upload a BASIC program (program lines only: refused if a line has no number), as `BOOT.BAS` unless `--as`; halts a running program first; read back and compared with the module's `LIST`; `--no-verify`, `--run`, `--all` (every module on the bus), `--factory-loop`, `--json` |
| `sechs verify FILE.bas [--as NAME]` | does the module hold this program? (replaces the program in its memory, not the file) |
| `sechs rm NAME` | delete a file (`DEL`) |
| `sechs backup DIR` | every file, plus `SECHS-INFO.txt` (address, CAPS, INFO, registers), into DIR |
| `sechs restore DIR` | the programs (`*.BAS`) in DIR back onto the module; asks unless `-y` |

All but `scan` and `info ADDR` take `-a ADDR` (the module); without it,
the only Sechs module on the bus. The console commands (`ls`, `get`, `rm`,
`backup`, `send`) need BASIC's command line: with a program running they
stop and say so (`sechs halt` first); `put`, `verify` and `restore` halt
the module themselves and leave it halted (`--run`, `sechs run`).
docs/sechs.md describes how `put` works.

### `ch32`: the microcontroller on a module

| Command | |
|---|---|
| `ch32 id` | connect, stop the chip, show what it is (chip, flash size, read protection, unique ID), restart it |
| `ch32 flash IMAGE.bin [--force] [--check]` | write the module's firmware: Machdyne BASIC for LS10A or LS11A (checked against the chip), or with `--force` any firmware; verified, then restarted (docs/programming.md); `--check`: then `sechs check` with this image |
| `ch32 verify IMAGE.bin` | does the module hold this image (followed by 0xFF to the end of its flash)? |
| `ch32 read [ADDR [LEN]] [-o FILE]` | read memory, by default the whole flash, twice; a hex dump, or into FILE |
| `ch32 crc [ADDR [LEN]]` | CRC-32 of memory, by default the whole flash, computed on the programmer |
| `ch32 resume` | restart the chip's program |

`id`, `read` and `crc` take `--attach` (only talk to the running chip),
`--restart` (restart it first: on Wolfskralle v0 by switching target
power off and on) and `--halt` (leave it stopped); docs/debug.md explains
them. All but `resume` take `--slow`: without the fast paths
(docs/programming.md).

### `expert` (shown by `--help-expert`)

| Command | |
|---|---|
| `expert swio on\|off` | the SWIO pins; on needs target power |
| `expert swio timing [name=ticks ...]` | show the SWIO timing, or change it until the programmer restarts (names: period, one, one-pp, zero, read, thresh, mode, stop) |
| `expert swio test [count] [--load]` | write and read back the debug data register count times and show the measured pulses; `--load` with USB pings in between |
| `expert swio scan [count] [--apply]` | find the working timing for the module in the contacts (docs/swio.md); `--apply` uses it |
| `expert swio raw read REG` / `expert swio raw write REG VALUE` | one packet, with every pulse measured |
| `expert dmi (r REG \| w REG VALUE)...` | debug module registers, up to 20 operations in one go |
| `expert spi on [--mode 0-3] [--khz N]` / `expert spi off` | SPI on the socket (Schnecke; default 1000 kHz asked, the clock chosen is shown), or the pins released |
| `expert spi xfer [--dev 0\|1] [--keep] [--pulldown] [-r N] [HEX...]` | one SPI transaction: write the bytes, read N; `--dev 1` the second device of an MMOD-D; `--keep` leaves it selected for the next `xfer`; `--pulldown` makes an absent device read 0x00 |
| `expert spi id [--dev 0\|1]` | a memory's JEDEC ID (0x9F) |
| `expert spi bench [KB]` | read KB (default 16) from the memory, as fast as the link allows: bytes/s |
| `expert i2c speed [KHZ]` | show or set the Sechs bus clock (1-100 kHz) until the programmer restarts |
| `mmod widths [ADDR]` | 16 bytes read with 2, 3 and 4 address bytes, side by side (devices without an ID) |
| `mmod ... -t nor\|fram\|eeprom --size N [--addr-bytes 2\|3\|4] [--page N] [--sector N]` | the profile of a device without an ID; without `-t`, the others correct a detected profile |
| `mmod ... --no-engine` | without the programmer's MMOD engine: everything from SPI transfers (slower; for comparing, and for firmware before 0.12) |

Examples:

```
$ machprog info
$ machprog -p schnecke info
$ machprog power on -m 100              # Wolfskralle: how far does the 3.3V rail dip?
$ machprog ping 100000                  # the link test
$ machprog ping 10000 --cycle 100       # with target power cycled every 100 pings
$ machprog expert swio scan --apply     # find the timing for this module
$ machprog ch32 id
$ machprog ch32 read -o ls10a.bin       # the whole flash, read twice
$ machprog ch32 flash basic-ls10a.bin --check
$ machprog sechs scan
$ machprog sechs put blink.bas --run          # upload as BOOT.BAS, run it
$ machprog sechs backup module-7/
$ machprog update machprog-schnecke.bin       # the programmer's own firmware
$ machprog expert spi on --khz 6000           # Schnecke, an MMOD in the socket
$ machprog expert spi id
$ machprog expert spi xfer 03 00 00 00 -r 16  # READ 16 bytes from 0
$ machprog expert spi bench 64
$ machprog mmod info
$ machprog mmod write bitstream.bin           # only what changed, verified
$ machprog mmod read -o backup.bin
$ machprog mmod write image.bin --factory-loop --json
$ machprog selftest                            # a programmer, socket empty
```

### `jtag`: JTAG devices (Werkzeug)

docs/jtag.md has the details: chain detection, the known parts, what the
SVF player supports.

| Command | |
|---|---|
| `jtag scan [--json]` | the devices on the chain, nearest TDO first: IDCODE, vendor, part (if known), IR length; and the IR length in all. "no JTAG chain" if TDO is stuck (nothing connected, no target power, TDI and TDO swapped) |
| `jtag svf FILE.svf` | play an SVF file (`ecppack --svf`, or what Diamond, Vivado or openFPGALoader export): configure an FPGA, program its flash. Stops at the first TDO mismatch with the file's line, the bit, and what was read and expected; at the end, the time, the scans, the checks and the idle cycles |
| `jtag reset` | reset the TAP: five TMS 1 cycles, then Run-Test/Idle |
| `jtag off` | release the JTAG pins (inputs) |
| `--khz N` | the TCK clock (default 1000); the programmer takes the fastest it can make not above it, and machprog prints it |

The pins are the Werkzeug's GPIO header 1-4: TCK, TDI, TDO, TMS
(docs/boards/werkzeug.md), shared with SWIO and RESETN: `jtag` and `ch32`
hand them over to each other.

### The emulator

`MACHPROG_EMU=HOST:PORT` makes machprog talk to a programmer in an
emulator over TCP (`host/mpemu.c`) instead of hidraw: the Werkzeug test
(`fw/rp2040/test/emu/run.sh`) runs the real machprog this way against
the firmware in rp2040js. Waits run the emulated chip, so timeouts are in
emulated time.

## Planned

The commands below were agreed for the coming phases (docs/roadmap.md);
they are not implemented yet. `--json` will extend to them.

### `expert spi` and `expert i2c` move to `machctl` (phase 6)

Raw bus access belongs with the I/O commands: `machctl spi` and
`machctl i2c` (docs/machctl.md) replace `expert spi xfer`, `expert spi id`
and `expert i2c speed`. The old names keep working for one release, with
a note.

### `fpga` (phase 8)

`fpga load`, `fpga flash`, `fpga mmod`: docs/jtag.md section 5.

### `sechs` (phase 4 and later)

| Command | |
|---|---|
| `sechs update IMAGE.bin` | PROGRAM, write the firmware through pin A (`ch32 flash`), wait, `sechs check` (phase 4) |
| `sechs uart [BAUD]` | the UART console on pins C/D, where the programmer has it |
| `sechs put --shared` | modules sharing one address (a batch), paced writes (Sechs 11.3) |

### Factory loop

`--factory-loop` works on `mmod write`, `mmod test` (docs/mmod.md) and
`sechs put` (docs/sechs.md); `sechs update` gets it in phase 4: wait for a
module to be inserted, run the job, show PASS or FAIL (and on the LED:
steady for pass, fast blink for fail), wait for the module to be
removed, again; Ctrl-C prints the totals. With `--json`, one line per
module.

## When a command times out

`machprog` says why:

- **still busy**: the programmer answered "busy" to the end. It is running
  a command, perhaps one an earlier machprog left behind when it gave up.
  Wait a moment and try again; `machprog info` answers as soon as it is
  free.
- **USB transfers failed**: see `dmesg`; unplug and plug in the
  programmer.
- **no matching reply**: it answered, but never to this request (it kept
  losing the request): a bad USB connection.

`-v` adds the transfer counters. `machprog info` shows why the programmer
last started: "WATCHDOG" means its firmware hung and restarted itself,
which is a bug: please report it with what you were doing.

## Reading the counters

`ping` (and any command with `-v`) prints what happened underneath:

- **host:** reports sent (sets) and fetched (gets); busy answers; resends
  (the device did not have the request, so it was sent again); set and get
  errors (the USB transfer failed); bad replies (wrong length or CRC);
  timeouts (a command given up, which is an error).
- **device:** repeats answered from the kept reply (a request arrived
  twice; it ran once); bad requests (CRC); requests rejected because a
  command was running.

On a healthy link, after a ping run, everything except sets, gets and busy
should be 0. Errors that the protocol recovered from are not failures,
but their number says how good the USB link is.
