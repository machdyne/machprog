# JTAG

**Status (2026-12): the base is built: `bus/mp_jtag.h`, `core/jtag`
(the TAP, scans, chain detection, known parts, an SVF player), the
protocol's JTAG commands (docs/protocol.md section 9), the Werkzeug's
firmware side, and `machprog jtag scan`, `svf`, `reset`, `off`. Tested
against simulated chains and in the emulator (docs/boards/werkzeug.md),
and with a real ecppack SVF; not yet on hardware. The FPGA flows
(`machprog fpga`), PIO and the other hosts are still proposals (marked
below); the phases are in docs/roadmap.md.**

JTAG gets the same treatment as MMOD, Sechs and CH32: a portable core,
a small bus interface, and the shifting done next to the pins.

## 1. What it is for

| Target | What machprog does with it |
|---|---|
| FPGAs on Machdyne boards | load a bitstream into SRAM (try it now); write the configuration flash through the FPGA (keep it). Zeitlos's board files show the families: Lattice ECP5, Cologne Chip GateMate, Xilinx 7-series |
| Anything with a JTAG port | scan the chain (IDCODEs), play an SVF file (what most vendor tools can export), boundary scan |
| MMODs behind an FPGA | read and write a memory module that sits on an FPGA's pins, through a small bridge in the FPGA (the "bridge gateware" item the roadmap already has) |

