# Schnecke: hardware as the firmware sees it

The Schnecke is a small USB-C programmer with a 6-pin socket for one MMOD
or Sechs module: a "slow" programmer for both. This describes the
production board **mmd** (`mmd.kicad_sch`, `mmd.kicad_pcb`; its title
block still says V1, 2025-01-03). The firmware's `board.h` must match it.

**mmd against the earlier mmc** (a USB-A stick, the board the early docs
were written from): the MCU's pins, the socket and every net the
firmware uses are the same, pad for pad (compared net by net in both PCB
files), so **one firmware runs on both**. What changed:

| | mmc | mmd |
|---|---|---|
| USB | USB-A plug (J1) | USB-C receptacle (J3, HRO TYPE-C-31-M-12), CC1/CC2 to GND through 5K1 (R4, R6): a USB-C host gives it 5 V |
| LDO (U2) | NCP115 | ME6211C33M5G-N (same pinout) |
| USB series resistors R2/R3 | 22R on the PCB (33R in the schematic) | 33R in both |
| LED D1 | LED | white LED (LEDW) |
| J2 (the Schnecke's SWIO) | net SWDIO | net SWIO (renamed only), moved |
| board | 28 x 16 mm, no holes | 25 x 25 mm, two M2.5 holes (H1, H2, pads on GND) |

## MCU (U1, CH32V003F4U6, QFN-20)

| Pad | Pin | Net | Use |
|---|---|---|---|
| 1 | PD7/NRST | RESET | button SW3 to GND (a GPIO: needs NRST off, below) |
| 7 | PC0 | SS | socket pin 1: MMOD SS, Sechs A (SCL); SWIO for an LS11 (phase 4) |
| 12 | PC5 | SCK | socket pin 4: MMOD SCK (SPI1 SCK, default mapping), Sechs D |
| 13 | PC6 | MOSI | socket pin 2: MMOD MOSI (SPI1 MOSI), Sechs B (SDA) |
| 14 | PC7 | MISO | socket pin 3: MMOD MISO (SPI1 MISO), Sechs C |
| 15 | PD1 | SWIO | the Schnecke's own SWIO, on J2 pin 1 (J2 pin 2: GND) |
| 16 | PD2 | LED | D1 through R1 1K5, high = on |
| 17 | PD3 | USB_DP | rv003usb D+ (through R3) |
| 18 | PD4 | USB_DN | rv003usb D- (through R2) |
| 19 | PD5 | USB_DN_PU | 1K5 (R5) pull-up on D- (low speed) |

Unused: PA1, PA2, PC1, PC2, PC3, PC4, PD0, PD6.

USB: rv003usb's default pins (port D, D+ 3, D- 4, pull-up 5), the same as
the Wolfskralle, on a USB-C receptacle (both orientations: D+ and D- of
both rows are joined). Power: VBUS through the ME6211 LDO (U2) to 3V3,
which also feeds socket pin 6 directly: the module's power cannot be
switched.

## The socket (MMOD1, 6-pin, angled)

| Pin | MMOD | Sechs | MCU |
|---|---|---|---|
| 1 | SS | A: I2C SCL (module is slave) | PC0 |
| 2 | MOSI | B: I2C SDA | PC6 |
| 3 | MISO | C: module receives (UART RX) | PC7 |
| 4 | SCK | D: module transmits (UART TX) | PC5 |
| 5 | GND | GND | |
| 6 | 3V3 | 3V3 | always on |

There are **no pull-ups or series resistors** on the socket.

## What the hardware allows, and how the firmware uses it

**MMOD (SPI).** PC5/PC6/PC7 are SPI1's default pins, so SPI runs in
hardware (48 MHz / 2 to / 256: 24 MHz down to 188 kHz); SS on PC0 is a
GPIO. The firmware has the primitives (`SPI_CONFIG`, `SPI_XFER`;
`machprog expert spi`) and the MMOD engine (`SPI_LOAD`, `SPI_OP`,
`SPI_CRC`: docs/protocol.md section 8). The bottleneck is low-speed USB,
not SPI, which is why the engine runs next to the socket: write enable,
page program or erase and busy polling in one command, and CRC-32s of
the memory (docs/mmod.md).
MMOD-D (two devices: SS low selects device 0, SS high device 1, through
an inverter on the module) leaves one device always selected, so the
firmware never clocks SCK outside a transaction, rests SS high, and
starts and ends every transaction with a real SS edge (`spicmds.c`,
`bus/mp_spi.h`). SPI and the Sechs bus share the pins: each command takes
them from the other.

**Sechs (I2C).** Sechs puts SCL on pin 1 (PC0), which has no hardware I2C
function, so the bus is bit-banged (`i2cm.c`, as on the Wolfskralle). With
no external pull-ups, a released line uses the MCU's internal pull-up
(tens of kilohms): rising edges are slow, so the clock is about 10 kHz,
as the Sechs specification asks of carriers with weak pull-ups.
`machprog expert i2c speed` changes the clock until the Schnecke
restarts, for measuring how fast a bus really runs. The
silkscreen's "SCK/SCL" and "SI/SDA" on pins 4 and 2 are the hardware I2C
remap (PC5/PC6), which suits a generic I2C device but not Sechs.

An MMOD in the socket sees the Sechs traffic too: pin 1 is its SS, so
I2C selects it. During I2C the firmware therefore holds pin 4 (its SCK,
Sechs D) low with the internal pull-down: the memory sees chip-select
edges but no clock, which no SPI memory acts on. A Sechs module only sees
a weak pull on D, which the Sechs specification allows (carriers should
pull lines they receive).

A later board could add 2.2-4.7K pull-ups on pins 1 and 2: harmless for
an MMOD (SS has its own pull-up on the module; MOSI is driven) and good
for 100 kHz.

**UART on Sechs C/D.** The silkscreen's "SS/TX" (PC0) and "SWD/RX" (PD1)
cannot work as one hardware UART: TX on PC0 needs USART1 remap 3 (RX on
PC1, not connected) and RX on PD1 needs remap 1 (TX on PD0, not
connected), and the remaps are exclusive. PD1 is also inside the
enclosure. The Sechs UART console is on C/D (PC7, PC5) anyway; there
the plan is TX generated by a timer and DMA (jitter-free, whatever USB
does) and RX by timestamping edges with TIM2 (PC5 is TIM2 CH1 with
partial remap 1; CH2 captures the other edge of the same input). It is a
stretch goal, kept only if it loses nothing at 115200 (docs/roadmap.md).

**SWIO for an LS11 (phase 4).** An LS11 in programming mode has SWIO on
pin A, which is PC0 alone: the Wolfskralle uses two pins (an output and a
capture input joined through resistors). PC0 is TIM2 CH3 in TIM2's
default mapping: CH3 makes the pulses (PWM, open drain) and CH4, set to
capture TI3 (CC4S = TI3), timestamps the edges on the same pin, with the
Wolfskralle's DMA channels (2 for the update, 7 for CH4). The risks, to
measure in phase 4: the capture seeing the pin while CH3 drives it (the
fallback is TIM1 CH3 on PC0, with TIM1's remap), and the missing pull-up
(writes push-pull, mode 1; the read threshold tuned with
`expert swio scan`). The Schnecke cannot power-cycle a module, so it
reaches an LS11 only through the PROGRAM command or a blank chip.

**The button (PD7).** PD7 is also the chip's NRST. As a reset button it
would only restart the Schnecke; as a GPIO it can select the USB
bootloader at power-up, which is the way back when a firmware update
fails once the enclosure is closed (docs/bootloader.md). The firmware
reads it as a GPIO with the internal pull-up; that needs NRST off in the
option bytes (`make -C fw/ch32v003/bootloader optionbytes`). To confirm
on the first board.

**J2 (DBG).** PD1 (the Schnecke's own SWIO) and GND, for the first flash
with a WCH-LinkE (docs/firmware.md). Inside the enclosure, and left
unpopulated: a pin socket there is taller than the case allows (hold a
header in the holes for the first flash; enclosure/schnecke/README.md).

## Firmware build

```
$ make -C fw/ch32v003 BOARD=schnecke
```

`board.h` (`BOARD_SCHNECKE`): LED PD2, button PD7, Sechs SCL PC0 and SDA
PC6 with internal pull-ups at about 10 kHz, SPI on SS PC0, SCK PC5, MOSI
PC6, MISO PC7; no target power switch, no target reset, no SWIO yet.
Capabilities reported: I2C, SPI and BUTTON. The bootloader:
`make -C fw/ch32v003/bootloader BOARD=schnecke` (docs/bootloader.md).
