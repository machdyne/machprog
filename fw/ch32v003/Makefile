# machprog firmware for the CH32V003 programmers (docs/firmware.md)
#
#   make deps                     clone ch32fun and rv003usb at the pinned versions
#   make                          machprog-wolfskralle.bin (Wolfskralle v0)
#   make BOARD=schnecke           machprog-schnecke.bin
#   make BOARD=wolfskralle-v1     machprog-wolfskralle-v1.bin
#   make all-boards               every board (CI)
#   make flash                    program it with a WCH-LinkE (minichlink) through J2
#   make DEBUG=1                  printf over the board's own SWIO (J2) to a WCH-LinkE

BOARD ?= wolfskralle

TARGET:=machprog-$(BOARD)
TARGET_MCU:=CH32V003

all : $(TARGET).bin

CH32FUN_COMMIT:=6b247c7c10f1a96c1f0117edc47a695e9b0ab538
RV003USB_COMMIT:=5524a833c656a6007fca9f6c947fd49ddcc16eb6

CH32FUN:=ch32fun/ch32fun
RV003USB:=rv003usb

# what each board builds from (board.h has its pins and HAVE_* switches)
# fw/common: the parts every programmer's firmware shares (docs/firmware.md)
COMMON:=../common

# the portable firmware moved to fw/common (2026-12); copies left here would
# be found first by #include "..."
MOVED := mpdev.c mpdev.h spicmds.c spicmds.h i2cm.c i2cm.h i2ccmds.c i2ccmds.h ch32dbg.c \
	ch32dbg.h dbgcmds.c dbgcmds.h swio.h swio_bits.h
ifneq ($(wildcard $(MOVED)),)
$(error these moved to fw/common: git rm $(addprefix fw/ch32v003/,$(wildcard $(MOVED))))
endif
COMMON_SRC := $(COMMON)/mpdev.c $(COMMON)/i2cm.c $(COMMON)/i2ccmds.c
SWIO_SRC   := swio.c $(COMMON)/swio_link.c $(COMMON)/ch32dbg.c $(COMMON)/dbgcmds.c

ifeq ($(BOARD),wolfskralle)
EXTRA_CFLAGS += -DBOARD_WOLFSKRALLE_V0
BOARD_SRC := $(COMMON_SRC) $(SWIO_SRC)
else ifeq ($(BOARD),wolfskralle-v1)
EXTRA_CFLAGS += -DBOARD_WOLFSKRALLE_V1
BOARD_SRC := $(COMMON_SRC) $(SWIO_SRC)
else ifeq ($(BOARD),schnecke)
EXTRA_CFLAGS += -DBOARD_SCHNECKE
BOARD_SRC := $(COMMON_SRC) $(COMMON)/spicmds.c
else
$(error unknown BOARD=$(BOARD): wolfskralle, wolfskralle-v1 or schnecke)
endif

ifeq ($(DEBUG),1)
EXTRA_CFLAGS += -DMP_DEBUG
endif

EXTRA_CFLAGS += -I. -I$(COMMON) -I../../proto -I$(RV003USB)/rv003usb -I$(RV003USB)/lib
ADDITIONAL_C_FILES += $(BOARD_SRC) $(RV003USB)/rv003usb/rv003usb.S $(RV003USB)/rv003usb/rv003usb.c

# ch32fun names its sources after TARGET: main.c is copied to it
$(TARGET).c : main.c
	cp main.c $@

ifneq ($(wildcard $(CH32FUN)/ch32fun.mk),)
include $(CH32FUN)/ch32fun.mk
else
$(TARGET).bin $(TARGET).elf build flash :
	@echo "ch32fun is missing: run 'make deps' first"; false
endif

all-boards :
	$(MAKE) BOARD=wolfskralle
	$(MAKE) BOARD=schnecke

deps :
	@if [ ! -d ch32fun/.git ]; then \
		rm -rf ch32fun; git init -q ch32fun; \
		git -C ch32fun fetch -q --depth 1 https://github.com/cnlohr/ch32fun $(CH32FUN_COMMIT); \
		git -C ch32fun checkout -q FETCH_HEAD; fi
	@if [ ! -d rv003usb/.git ]; then \
		rm -rf rv003usb; git init -q rv003usb; \
		git -C rv003usb fetch -q --depth 1 https://github.com/cnlohr/rv003usb $(RV003USB_COMMIT); \
		git -C rv003usb checkout -q FETCH_HEAD; fi
	@echo "ch32fun  $$(git -C ch32fun rev-parse --short HEAD)"
	@echo "rv003usb $$(git -C rv003usb rev-parse --short HEAD)"

flash : cv_flash
clean : cv_clean
	rm -f machprog-*.c machprog-*.bin machprog-*.elf machprog-*.hex machprog-*.lst machprog-*.map

.PHONY : all all-boards deps flash clean
