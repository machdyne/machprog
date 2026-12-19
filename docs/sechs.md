# Sechs modules

**Status (phase 3):** the commands for Sechs modules: the bus (`scan`,
`info`, CONTROL, addresses, registers), the I2C console, and files
(`ls`, `get`, `put`, `verify`, `rm`, `backup`, `restore`, with
`--factory-loop` for `put`). Written and tested against simulated modules
(below); not yet on hardware. `sechs check` is the Wolfskralle's, from
phase 0.

Sechs is the module bus of Machdyne's programmable modules: pins 1 (A,
SCL) and 2 (B, SDA) carry I2C, and every Sechs module answers there with
a signature, its status and an identity text. The specification, the
Sechs master (`sechsm`) and `sechsctl` are in
[machdyne/sechs](https://github.com/machdyne/sechs). Machdyne BASIC on an
LS10A or LS11A is a Sechs module at address 0x0C.

Both programmers drive the bus:

- the **Wolfskralle** through its spring contacts (PC5/PC6, 10K pull-ups
  to target power, about 40 kHz); it can switch the module's power;
- the **Schnecke** through its 6-pin socket (pins A and B are PC0 and PC6,
  with no pull-ups on the board: the MCU's internal pull-ups hold the
  lines, so the bus runs at about 10 kHz, as the specification asks of
  carriers with weak pull-ups). It cannot switch the module's power.

```
$ machprog sechs scan                      # what answers on the bus
$ machprog sechs info                      # a module's registers and INFO
$ machprog sechs put blink.bas             # upload as BOOT.BAS, read back
$ machprog sechs put blink.bas --run       # ... and run it
$ machprog sechs ls
$ machprog sechs get LOG.DAT -o log.dat
$ machprog sechs console                   # type at the module
$ machprog sechs backup module-7/          # every file, INFO, the registers
$ machprog sechs put blink.bas --factory-loop    # module after module
$ machprog sechs check                     # is BASIC installed and running?
```

## 1. Building

The Sechs master comes from machdyne/sechs, in `ext/sechs`:

```
$ git submodule add https://github.com/machdyne/sechs ext/sechs   # once, in the repo
$ git submodule update --init                                     # in a clone
$ make -C host deps            # or: clone it there at the pinned commit
```

`make -C host deps` does nothing when `ext/sechs` is there already, and
otherwise clones machdyne/sechs at the commit the host Makefile names
(`SECHS_COMMIT`), as the CI does.

## 2. Choosing a module

Every command below talks to one module: the one given with `-a ADDR`,
or else the only Sechs module on the bus (several: machprog asks for
`-a`). `sechs info ADDR` also takes the address as an argument. Addresses
take `0x0C` or `12`.

| Command | |
|---|---|
| `sechs scan` | what answers on the bus: address, Sechs version, `mod`, `fw`, `label` |
| `sechs info [ADDR]` | status, OK, fault, CAPS, INFO |
| `sechs halt`, `run`, `reset` | CONTROL: stop the program, run the program in memory, restart the module |
| `sechs hold`, `identify`, `program` | CONTROL, where CAPS says the module can (bit 6, 4, 7); `program`: its programming mode (an LS11: SWIO on pin A for 10 s) |
| `sechs addr [OLD] NEW` | move a module to another address (0x08-0x77); the module stores it. Refused if anything answers at NEW already (a module or any other I2C device) |
| `sechs label TEXT` | the module's label (up to 32 characters; CAPS bit 3), checked in INFO afterwards |
| `sechs reg N [VALUE]` | program register N (0-15, Sechs 0x80-0x8F; BASIC's `REG N`): read, or write |

## 3. The console

| Command | |
|---|---|
| `sechs console` | the I2C console, interactive: lines typed are sent when Enter is pressed, the module's output shows as it comes (also a running program's). Ctrl-C sends a break (it stops BASIC's program); Ctrl-C twice, or Ctrl-D, leaves |
| `sechs send FILE` | each line of FILE typed at the console in turn, with the output shown, as `sechsctl send` does (each line complete when the console has been quiet for 300 ms); the exit status is 1 if the module said any line failed (OK bit 4). Unlike `put`, the lines run: `send` is for commands, `RUN` included |

## 4. Files

Sechs modules keep their programs and data as files, handled by commands
typed at a console (Sechs 12.1: `DIR`, `TYPE`, `SAVE`, `LOAD`, `DEL`).
machprog types them at the I2C console and reads the answers.

| Command | |
|---|---|
| `sechs ls` | the files (`DIR`) |
| `sechs get NAME [-o FILE]` | a file (`TYPE`), to the terminal or into FILE |
| `sechs put FILE.bas [--as NAME]` | upload a BASIC program (default as `BOOT.BAS`, the program run at boot), then read it back and compare; `--no-verify` skips the reading back, `--run` runs it afterwards, `--all` puts it on every BASIC module on the bus, `--factory-loop` module after module |
| `sechs verify FILE.bas [--as NAME]` | does the module hold this program? |
| `sechs rm NAME` | delete a file (`DEL`) |
| `sechs backup DIR` | every file, into DIR under its own name, and `SECHS-INFO.txt`: the address, Sechs version, CAPS, INFO and the program registers |
| `sechs restore DIR` | the programs (`*.BAS`) in DIR back onto the module (asks first unless `-y`); other files are listed as skipped |

**When the console takes commands.** Only at BASIC's command line: not
while a program runs (typed text waits until it ends), and not while a
program waits at `INPUT` (the next line typed is its input). STATUS does
not always tell (Machdyne BASIC updates it while a program runs only
when it gets a CONTROL command), so before `ls`, `get`, `rm`, `backup` and
`send`, machprog waits for the boot window to end and then asks
`PRINT 1234+4321`: only an answer from the command line lets it go on.
Machdyne BASIC 1 has no immediate mode, so its command line answers
`SYNTAX ERROR` (a later BASIC with immediate mode would answer 5555; both
count). A program's own error names its line (`SYNTAX ERROR IN 30`), and
INPUT takes the line silently, so neither is taken for the command line. Otherwise it stops with "the console does not take commands" (and
`machprog sechs halt` stops a running program). A program waiting at
`INPUT` gets that line as its input (it goes on with 0) - the one thing
machprog cannot avoid, as nothing on the bus shows that a program waits.
`put`, `verify` and `restore` send CONTROL HALT first, so they stop a
running program themselves and, in the boot window, keep `BOOT.BAS` from
starting; the module stays halted afterwards (`--run`, `sechs run` or a
power cycle starts it again).

**How a command's end is found.** BASIC prints nothing that marks the
end of an answer. machprog waits for the echo of the command (no echo:
the console is not taking commands), then for the console to be quiet,
then types a line of spaces: BASIC echoes it only after the command
before it has finished, and an empty line leaves OK bit 4 alone. So a
slow `SAVE` that prints nothing is waited for, and OK bit 4 is read only
when it is the command's verdict.

**What `put` does.** A program goes onto a module the way a person would
type it:

1. It checks the source first: every line that is not blank must start
   with a line number, be printable ASCII and fit the module's console
   line (126 characters). **A line without a number would run at once**
   (`RUN`, `FORMAT YES`), so such a source is refused before anything is
   typed.
2. CONTROL HALT, then the check above that the console takes commands.
3. `NEW` (which must print nothing, and leave nothing to `LIST`), then
   each line. Machdyne BASIC echoes what is typed; machprog
   waits for the echo of each line and then for a short quiet, and a line
   is accepted only if the module printed nothing else and OK bit 4 says
   it succeeded. Otherwise `put` stops there and shows the module's
   message with the source line number (`line 12: "SYNTAX ERROR"`,
   `"NO MEMORY"`).
4. `LIST`: the program as the module holds it. BASIC stores and lists a
   program in its own form (keywords in capitals, its own spacing), not as
   it was typed, so this, not the source, is what the file must hold. A
   line that BASIC lists longer than 127 characters is refused here:
   `LOAD` (at boot) reads no more, so the file would not load.
5. `SAVE NAME`; BASIC replaces a file only when the new one is complete.
6. `TYPE NAME`, compared with the `LIST`. A difference fails the `put`.

The program in the module's memory is replaced (as by `LOAD`), and so is
a file of the same name. `verify` does steps 1-4 and 6 without the
`SAVE`: it too replaces the program in memory, but no file.

**Data files** (logs, `*.DAT`) can be read (`get`, `backup`) but not
written: the console has no command that writes a file's text as it is,
so `restore` puts back the programs only and lists the rest.

**Timing.** A command is complete when the console has been quiet for a
while after it (300 ms; after a program line 80 ms; after `SAVE` and
`DEL` 600 ms), as `sechsctl` does. On the Schnecke's 10 kHz bus, a
50-line program should take about ten seconds to put and read back (an
estimate; bench test S8 measures it).

## 4.1 The factory loop

```
$ machprog sechs put blink.bas --factory-loop
factory loop: blink.bas as BOOT.BAS into each module at 0x0C; insert a module (Ctrl-C to stop)
#1 PASS: 24 lines, read back (6.1 s)
remove the module
```

For each module that appears at the address (`-a`, default 0x0C; present
in two polls in a row, three a second): `put`, PASS or FAIL on the
terminal and on the LED (steady: pass; fast blink: fail), then wait until
it is gone. Ctrl-C prints the totals; `--json` prints one object per
module. Every module gets the same program; a module that fails keeps
whatever it had before, or the program partly typed into its memory (no
file is saved unless the whole program was accepted).

## 4.2 For other hosts: core/sechs

The file handling is `core/sechs` (`sfiles.c`: portable C99, freestanding,
like `sechsm`), on the Sechs master `sechsm` and the bus interface
`bus/mp_i2c.h` (one I2C transaction, an optional scan, a millisecond clock,
a short pause). machprog implements the bus over a programmer
(`host/sechsi2c.c`); Linux i2c-dev, Werkzeug or Zeitlos implement the
same four functions. `sf_command` (type a line, wait for its echo and the
quiet, return the answer without the echo and the OK bit) is the
building block; `sf_dir`, `sf_get`, `sf_put`, `sf_verify`, `sf_del` are
built on it. `sechsm`'s `sm_type` waits for room in the console for ever;
core/sechs types with a time limit, since a module whose program starts
while text is typed never makes room, and its `sf_drain` reads a bounded
amount, where `sm_drain` reads for as long as a program prints (both to
move into sechsm).

## 5. What `sechs check` does

After flashing, the Wolfskralle can ask the module itself whether BASIC
starts and runs: flash verification proves the bytes are right; this
proves the firmware works. `ch32 flash --check` runs it after writing;
`sechs check [IMAGE]` on its own. The Schnecke cannot switch the
module's power, so there `sechs check` checks the running module (as
with `--no-restart`) and says so.

1. **Restarts the module**: target power off for 300 ms and on again, so it
   starts exactly as after being plugged in (`--no-restart` to skip). A
   power-on also keeps an LS11 out of its programming mode.
2. **Waits for it** (up to 12 s): at 0x0C, or at `-a ADDR`, or else the
   one Sechs module a bus scan finds. BASIC answers in its boot window,
   which starts about as soon as it has power; an LS11 that does start in
   programming mode answers after that mode's 10 s.
3. **Reads it once its boot window is over** (so that its status says what
   it settled on): the signature `S6`, the Sechs version, CAPS, STATUS,
   OK, FAULT and INFO.
4. **Checks**, in this order:
   - INFO says `fw=Machdyne BASIC...`;
   - its `mod=` is the module the image was built for (LS10A or LS11A),
     when an image is given;
   - its whole INFO text appears in the image, when an image is given: the
     module runs firmware that identifies itself exactly as this image
     does (INFO carries no version, so two BASIC builds for the same
     module are not told apart);
   - no fault (STATUS bit 5, FAULT), not degraded, alive (OK bits 0-2);
   - **the console answers**: if the module has an I2C console and no
     program is running, it types `PRINT 1234+4321` and expects the
     command line's answer: `SYNTAX ERROR` from Machdyne BASIC 1 (no
     immediate mode), or `5555` from a BASIC with immediate mode. This
     runs BASIC's interpreter, not just its Sechs code. If a program is running (a `BOOT.BAS` on the module's storage
     starts after the boot window), the console test is skipped rather
     than interrupt it (`--no-console` skips it always).

