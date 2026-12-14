# machctl: the programmers as remote I/O

**Status: proposal (2026-11). Nothing here is built yet; the phases are
in docs/roadmap.md.**

`machctl` turns a machprog programmer into a remote I/O device: switch
outputs, read inputs and sensors, talk I2C, SPI, UART and 1-Wire, from a
Linux shell, a cron job, a script or Zeitlos. In spirit it is Machdyne's
[atio](https://github.com/machdyne/atio) grown up, or a Bus Pirate that
is also scriptable from the command line:

```
$ machctl gpio pump on --for 5m          # a labelled output, switched off again by the programmer
$ machctl adc soil                       # prints 1.652 (volts)
$ machctl i2c 0x48 w 00 r 2              # a temperature sensor's register 0
$ machctl 'gpio h5 on; delay 10ms; adc adc0; gpio h5 off'   # one batch, one USB round trip
```

and on Werkzeug the same commands can be typed at its USB serial console,
with no host tool at all.

## 1. Where it fits

machprog stays **one project**: one repo, one protocol, one release. It
gets a second program:

| Program | Job | Examples |
|---|---|---|
| `machprog` | program things: write, verify, back up; refuse what is unsafe | `mmod write`, `sechs put`, `ch32 flash`, `jtag` / `fpga` (docs/jtag.md) |
| `machctl` | control things: drive and read pins and buses, in scripts and cron jobs | `gpio`, `adc`, `pwm`, `i2c`, `spi`, `uart`, `1wire`, `wait`, `watch` |

They are two programs because they serve different people and different
habits: `machprog` is run by hand, says a lot, asks before it destroys;
`machctl` is run by scripts, prints one value per line and keeps its
output format stable. Both are thin front ends on one host library
(`host/lib`: finding the device, the transports, the protocol, locking),
built and released together. `machprog expert spi` and `expert i2c` move
to `machctl` (`machctl spi`, `machctl i2c`), where raw bus access
belongs; `machprog` keeps `expert swio` and `expert dmi`.

The pieces, in the architecture's layers (docs/architecture.md):

```
  front ends    machprog          machctl (CLI, scripts)     Werkzeug console    Zeitlos (shell, cron, Scheme)
                    \                  |                          |                    /
  core/ctl           \        the command language: text -> operations (portable C99)
                      \                |                          |                  /
  transport       host/lib: HID (CH32V003 boards), vendor bulk (Werkzeug)     local pins (Werkzeug,
                                       |                                       Zeitlos, Linux gpiochip)
  device          the IO engine: runs a batch of operations next to the pins, with exact timing
```

- **`core/ctl`**: the command language. It parses a line of text into
  *operations* and formats their results. Portable, freestanding C99 like
  the other cores, so the same parser runs in `machctl`, in Werkzeug's
  firmware (its console) and in Zeitlos. A command means the same thing
  everywhere.
- **The IO engine** (protocol version 9): a list of operations, sent as
  one request, run by the programmer one after another with its own
  timing, the results returned in one reply. This is the MMOD engine's
  idea (the loop runs next to the target) applied to pins.

## 2. Hosts and what they can do

| | Werkzeug | Schnecke | Wolfskralle | Zeitlos (its own pins) |
|---|---|---|---|---|
| Pins | 16 on the IO header, 8 on the PMOD, 2 LEDs | the socket's 4 signal pins (SS, MOSI, MISO, SCK), LED, button | the Zwölf contacts A, B, H; target power | up to 8 PMOD ports of 8 pins |
| ADC | 4 inputs (GPIO26-29), 12 bits | none (no ADC channel reaches the socket) | none | none |
| PWM | every pin | where a timer channel reaches the pin (per pin, to check) | — | stream engines |
| I2C, SPI | any pins (PIO), hardware on some | the socket: I2C bit-banged, SPI in hardware | I2C on A/B (the Sechs bus) | bit-banged, stream engines |
| UART | hardware and PIO | — (timer-and-DMA UART only if phase 1's stretch goal works) | — | 16550, stream engines |
| 1-Wire, shift registers | yes | yes | — | yes |
| Fast capture, streams | PIO, DMA: `watch`, ADC streams | `watch` by polling, slow | — | stream engines |
| JTAG | fast (PIO) | slow, through the socket (docs/jtag.md) | — | through its GPIO |
| USB | full speed: vendor bulk + CDC console | low speed: HID | low speed: HID | — (it is the host) |
| Flash for the engine | plenty | about 8 KB free today, before phase 4's SWIO | about 3 KB free: a reduced engine | — |

**Werkzeug is the main machctl device.** The Schnecke is a small
four-pin adapter (an I2C sensor, an SPI part, a relay), and the
Wolfskralle offers only its contacts (useful for power-cycling a module
from a script). Each board says what it has: INFO's capability bitmap
grows I/O bits, and the engine's pin table gives every pin's name and
what it can do, so `machctl pins` lists them and a command a pin cannot
do is refused before anything happens.

## 3. Why not CDC-ACM, and what makes it fast

atio talks AT commands over CDC-ACM. The serial link is not what limits
it: CDC-ACM moves its data on bulk endpoints, the same as any vendor
interface, at up to about 1 MB/s at full speed. What costs time is that
**every command is a round trip**: send a line, wait for `OK`, send the
next. At full speed each round trip is at least two 1 ms USB frames,
plus the tty layer on both sides. On the CH32V003 boards it is worse: a
full 128-byte request took about 8 ms on the Wolfskralle
(docs/boards/wolfskralle-hwtest.md).

So the speed comes from three things, in this order:

1. **Batches.** `machctl` sends all the operations of an invocation (or
   a script) as one request and gets all the results in one reply: one
   round trip, however many operations. Timing inside a batch (`delay`,
   `pulse`, `wait`) is the programmer's, accurate to microseconds, not
   the host's.
2. **Engines next to the pins.** I2C, SPI, 1-Wire, shifting and JTAG run
   in the programmer (PIO on Werkzeug), so the link carries bytes, not
   bit-level steps.
3. **The transport.** This matters for throughput (FPGA bitstreams,
   ADC streams, logic captures), not for switching a pump:

| | CH32V003 boards (Schnecke, Wolfskralle) | Werkzeug (RP2040) |
|---|---|---|
| USB | low speed: control and interrupt transfers only, so no bulk and no CDC at all | full speed |
| machprog protocol | HID feature reports, as now (no driver anywhere) | a **vendor bulk interface**: the same frames, larger, streamed |
| throughput | about 15 KB/s (a 120-byte payload per 8 ms request) | about 1 MB/s |
| for people | — | a CDC-ACM console (the command line) and a UART passthrough |

The vendor bulk interface carries the same frames as HID (docs/protocol.md;
version 9 adds a 16-bit length on bulk so a frame can carry up to 4 KB).
It needs no driver: Linux reaches it through usbfs (no library, as
hidraw now; a udev rule grants access), Windows through WinUSB by its
Microsoft OS 2.0 descriptor, macOS through IOKit or libusb. Keeping the
machine protocol off the CDC port also means ModemManager, which probes
new ttyACM devices with AT commands, never mixes into it, and the
console stays free for a person.

HID on Werkzeug as well (the old plan) is dropped: the host library needs
the bulk transport anyway, and one transport per board is simpler to
test. Werkzeug answers INFO with board 0x20, as reserved.

## 4. The command language

One line is one or more commands separated by `;`. The same text works
as `machctl` arguments, as lines of a script file (`machctl -f`), on
Werkzeug's console and in Zeitlos. A whole line, or a whole script, is
one batch.

### Pins

A pin has the board's name (the connector's pin: Werkzeug's IO header
`h1`-`h20` and PMOD `pmod1`-`pmod12`; the Schnecke's socket `1`-`4`), the
chip's name as an alias (`gpio5`, `pc0`, `adc0`), and a label you give it
(`pump`), stored in the programmer. Power and ground pins have names too,
and are refused.

### Commands

| Command | Does | Prints |
|---|---|---|
| `pins` | the board's pins, labels, what each can do, their state | a table |
| `gpio PIN` | read | `0` or `1` |
| `gpio PIN on\|off\|1\|0` | drive (makes it an output) | — |
| `gpio PIN in [pullup\|pulldown\|float]` / `out` / `od` (open drain) | set the mode | — |
| `gpio PIN on --for TIME` | on now, off after TIME, timed by the programmer | — |
| `pulse PIN TIME [high\|low]` | one pulse | — |
| `pwm PIN FREQ DUTY%` / `pwm PIN off` | | the frequency chosen |
| `adc PIN [--avg N] [--raw]` | read an analog input | volts (or the raw count) |
| `delay TIME` | wait, inside a batch | — |
| `wait PIN rising\|falling\|high\|low [--timeout TIME]` | wait for an edge or a level | the time waited; exit status 3 on timeout |
| `watch PIN... [--for TIME]` | stream edges with timestamps, until Ctrl-C or TIME | one line per edge |
| `i2c scan` / `i2c ADDR w BYTES... r N` | an I2C transaction (`w` then `r`: a repeated start) | the bytes read |
| `spi [--cs PIN] [--mode M] [--khz F] w BYTES... r N` | an SPI transaction | the bytes read |
| `uart [--baud B] send TEXT\|BYTES recv N\|TIME` | a UART exchange | what came back |
| `1wire scan` / `1wire ROM w BYTES... r N` | 1-Wire | the ROM codes, the bytes |
| `shift --clk PIN --out PIN [--in PIN] BITS` | bit-banged shifting (shift registers, odd protocols) | the bits read |
| `label PIN NAME` | name a pin (stored) | — |
| `default PIN on\|off\|in` | the pin's state at power-up and after a lease runs out (stored) | — |

`TIME` is `10us`, `250ms`, `5s`, `10m`. Bytes are hex (`9f`, `0x9f`),
or `'text'`. The bus commands take their pins from options or from the
board's defaults (`--sda`, `--scl`, `--cs`, ...), so on Werkzeug any pins
work.

Deliberately not in the language: variables, conditions, loops. Logic
stays on the host, in the shell, in cron, in Scheme on Zeitlos. A batch
is a fixed list of steps, which is what lets it run in one request. The
one exception is safety, below, which has to live in the programmer.

### Output and exit status

One value per line, in the order of the commands; `--json` for an array
of results. Exit status: 0 ok, 1 an operation failed (the batch stops
there and says which), 2 no programmer, 3 a `wait` timed out, 4 refused
(the pin cannot do that, or is reserved). Nothing else is printed unless
`-v`.

### Choosing the programmer

`machctl list` shows the attached programmers with their serial numbers
and names. `-d` picks one by serial, by name (`machctl name greenhouse`
stores it in the programmer) or by device path. A udev rule gives each a
stable `/dev/machprog/SERIAL`. Several programs may use one programmer
at once (a cron job while a daemon watches): the host library locks the
device for each request and reply, and the programmer runs one batch at
a time.

## 5. Driving real things: safety

A cron job that switches a pump on and then dies must not leave the pump
running. So the programmer, not the host, holds three guards:

| Guard | How |
|---|---|
| **Timed outputs** | `gpio pump on --for 5m`: the programmer switches it off after 5 minutes, whatever happens to the host. |
| **Defaults** | `default pump off`: applied at power-up (before USB comes up) and whenever a lease runs out. Every pin starts as an input until it has a default. |
| **Leases** | `machctl lease 30s`: if no request arrives for 30 s, every output goes to its default. For daemons that hold a programmer; renewed by any request. |

Outputs otherwise keep their state after `machctl` exits; that is what a
cron job needs (`machctl gpio light on` at 06:00, `off` at 22:00).
Reserved pins (USB, the programmer's own) are never driven. Pins that
`machprog` is using (the socket during an `mmod write`) are refused to
`machctl` until it is done.

## 6. Examples

Cron on a Linux box with a Werkzeug:

```
# m h dom mon dow
*/10 *  *   *   *   machctl -d greenhouse adc soil >> /var/log/soil.log
0    6  *   *   *   machctl -d greenhouse gpio pump on --for 5m
```

A sensor read as one batch (an SHT3x: start a measurement, wait, read 6
bytes):

```
$ machctl 'i2c 0x44 w 24 00; delay 20ms; i2c 0x44 r 6'
```

A script file, `relay.mc`, run with `machctl -f relay.mc`:

```
# toggle the relay, check the feedback contact
gpio relay on
delay 50ms
gpio relay-sense
gpio relay off
```

On Werkzeug's console (`minicom -D /dev/ttyACM0`):

```
werkzeug> i2c scan
0x44 0x48
werkzeug> adc adc0
1.652
werkzeug> help gpio
```

## 7. Werkzeug's console

Werkzeug's machprog firmware (phase 7; one app under Werkzeug Toolbelt, Werkzeug's
boot manager in machdyne/werkzeug) has a USB serial console with the same
language (`core/ctl` runs in the firmware), plus `help`, line editing and
history. Because the target cores are portable too, the console can also
look at targets: `mmod info`, `sechs scan`, `sechs console 0x0c`, `jtag
scan`. Programming from the console needs a file to program, so writing
images stays with `machprog`. A second CDC port is a raw UART passthrough
(docs/roadmap.md, decisions), for a module's UART console.

atio's AT commands are not carried over: its users move to the console or
to `machctl` (to decide: see open questions).

## 8. Zeitlos

Zeitlos can play both roles:

- **As a host** of a programmer over USB. Its USB host stack already
  enumerates low- and full-speed devices, sends HID SET_REPORT (keyboard
  LEDs) and binds CDC-ACM and vendor-class bulk serial adapters
  (zeitlos docs/usb_host.md). A machprog transport in its `usb` driver
  (HID feature reports, GET and SET, for the CH32V003 boards; vendor bulk
  for Werkzeug) lets a `machctl` command in the posix shell, Zeitlos's
  `cron` and Scheme drive a programmer, with the same commands as on
  Linux.
- **As the I/O device itself.** Zeitlos has its own GPIO on PMOD ports
  with bit-banged I2C and SPI and stream engines (zeitlos docs/gpio.md).
  `core/ctl` with a Zeitlos backend makes `machctl gpio 0.3 on` drive its
  own pins: a script written for a Werkzeug runs on a Zeitlos machine's
  PMOD with only the pin names changed.

Zeitlos already has its own `mmod` app and `sechs` command (on `sechsm`,
like `machprog`); whether they move onto machprog's cores is decided in
phase 9 (docs/roadmap.md).

A Linux host can be the I/O device the same way: a `gpiochip` /
`i2c-dev` / `spidev` backend makes `machctl --local` drive a Raspberry
Pi's own header (the "local bus" host the roadmap already has).

## 9. The protocol: version 9

New in version 9 (details when it is built):

| | |
|---|---|
| Capabilities | INFO's bitmap gains GPIO, ADC, PWM, UART, ONEWIRE, JTAG, STREAM |
| `IO_PINS` | the pin table: name, alias, what each pin can do, label, default |
| `IO_LOAD`, `IO_RUN` | load a batch of operations (several frames on HID, one on bulk), run it, return the results; a failed operation stops it and is named |
| `IO_STORE` | labels, names, defaults, kept in the programmer's flash |
| `IO_LEASE` | set or renew the lease |
| `IO_STREAM` | `watch` and ADC streams: buffered edges and samples with timestamps (polled on HID, streamed on bulk) |
| bulk framing | the same header plus a 16-bit length; frames up to 4 KB |

The operations are a small byte code: `MODE`, `WRITE` (several pins at
once), `READ`, `PULSE`, `DELAY`, `WAIT`, `ADC`, `PWM`, `I2C`, `SPI`,
`UART`, `ONEWIRE`, `SHIFT`, `JTAG_TMS`, `JTAG_SHIFT`, `TIMED`. Each is a
few bytes; results are appended in order. The engine fits a CH32V003's
2 KB of RAM with a batch buffer of 256 bytes.

## 10. Open questions

- **atio:** retire it, or keep its `AT+GPIO` commands on Werkzeug's
  console for existing users?
- **Pin names** on Werkzeug: the header's pin numbers (`h5`), or the
  RP2040's GPIO numbers (`gpio4`) first? (Both work; the question is
  which `pins` shows.)
- **Bus Pirate syntax** (`[0x90 0x00 [0x91 r:2]`) as an alternative form
  for I2C and SPI on the console: wanted?
- **A daemon** (`machctl serve`: a socket, HTTP or MQTT) for systems that
  watch inputs all the time: later, or never (cron and `watch` may be
  enough)?
- **Voltages:** Werkzeug's pins are 3.3 V; does `adc` report volts at the
  pin only, or allow a divider per pin (`adc soil` scaled by a stored
  factor)?
