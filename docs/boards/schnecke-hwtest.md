# Schnecke: bench tests

Each phase's tests, and their results. Record the board, the firmware
(`machprog info`) and the date with each result.

## Phase 1: bring-up

### Factory step (with a WCH-LinkE on J2)

```
$ make -C fw/ch32v003 deps
$ make -C fw/ch32v003/bootloader optionbytes
$ make -C fw/ch32v003/bootloader BOARD=schnecke flash
$ make -C fw/ch32v003 BOARD=schnecke flash
```

| # | Test | Expected | Result |
|---|---|---|---|
| F1 | The four commands above | each succeeds; the bootloader build says 1920 of 1920 bytes | |
| F2 | Unplug the WCH-LinkE, plug the Schnecke into USB | the firmware starts at once (no bootloader delay): the LED blinks until enumerated, then stays lit | |

### USB, LED, button

| # | Test | Expected | Result |
|---|---|---|---|
| 1 | `dmesg` after plugging in | "Machdyne Schnecke", 1209:0001 | |
| 2 | `machprog list` | the Schnecke, with a 16-digit serial | |
| 3 | `machprog info` | board Schnecke, protocol 8, firmware 0.12, supply about 3300 mV, "can do: Sechs/I2C, SPI/MMOD, button", Sechs bus about 10 kHz | |
| 4 | `machprog info` with the button held | button: pressed. If the Schnecke restarts instead, NRST is still on: `make -C fw/ch32v003/bootloader optionbytes` | |
| 5 | `machprog led off`, `on`, `blink`, `auto` | the LED follows (blink: fast); in auto it flickers dark on each command | |
| 6 | `machprog ping 100000` | 0 failed; everything but sets, gets and busy 0 | |
| 7 | `machprog power status`; `machprog power on` | status: target power on; on: refused, "the Schnecke cannot do this" | |
| 8 | `machprog ch32 id` | refused: the Schnecke cannot do this (SWIO comes in phase 4) | |
| 9 | Unplug and plug in 20 times | enumerates every time; `info` "started by: power-on" | |

### The bootloader

| # | Test | Expected | Result |
|---|---|---|---|
| B1 | `machprog bootloader` | "in the bootloader: /dev/hidrawN (1209:b003)"; `dmesg` shows the rv003usb bootloader | |
| B2 | Unplug and plug in | the firmware again (`machprog info`) | |
| B3 | Hold the button while plugging in | stays in the bootloader (1209:b003) until unplugged | |
| B4 | `machprog update fw/ch32v003/machprog-schnecke.bin` (minichlink on the PATH or in `MINICHLINK`) | restarts into the bootloader, writes, "updated: Machdyne Schnecke"; `info` works | |
| B5 | `machprog update fw/ch32v003/machprog-wolfskralle.bin` | refused: the image is for the Wolfskralle | |
| B6 | In the bootloader (B3): `machprog update fw/ch32v003/machprog-schnecke.bin --force` | written; the Schnecke comes back | |
| B7 | `machprog update` 20 times in a row | every time | |

### Sechs

| # | Test | Expected | Result |
|---|---|---|---|
| S1 | A Sechs module (BASIC) in the socket: `machprog sechs scan` | the module at 0x0C, with `mod` and `fw` | |
| S2 | `machprog sechs info` | signature S6, CAPS, STATUS, INFO | |
| S3 | `machprog sechs check` | "cannot switch the module's power: checking the running module", then BASIC installed and running | |
| S4 | Module removed: `machprog sechs scan` | nothing found, no error; a module inserted while machprog is idle is then found | |
| S5 | The bus clock: `machprog expert i2c speed K` for K = 10, 20, 40, 60, 100, each followed by `sechs info` 100 times (a shell loop) | record the highest clock with no failure; with a scope, the rise time on pins 1 and 2 | |

### MMOD (SPI)