`flash --check` runs the same after a successful flash, with the image
just written. `-v` shows each step.

| Result | Meaning |
|---|---|
| Machdyne BASIC is installed and runs | everything above passed |
| no Sechs module answered | no BASIC (or another firmware without Sechs), the module did not start, or it is not seated |
| not Machdyne BASIC | a Sechs module with another firmware |
| for another module | BASIC for LS11A on an LS10A or the other way round (only with `--force`) |
| its identity is not the image's | it runs some other BASIC build |
| reports a fault or is degraded | for example a storage check that failed |
| the console did not answer ... with 5555 | the interpreter does not work |
| the Sechs bus fails | a line stays low, or the clock is held too long |

## 6. How the programmers drive the bus

`fw/common/i2cm.c` is a bit-banged I2C master: about 35-40 kHz on the
Wolfskralle, about 10 kHz on the Schnecke (its internal pull-ups; the
Schnecke's SPI pin 4 is held low meanwhile, so an MMOD in the socket
sees chip selects but no clock: docs/boards/schnecke.md). The
specification asks modules for 100 kHz; slower is always allowed, and
`machprog expert i2c speed` changes it for measurements.
PC5 and PC6 are open drain: a line is pulled low, or released to its
pull-up; between transactions both pins are floating inputs, and the bus
is used only with target power on (the pull-ups are on target power, as
the specification requires of a carrier).

