#!/bin/sh
# machprog on the Werkzeug: the emulator test (docs/boards/werkzeug.md, Tests).
#
# Runs the firmware (its MP_SINGLE_CORE build: rp2040js runs one core) in
# rp2040js (github.com/wokwi/rp2040js) with a JTAG chain, a SPI NOR flash, a
# Sechs module and a CH32V003's SWIO on its pins (mp-emu.ts), and drives it
# with the real machprog over TCP (MACHPROG_EMU, host/mpemu.c): info, ping,
# jtag scan and svf, mmod info/write/verify/read, sechs scan, swio test, dmi,
# bootloader (the Toolbelt menu request and restart).
#
# Needs: node 18 or later, git, a C compiler, cmake and the Pico SDK 2.1.0
# (PICO_SDK_PATH).
#
#   fw/rp2040/test/emu/run.sh          (RP2040JS=dir: an rp2040js checkout to use)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
FW=$(cd "$HERE/../.." && pwd)
ROOT=$(cd "$FW/../.." && pwd)
BUILD=${MP_EMU_BUILD:-$FW/build-emu}
RP=${RP2040JS:-$HERE/rp2040js}
RP_COMMIT=a4068f7b65aafd313a9bf41c1256252f7a0df0c6     # 1.4.3

make -s -C "$ROOT/host" machprog
if [ ! -f "$BUILD/machprog-werkzeug-emu.uf2" ]; then
	cmake -S "$FW" -B "$BUILD" -DMP_SINGLE_CORE=ON >/dev/null
	make -s -C "$BUILD" -j4
fi
if [ ! -d "$RP" ]; then
	git clone -q https://github.com/wokwi/rp2040js "$RP"
	git -C "$RP" checkout -q $RP_COMMIT
fi
[ -d "$RP/node_modules" ] || (cd "$RP" && npm install --silent)
cp "$HERE"/mp-*.ts "$RP/demo/"

cd "$RP"
MP_FW="$BUILD/machprog-werkzeug-emu.uf2" MACHPROG="$ROOT/host/machprog" npx tsx demo/mp-scenario.ts