iCE40 has no JTAG; it is configured over SPI, which machprog reaches
through the SPI bus it already has (ldprog's path, phase 8).

## 2. The pieces

```
  machprog jtag (fpga: planned)   machctl jtag (planned)   Werkzeug console (planned)
                \                     |                       /
  core/jtag      TAP state machine, scans, chain scan, known parts, SVF player
                 (planned: the FPGA families' own flows)
                                      |
  bus/mp_jtag.h  shift(tms, tdi, tdo, n, last-tms), clock(n), the clock speed
                                      |
  hosts          Werkzeug over USB (host/jtagbus.c -> fw/common/jtagcmds.c)
                 planned: PIO, Schnecke (socket), Zeitlos (GPIO), Linux gpiochip
```

- **`bus/mp_jtag.h`**: two primitives and a number. `shift` clocks n bits
  with TMS and TDI from vectors (or TMS 0 and TDI constant), TMS forced
  to 1 on the last bit if asked (to leave a shift state), TDO captured if
  wanted; `clock` holds TMS and TDI for n cycles (optional: the core
  shifts instead); `khz`, the clock in use, for RUNTEST's times. Vectors
  are LSB first. Over USB they are JTAG_SHIFT and JTAG_CLOCK (protocol
  version 8, docs/protocol.md section 9): `host/jtagbus.c` splits long
  shifts into requests of 936 bits (464 with TMS and TDI). When the IO
  engine comes (version 9, docs/machctl.md), the same primitives can ride
  in its batches.
- **`core/jtag`** (portable C99, freestanding: no allocation, no stdio;
  `jtag.c`, `svf.c`): the TAP state machine (the shortest TMS path
  between any two states), resets, IR and DR scans ending in any stable
  state, chain detection, a table of known parts, and the SVF player. It
  keeps the bitstream on the host and streams it, so the programmer needs
  no memory for it. (Planned: one file per FPGA family for the flows that
  are not SVF: ECP5 SRAM and flash, GateMate, 7-series.)

### Chain detection

After a reset every device holds IDCODE (32 bits, bit 0 set) or BYPASS (a
single 0) in its data register. `jtag_chain` shifts ones in and reads
until 32 ones in a row come out: each 1 starts an IDCODE, each 0 is a
device without one. Then the IR length in total: every IR filled with
ones, then a single 0 shifted in, which comes out after exactly that many
bits (and leaves every device in BYPASS). Each device's IR length comes
from the table of known parts, and the one device left over gets the rest.
TDO stuck high reads as an empty chain, stuck low as endless BYPASS: both
are reported as "no JTAG chain". The devices are listed nearest TDO first,
the order OpenOCD declares them in.

Known parts (by IDCODE; the Xilinx revision nibble ignored): Lattice ECP5
(LFE5U-12F/25F/45F/85F, LFE5UM-25F/45F/85F, LFE5UM5G-25F/45F/85F, IR 8),
Xilinx Artix-7 (XC7A35T/50T/100T/200T, IR 6). The vendor comes from the
IDCODE's JEDEC bits (Lattice, Xilinx, Altera, Gowin, ARM, ...).

### The SVF player

`core/jtag/svf.c` plays what FPGA tools write (ecppack `--svf`, Diamond,
Vivado through openFPGALoader): SIR, SDR, HIR, HDR, TIR, TDR with TDI,
TDO, MASK and SMASK and the SVF rules for what carries over (TDI and MASK
from the previous scan of the same length, TDO never; a new length starts
MASK at all ones), ENDIR, ENDDR, STATE, RUNTEST (a count of TCK or SCK, a
time, both, MAXIMUM, a run state and ENDSTATE; a time becomes cycles at
the clock the port actually runs), FREQUENCY, TRST (ignored: no TRST
pin), comments with `!` and `//`, values over several lines. PIO and
PIOMAP are refused. It stops at the first TDO mismatch with the line, the
bit, and what was read and expected. The header (HDR, HIR) is shifted
first, so it lands in the devices nearest TDO.

Checked with a real file: ecppack's SVF of a yosys/nextpnr blinky for an
LFE5U-25F (1.2 MB, 618 statements) played into a simulated ECP5, all four
TDO checks passed and the burst carried exactly the `.bit` file's
4,658,952 bits. `host/test/jtag_test.c` keeps ecppack's layout as a
fixture.

## 3. Hosts

| Host | Pins | Speed |
|---|---|---|
| Werkzeug | GPIO header pins 1-4: TCK, TDI, TDO, TMS (as Machdyne's DirtyJTAG, `BOARD_WERKZEUG`) | **now:** bit-banged, 10 kHz to about 2.3 MHz, over HID (936 bits a request); planned: PIO up to tens of MHz, and the bulk transport, about 1 MB/s |
| Schnecke | the socket: SCK = TCK, SS = TMS, MOSI = TDI, MISO = TDO (with an adapter cable) | low-speed HID, about 15 KB/s: an FPGA bitstream of a few hundred KB takes tens of seconds; fine for chain scans, small parts and recovery |
| Zeitlos | its GPIO pins, or a stream engine | to measure |
| Linux gpiochip | a Raspberry Pi's header | slow, but needs no programmer |

## 4. Working with the tools people already use

Werkzeug already ships a Machdyne fork of
[dirtyJTAG](https://github.com/machdyne/pico-dirtyJtag), which
openFPGALoader and UrJTAG support. People who use those keep it:
**Werkzeug Toolbelt**, Werkzeug's boot manager (machdyne/werkzeug,
`firmware/toolbelt`), keeps DirtyJTAG and machprog's firmware side by
side, and `machprog werkzeug start dirtyJtag` (or the menu, or the BOOT
button) switches between them. So machprog's firmware needs no dirtyJTAG
mode.

Later, if wanted: a machprog cable in openFPGALoader (upstream support
for the machprog protocol, so no switching is needed), and CMSIS-DAP as
its own app under Werkzeug Toolbelt, for OpenOCD (debugging RISC-V and ARM chips over
JTAG or SWD).

## 5. Commands

| Command | |
|---|---|
| `machprog jtag scan [--json]` | the chain: each device's IDCODE, vendor, part if known, IR length; the IR length in all |
| `machprog jtag svf FILE.svf [-q]` | play an SVF file; stops at the first TDO mismatch with its line and bit; prints the time, the scans, the checks and the idle cycles |
| `machprog jtag reset` | five TMS 1 cycles, then Run-Test/Idle |
| `machprog jtag off` | release the pins |
| `--khz N` | the TCK clock (default 1000); the board picks the fastest not above it, and machprog prints it |

Planned:

| Command | |
|---|---|
| `machprog fpga load FILE.bit` | configure the FPGA's SRAM |
| `machprog fpga flash FILE.bit` | write its configuration flash, verify, keep what did not change (the MMOD writer's sector CRC diff, through the FPGA) |
| `machprog fpga mmod ...` | `mmod` commands on a memory module behind the FPGA (with the bridge gateware) |
| `machctl jtag tms BITS` / `machctl jtag shift N [TDI]` / `machctl jtag reset` | raw access, for debugging a chain |

## 6. Open questions

- Which FPGA families first: ECP5 (most Machdyne boards), then GateMate
  and 7-series?
- The bridge gateware for MMODs behind an FPGA: per board, or one design
  that every Machdyne FPGA board can load into SRAM for the purpose?