- **Clock stretching** is honoured, up to 50 ms.
- **The USB interrupt** may pause the master at any point; I2C has no
  lowest clock rate, so that only makes a transfer slower.
- **A module left halfway through a read** holds SDA low; before each
  transaction the master clocks up to nine times until SDA is free, then
  sends a stop. A line that stays low anyway is reported as a stuck bus.
- **SWIO is switched off** for every Sechs transaction: on an LS11, pin 1
  is also the chip's SWIO (Zwölf pins 1 and 10 are the same signal there),
  and the module must be running to answer. A debug session ends with it.

Firmware and `fw/common/i2ccmds.c` add the commands I2C (one
transaction: write, then read with a repeated start), I2C_SCAN (which
addresses acknowledge) and I2C_CONFIG (the clock) (docs/protocol.md). Everything Sechs
itself means (registers, INFO, the console) is in `host/sxcheck.c`.

## 7. Tests

`make -C host test` runs `host/test/sechs_test`: machprog's check, the USB
client, the Wolfskralle's protocol, its I2C commands and bit-banged master,
and a simulated Sechs module that follows the two open-drain lines: it
detects start, repeated start and stop, acknowledges its address and
bytes, stretches the clock at random, and has the core registers, INFO
(a port register), the program registers and an I2C console that runs
`PRINT a+b`, after the behaviour of machdyne/sechs's module core and BASIC's LS1x
module code. It checks:

- 2000 register reads of every length, with random clock stretching;
  INFO; address-only probes, answered and not;
- a module left halfway through a read, holding SDA low: recovered;
- a clock held too long, and a shorted SDA: reported, not hung;
- the check: a good module (cold start, read after the boot window,
  console answering 5555); with the right image, the wrong module, another
  image; not BASIC; a fault; a program running (console not touched); a
  wrong console answer; a module at another address; no module (gives up
  after 12 s); a module that answers only after 10 s (an LS11 in
  programming mode); no target power; a shorted line.

The tests were checked by breaking the code on purpose: no wait for a
stretched clock, no recovery clocks, no firmware check, and typing at a
running program all make them fail.

`host/test/sechsfile_test` runs core/sechs, the Sechs master from
machdyne/sechs and the `machprog sechs` commands against a simulated
module: machdyne/sechs's real module core (`module/sechs.c`: the
registers, the console buffers, the byte loaded ahead and never sent) in
a thread of its own, as beside a module's I2C interrupt, with a stand-in
for BASIC's console that behaves as BASIC does (echo, CR as CR LF, errors
on a line of their own, OK bit 4, LIST in its own form, SAVE, TYPE, DIR,
DEL, LOAD, NO MEMORY). It checks: a program put, stored as listed and
read back; DIR, TYPE, DEL; names; a source with an immediate line or an
overlong line (refused, nothing typed); a line the module refuses (its
line number and message); a module that stores something else (found by
the read-back); a running program (halted first, or refused); a program
longer than the console's buffers in both directions; out of memory;
`verify` (holds it, does not, nothing saved); a program running with
STATUS stale and printing without end (the console found busy within the
time limit; `put` halts it); a program waiting at `INPUT` (found, nothing
saved); a line listed longer than `LOAD` reads (refused); a slow, silent
`SAVE` (waited for) and one that fails late (seen without the
read-back); a missing module; and the
commands: `scan`, `info`, `put` (`--as`, `--all`, `--json`), `ls`, `get`
(`-o`; refused while a program runs, then after `halt`), `verify`, `rm`,
`reg`, `run`, `halt`, CAPS refusals, `addr` (moved
and back), `send` (output shown, the last line's verdict), `backup` (with
a data file and the registers) and `restore` onto a new module (programs
back, the data file listed as skipped; not without `-y`), and the factory
loop with modules going in and out.

## 8. Not yet

- **Shared addresses** (a batch of modules at one address, as on a gang
  programmer; Sechs 11.3): `put` reads CIN and the echo, which modules
  sharing an address cannot answer one by one. A paced `put` for them is
  planned.
- **The UART console** on pins C/D (`sechs uart`): the Schnecke's stretch
  goal (docs/roadmap.md); the I2C console does the same job.
- **Writing a module's firmware through pin A** (`sechs update`: PROGRAM,
  then SWIO on pin A): phase 4.
- **Broadcasts** (CAPS bit 5): no module implements them yet.

## 9. Known issues (Machdyne BASIC, left as they are)

Two things in BASIC make its console harder to drive from a master. They
are not changed (decided 2026-10-13); machprog works around them:

| Issue | Effect | Workaround |
|---|---|---|
| STATUS is updated while a program runs only when a CONTROL command arrives | STATUS may say "not running" while `BOOT.BAS` runs | every console command first asks `PRINT 1234+4321` and goes on only on the command line's answer (BASIC 1: `SYNTAX ERROR`); `put`, `verify`, `restore` send HALT first and wait for the halted bit |
| HALT and a break do not end an `INPUT` wait, and nothing shows it | the next line typed is the program's input | the probe line is that input (the program goes on once with 0); then machprog stops with "the console does not take commands" and saves nothing. Stop such a program by power-cycling the module, or answer it at `sechs console` |

Should BASIC change later (STATUS kept up to date while running; HALT
ending `INPUT`, or a STATUS bit for it), the workarounds can stay: they
cost one probe per command.
