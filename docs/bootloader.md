# The USB bootloader: updating a programmer's own firmware

**Status: phase 1, Schnecke. The bootloader builds (1,920 of 1,920 bytes
of the boot area) and `machprog bootloader` / `update` are written; none
of it is tested on hardware yet (docs/boards/schnecke-hwtest.md).**

Once the Schnecke is in its enclosure, its debug header J2 cannot be
reached, so its firmware has to be updated over USB. The CH32V003 has a
separate 1,920-byte boot area for that: it holds rv003usb's USB
bootloader (cnlohr/rv003usb, `bootloader/`), which enumerates as a HID
device (1209:B003) that minichlink (ch32fun) can write firmware through.

## How the Schnecke's bootloader is configured

`fw/ch32v003/bootloader/config-schnecke.sed` sets rv003usb's options (the
build stops if any of them no longer applies to a newer rv003usb):

| Option | Value | |
|---|---|---|
| `BOOTLOADER_BTN_PORT`, `_PIN` | D, 7 | the button |
| `BOOTLOADER_BTN_TRIG_LEVEL` | 0 | pressed = low (to GND) |
| `BOOTLOADER_BTN_PULL` | 1 | internal pull-up |
| `BOOTLOADER_TIMEOUT_PWR` | 0 | no timeout: the firmware starts at once... |
| `DISABLE_BOOTLOAD` | on | ...unless the bootloader was asked for |
| `SOFT_REBOOT_TO_BOOTLOADER` | on | the firmware can restart into it |

So at power-up the bootloader starts the firmware immediately, unless:

- **the button is held while the Schnecke is plugged in**: it stays in
  the bootloader (until unplugged); this works whatever state the
  firmware is in;
- **the firmware restarted into it** (`machprog bootloader`, which sends
  rv003usb's reboot report 0xFD; `machprog update` does this first).

The button is PD7, which is also the chip's NRST: the option bytes must
turn NRST off (below), or the button resets the chip instead.

## Installing it (once per board, with a WCH-LinkE on J2)

```
$ make -C fw/ch32v003 deps                              # ch32fun, rv003usb
$ make -C fw/ch32v003/bootloader optionbytes            # boot from the bootloader; PD7 a GPIO
$ make -C fw/ch32v003/bootloader BOARD=schnecke flash   # the bootloader, into the boot area
$ make -C fw/ch32v003 BOARD=schnecke flash              # the firmware
```

The option bytes are `a55aff00`: no read protection, start from the
boot area, NRST off, the watchdog under software control. These steps
are the "factory" step for each of the 30 Schneckes; afterwards J2 is not
needed again.

## Updating

```
$ machprog update fw/ch32v003/machprog-schnecke.bin
restarting the Schnecke into its bootloader
writing fw/ch32v003/machprog-schnecke.bin (6880 bytes) with minichlink
updated: Machdyne Schnecke, serial 0123456789ABCDEF
```

`machprog update`:

1. checks the image: at most 16 KB, and built for this board (the board's
   name is in its USB strings); `--force` skips the board check;
2. restarts the programmer into the bootloader and waits for 1209:B003;
3. runs `minichlink -C b003boot -w IMAGE flash -b` (minichlink from your
   `PATH`, or the one named by `MINICHLINK`, for example
   `fw/ch32v003/ch32fun/minichlink/minichlink`);
4. waits for the programmer to come back.

If the firmware is broken or the update stopped halfway: hold the button,
plug the Schnecke in, and run `machprog update IMAGE` again; with only
the bootloader attached, machprog cannot ask the board which it is, so it
needs `--force`.

`machprog bootloader` only restarts into the bootloader (for running
minichlink yourself).

## Wolfskralle

The Wolfskralle has no button and keeps its J2 reachable, so it is
flashed with a WCH-LinkE as before. A bootloader configuration for it
(entered only from the firmware) can follow if wanted.

## Things to confirm on the first board

- With NRST off, PD7 reads the button in both the bootloader and the
  firmware (`machprog info` shows it).
- rv003usb's soft reboot leaves exactly the software-reset flag set
  (`RCC->RSTSCKR == 0x10000000`), which is what the bootloader checks
  to stay; the firmware enables the LSI and a watchdog, which a system
  reset should clear.
