# From the Wolfskralle repo to machprog

The Wolfskralle's firmware, host tool, protocol and documentation moved
here in phase 0. The Wolfskralle repo keeps the hardware (PCB, 3D
housing, pinout). Nothing in the firmware's behaviour on a Wolfskralle
changed except what protocol 8 adds (docs/protocol.md, section 7).

## Where things went

| Wolfskralle repo | machprog |
|---|---|
| `common/wkproto.h` | `proto/mpproto.h` |
| `firmware/wolfskralle.c` | `fw/ch32v003/main.c` |
| `firmware/wkdev.c`, `wkdev.h` | `fw/common/mpdev.c`, `mpdev.h` |
| `firmware/*` (the rest) | `fw/ch32v003/*` |
| `firmware/wolfskralle.bin` | `fw/ch32v003/machprog-wolfskralle.bin` |
| `host/wolfctl.c` | `host/machprog.c` |
| `host/wkclient.*`, `host/wkhid.*` | `host/mpclient.*`, `host/mphid.*` |
| `host/99-wolfskralle.rules` | `host/99-machprog.rules` (Wolfskralle, Schnecke and the bootloader) |
| `docs/hardware.md` | `docs/boards/wolfskralle.md` |
| `docs/hwtest.md` | `docs/boards/wolfskralle-hwtest.md` (records, with the old command names) |
| `docs/plan.md` | `docs/history/wolfskralle-plan.md` |
| `docs/wolfctl.md` | `docs/history/wolfctl.md`; now `docs/machprog.md` |
| the other docs | `docs/` |

## Renames in the code

| Before | After |
|---|---|
| `WK_*`, `wk_*` | `MP_*`, `mp_*` |
| `WK_BOARD_V0`, `WK_BOARD_V1` | `MP_BOARD_WOLFSKRALLE_V0`, `MP_BOARD_WOLFSKRALLE_V1` |
| `wkdev_*`, `wkclient`, `wkhid_*` | `mpdev_*`, `mpclient`, `mphid_*` |
| `WK_HOST_TEST`, `WK_DEBUG` | `MP_HOST_TEST`, `MP_DEBUG` |
| `make BOARD=v1` | `make BOARD=wolfskralle-v1` |
| `PIN_ZP1`, `PIN_ZP2` | `PIN_SCL`, `PIN_SDA` |

## Commands

| wolfctl | machprog |
|---|---|
| `-d /dev/hidrawN`, `-s SERIAL` | `-p /dev/hidrawN`, `-p SERIAL`, or `-p schnecke` / `-p wolfskralle` |
| `list`, `info`, `led`, `power`, `profile` | unchanged |
| `ping ... -p N` | `ping ... --cycle N` |
| `id`, `read`, `crc`, `resume`, `flash`, `verify` | `ch32 id`, `ch32 read`, ... |
| `sechs scan`, `sechs info`, `sechs check` | unchanged |
| `swio on/off`, `swio-timing`, `swio-test`, `swio-scan`, `swio-raw` | `expert swio on/off`, `expert swio timing`, `expert swio test`, `expert swio scan`, `expert swio raw` |
| `dmi` | `expert dmi` |

The expert commands are listed by `machprog --help-expert`.
