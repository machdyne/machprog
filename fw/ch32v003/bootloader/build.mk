# Builds rv003usb's bootloader in build-BOARD/ (run from there by the
# Makefile). Mirrors rv003usb/bootloader/Makefile, with our paths.
TARGET:=bootloader
CH32FUN:=../../ch32fun/ch32fun
TARGET_MCU:=CH32V003
ADDITIONAL_C_FILES+=../../rv003usb/rv003usb/rv003usb.S
SYSTEM_C:=
EXTRA_CFLAGS:=-I. -I../../rv003usb/lib -DUSE_TINY_BOOT -I../../rv003usb/rv003usb
LINKER_SCRIPT:=ch32v003fun-usb-bootloader.ld
WRITE_SECTION:=bootloader
include $(CH32FUN)/ch32fun.mk
