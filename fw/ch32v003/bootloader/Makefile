# The USB bootloader (rv003usb's, configured per board), for the boot area
# of the CH32V003. See docs/bootloader.md.
#
#   make BOARD=schnecke             build-schnecke/bootloader.bin
#   make BOARD=schnecke flash       write it with a WCH-LinkE on J2
#   make optionbytes                boot from the bootloader; PD7 a GPIO (NRST off)
#
# Needs ../ch32fun and ../rv003usb (make -C .. deps).

BOARD ?= schnecke
UP    := ../rv003usb/bootloader
B     := build-$(BOARD)
MINICHLINK := ../ch32fun/minichlink/minichlink

ifeq ($(BOARD),schnecke)
CONFIG := config-schnecke.sed
else
$(error no bootloader configuration for BOARD=$(BOARD) (docs/bootloader.md))
endif

all : $(B)/bootloader.bin

# the upstream source, configured; every line of the configuration must
# have matched, or the build stops
$(B)/bootloader.c : $(UP)/bootloader.c $(CONFIG)
	mkdir -p $(B)
	sed -f $(CONFIG) $< > $@
	@n=$$(grep -c '^s|' $(CONFIG)); d=$$(diff $< $@ | grep -c '^>'); \
	if [ "$$n" != "$$d" ]; then echo "$(CONFIG): $$d of $$n settings applied: rv003usb changed?"; rm -f $@; exit 1; fi
	cp $(UP)/usb_config.h $(UP)/funconfig.h $(UP)/ch32v003fun-usb-bootloader.ld $(B)/

$(B)/bootloader.bin : $(B)/bootloader.c build.mk
	$(MAKE) -C $(B) -f ../build.mk bootloader.bin
	@size=$$(stat -c %s $@); echo "bootloader: $$size of 1920 bytes"; \
	if [ $$size -gt 1920 ]; then echo "too large for the boot area"; exit 1; fi

$(MINICHLINK) :
	$(MAKE) -C ../ch32fun/minichlink

flash : $(B)/bootloader.bin $(MINICHLINK)
	$(MINICHLINK) -a -w $(B)/bootloader.bin bootloader -B

# a55aff00: boot from the bootloader area, NRST off (PD7 is the button)
optionbytes : $(MINICHLINK)
	$(MINICHLINK) -w +a55aff00 option

clean :
	rm -rf build-*

.PHONY : all flash optionbytes clean