| # | Test | Expected | Result |
|---|---|---|---|
| M1 | An MMOD (NOR flash) in the socket: `machprog expert spi on --khz 6000` | "SPI on: mode 0, 6000 kHz" | |
| M2 | `machprog expert spi id` | the memory's JEDEC ID (W25Q: ef 40 xx) | |
| M3 | `machprog expert spi id --dev 1` | "nothing answers" (a plain MMOD has no device 1) | |
| M4 | `machprog expert spi xfer 03 00 00 00 -r 32` | the first 32 bytes of the memory, the same as read elsewhere | |
| M5 | `machprog expert spi bench 64` | record the bytes/s: the speed the MMOD commands (phase 2) start from | |
| M6 | `machprog expert spi off`, then `machprog sechs scan` with the MMOD in, then `spi on` and M4 again | the same bytes: the Sechs traffic left the memory alone | |
| M7 | An MMOD-D: `spi id` and `spi id --dev 1` | both devices' IDs | |
| M8 | Each MMOD type you have (NOR, SuperFlash, EEPROM, F-RAM): `spi id` | record the IDs: the detection in phase 2 is built from them | |

## Phase 2: MMOD

With a module in the socket unless the test says otherwise. Record the
module (its shop name) and what `mmod info` reports with each result.

### The programmer

| # | Test | Expected | Result |
|---|---|---|---|
| P1 | Socket empty: `machprog selftest` | PASS; the LED blinks for 2 s; pressing the button is seen | |
| P2 | Socket empty: `machprog mmod info` | "device 0: nothing answers", module: none; exit status 1 | |
| P3 | A Sechs module in the socket: `machprog mmod info`, then `machprog sechs scan` | nothing answers (or an unknown device); the module still answers on the Sechs bus | |

### Detection (every MMOD type you have)

| # | Test | Expected | Result |
|---|---|---|---|
| D0 | `machprog mmod info` and `machprog mmod info --json`, each type | class, size and layout right; "select: ok"; record the ID. To confirm: M95P32 `20 00 16`, SST26VF064B `bf 26 43`, which F-RAMs have no ID, ZD25WD20C's capacity byte | |
| D1 | NOR32+NOR32 MMOD-D | module: MMOD-D; both devices the same size; `--dev 1` | |
| D2 | NOR32+FRAM64K MMOD-D | device 1: F-RAM (Fujitsu), 8 KB, 2-byte addresses | |
| D3 | NOR32+RTC, NOR32+PSRAM64 | device 1: "an unknown second device" (or none); nothing written to it; the RTC keeps its time | |
| D4 | An F-RAM without an ID | "answers, but has no ID"; then `mmod crc -t fram --size N` works | |
| D5 | `mmod widths 0` on a module with known data at 0 | the module's own width shows it | |

### Reading, writing, verifying

| # | Test | Expected | Result |
|---|---|---|---|
| W1 | `machprog -v mmod read -o a.bin` on a 2 MB NOR | the file; "crc32 ..." equals `crc32 a.bin`; record bytes/s | |
| W2 | `machprog -v mmod write r.bin` (r.bin: 1 MB from /dev/urandom) | written, verified; record the time and the counts | |
| W3 | W2 again | "0 of 256 units changed", in a few seconds | |
| W4 | Change one byte of r.bin, write again | 1 unit changed: 1 erased | |
| W5 | `machprog mmod write small.bin 0x1234` (10000 bytes) after W2 | 2 partial sectors kept: `mmod read 0x1000 0x234` shows r.bin's bytes there | |
| W6 | Undo W4's change in the file only (the memory keeps it): `machprog mmod verify r.bin` | "differs at" that byte | |
| W7 | `machprog --no-engine -v mmod write r.bin --full` | the same result, slower: record the time against W2 (the engine's gain) | |
| W8 | The FPGA board boots a bitstream written by W2's method | it boots | |
| W9 | 32 MB NOR: `mmod write r.bin 0x1800000`, then `mmod read 0x1800000 64` | above 16 MB, right; `mmod read 0 64` unchanged | |
| W10 | Page EEPROM (M95P32): `mmod write r4k.bin 0x1F0` twice with different files | the second overwrites the first without an erase; verified | |
| W11 | F-RAM 2/4 Mbit: W2-W4 | as for NOR (no erases) | |
| W12 | SuperFlash: W2 right after plugging in | written (the global unlock ran); `mmod protect` before: locked | |

### Erase, protect, test, speed

| # | Test | Expected | Result |
|---|---|---|---|
| E1 | `machprog mmod erase 0x1000 0x1800` | asks to erase 0x1000..0x2fff; `-y` does it; blank afterwards | |
| E2 | `machprog mmod erase --all -y` on each NOR size | chip erase, blank; record the time | |
| E3 | Set protection: `expert spi on`, `expert spi xfer 06`, `expert spi xfer 01 1c`; then `mmod write r.bin` | refused: write-protected; `mmod protect off`, then written | |
| T1 | `machprog mmod test` | PASS | |
| T2 | `machprog mmod test --destructive -y` on a 2 MB NOR and an F-RAM | PASS; record the time; the module is blank afterwards | |
| T3 | `machprog mmod write r.bin --factory-loop` with 5 modules, one of them a wrong type (too small) | PASS, PASS, FAIL (does not fit), ...; LED steady/blinking; removal noticed; Ctrl-C totals | |
| T4 | `--khz` 1000, 6000, 12000, 24000: W1 and T1 each | record the highest clock that passes; it becomes the default if it is not 6000 | |
| T5 | Pull a module out in the middle of `mmod write` | machprog fails cleanly (detect or verify), the Schnecke keeps working (`machprog info`), the module is rewritten afterwards | |

## Phase 3: Sechs modules

An LS10A or LS11A with Machdyne BASIC in the socket (a Zwölf module in
a Sechs adapter), unless the test says otherwise. Record the module and
the BASIC build.

| # | Test | Expected | Result |
|---|---|---|---|
| S6 | `machprog sechs info`, `sechs ls` | the module at 0x0C; its files (or "(no files)") | |
| S7 | `machprog -v sechs put t.bas` (t.bas: 10 lines, lowercase keywords, odd spacing) | "10 lines ... read back and compared"; `sechs get BOOT.BAS` shows the program as BASIC lists it | |
| S8 | the same with a 50-line program; `time` it | passes; record the time (docs/sechs.md estimates about 10 s) | |
| S9 | t.bas with a line `20 PRINT @@` | refused: "line 2: SYNTAX ERROR"; BOOT.BAS unchanged (`sechs get`) | |
| S10 | t.bas with a line `RUN` (no number) | refused before anything is typed | |
| S11 | A BOOT.BAS that loops for ever (`10 GOTO 10`): unplug and plug in, then `sechs put t.bas` | "its running program was halted first"; written | |
| S12 | `machprog sechs put t.bas --run`, then `sechs reg 0` with t.bas setting `REG 0` | the program runs; the register shows its value | |
| S13 | `machprog sechs console`: `PRINT 2+2`, `LIST`, a `10 GOTO 10` program `RUN`, Ctrl-C, Ctrl-C | answers; the program stops at the first Ctrl-C ("BREAK"); the second leaves | |
| S14 | `machprog sechs send cmds.txt` (cmds.txt: `PRINT 1+1`, `DIR`) | the output of both; exit status 0 | |
| S15 | `machprog sechs backup b/`, `sechs rm BOOT.BAS`, `sechs restore b/ -y`, `sechs verify t.bas` | the files in b/ (and SECHS-INFO.txt); restored; verified | |
| S16 | `machprog sechs addr 0x20`, `sechs scan`, unplug and plug in, `sechs scan`, `sechs addr 0x0C` | at 0x20, still after a power cycle; back at 0x0C | |
| S17 | `machprog sechs put t.bas --factory-loop` with three modules in turn, one without BASIC | PASS, FAIL (or no module), PASS; LED steady/blinking; Ctrl-C totals | |
| S18 | An MMOD in the socket, then `machprog sechs scan`, then `machprog mmod verify` of a known image | nothing on the Sechs bus; the MMOD's contents unchanged | |

## Results

None yet.
