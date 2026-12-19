# machprog (Linux) and the host tests
#
#   make            machprog
#   make test       the protocol against a simulated device, with faults

CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=gnu99
# the Sechs master and module core, from machdyne/sechs (a submodule, or
# `make deps`)
SECHS ?= ../ext/sechs
SECHS_COMMIT = 9ea917a718dd9b2c96b330b2f1cdbd2b71d2189b

CPPFLAGS += -I. -I../proto -I../fw/common -I../bus -I../core/mmod -I../core/sechs -I../core/jtag -I../core/msp430 \
	-I$(SECHS)/master -I$(SECHS)/module

all : machprog

# host/sechs.[ch] became sxcheck.[ch] in phase 3; a stale sechs.h here would
# be found instead of machdyne/sechs's module/sechs.h
ifneq ($(wildcard sechs.h sechs.c),)
$(error host/sechs.c and host/sechs.h were renamed sxcheck.c and sxcheck.h: git rm host/sechs.c host/sechs.h)
endif

# machdyne/sechs at the pinned commit, unless ext/sechs is there already
# (as a git submodule, or from an earlier `make deps`)
deps :
	@if [ -f $(SECHS)/master/sechsm.c ]; then echo "$(SECHS): present"; else \
		rm -rf $(SECHS) && git clone -q https://github.com/machdyne/sechs $(SECHS) && \
		git -C $(SECHS) checkout -q $(SECHS_COMMIT) && echo "$(SECHS): $(SECHS_COMMIT)"; fi

$(SECHS)/master/sechsm.c $(SECHS)/master/sechsm.h $(SECHS)/module/sechs.c :
	@test -f $@ || { echo "missing $(SECHS): git submodule update --init, or make -C host deps"; false; }

SRC = machprog.c mpclient.c mphid.c mpemu.c swiocmd.c dbgcmd.c chip.c flash.c sxcheck.c sechscmd.c \
	bootcmd.c spicmd.c mmodbus.c mmodcmd.c selftest.c ../core/mmod/mmod.c sechsi2c.c \
	../core/sechs/sfiles.c $(SECHS)/master/sechsm.c \
	jtagbus.c jtagcmd.c ../core/jtag/jtag.c ../core/jtag/svf.c \
	msp430cmd.c ../core/msp430/bsl.c

machprog : $(SRC) mpclient.h mphid.h mpemu.h swiocmd.h dbgcmd.h chip.h flash.h sxcheck.h sechscmd.h \
		bootcmd.h spicmd.h mmodbus.h mmodcmd.h selftest.h ../core/mmod/mmod.h ../bus/mp_spi.h \
		sechsi2c.h ../core/sechs/sfiles.h ../bus/mp_i2c.h $(SECHS)/master/sechsm.h \
		../proto/mpproto.h ../fw/common/swio_bits.h jtagbus.h jtagcmd.h ../bus/mp_jtag.h \
		../core/jtag/jtag.h ../core/jtag/svf.h msp430cmd.h ../core/msp430/bsl.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $(SRC)

test/proto_test : test/proto_test.c mpclient.c ../fw/common/mpdev.c ../fw/common/mpdev.h ../proto/mpproto.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -DMP_HOST_TEST -pthread -o $@ \
		test/proto_test.c mpclient.c ../fw/common/mpdev.c

test/swio_test : test/swio_test.c ../fw/common/swio_bits.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ test/swio_test.c

test/dbg_test : test/dbg_test.c test/chipsim.h ../fw/common/ch32dbg.c ../fw/common/ch32dbg.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -Itest -o $@ test/dbg_test.c ../fw/common/ch32dbg.c

FLASH_TEST_SRC = test/flash_test.c flash.c chip.c mpclient.c ../fw/common/mpdev.c \
	../fw/common/dbgcmds.c ../fw/common/ch32dbg.c

test/flash_test : $(FLASH_TEST_SRC) test/chipsim.h flash.h chip.h ../fw/common/ch32dbg.h \
		../fw/common/dbgcmds.h ../proto/mpproto.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -Itest -DMP_HOST_TEST -o $@ $(FLASH_TEST_SRC)

SECHS_TEST_SRC = test/sechs_test.c sxcheck.c mpclient.c ../fw/common/mpdev.c \
	../fw/common/i2ccmds.c ../fw/common/i2cm.c

test/sechs_test : $(SECHS_TEST_SRC) sxcheck.h ../fw/common/i2cm.h ../fw/common/i2ccmds.h \
		../proto/mpproto.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -DMP_HOST_TEST -o $@ $(SECHS_TEST_SRC)

SPI_TEST_SRC = test/spi_test.c mpclient.c ../fw/common/mpdev.c ../fw/common/spicmds.c

test/spi_test : $(SPI_TEST_SRC) ../fw/common/spicmds.h ../proto/mpproto.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -DMP_HOST_TEST -o $@ $(SPI_TEST_SRC)

MMOD_TEST_SRC = test/mmod_test.c mmodbus.c ../core/mmod/mmod.c mpclient.c \
	../fw/common/mpdev.c ../fw/common/spicmds.c

test/mmod_test : $(MMOD_TEST_SRC) test/memsim.h test/mmodsim.h mmodbus.h ../core/mmod/mmod.h ../bus/mp_spi.h \
		../fw/common/spicmds.h ../proto/mpproto.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -Itest -DMP_HOST_TEST -o $@ $(MMOD_TEST_SRC)

MMODCMD_TEST_SRC = test/mmodcmd_test.c mmodcmd.c mmodbus.c ../core/mmod/mmod.c mpclient.c \
	../fw/common/mpdev.c ../fw/common/spicmds.c

test/mmodcmd_test : $(MMODCMD_TEST_SRC) test/memsim.h test/mmodsim.h mmodcmd.h mmodbus.h \
		../core/mmod/mmod.h ../bus/mp_spi.h ../fw/common/spicmds.h ../proto/mpproto.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -Itest -DMP_HOST_TEST -o $@ $(MMODCMD_TEST_SRC)

SECHSFILE_TEST_SRC = test/sechsfile_test.c sechscmd.c sxcheck.c sechsi2c.c mpclient.c \
	../core/sechs/sfiles.c $(SECHS)/master/sechsm.c $(SECHS)/module/sechs.c \
	../fw/common/mpdev.c

test/sechsfile_test : $(SECHSFILE_TEST_SRC) test/basicsim.h sechscmd.h sechsi2c.h sxcheck.h \
		../core/sechs/sfiles.h ../bus/mp_i2c.h ../proto/mpproto.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -Itest -DMP_HOST_TEST -pthread -o $@ $(SECHSFILE_TEST_SRC)

JTAG_TEST_SRC = test/jtag_test.c jtagbus.c mpclient.c ../fw/common/mpdev.c \
	../fw/common/jtagcmds.c ../core/jtag/jtag.c ../core/jtag/svf.c

test/jtag_test : $(JTAG_TEST_SRC) test/jtagsim.h jtagbus.h ../fw/common/jtagcmds.h \
		../core/jtag/jtag.h ../core/jtag/svf.h ../bus/mp_jtag.h ../proto/mpproto.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -Itest -DMP_HOST_TEST -o $@ $(JTAG_TEST_SRC)

MSP430_TEST_SRC = test/msp430_test.c msp430cmd.c ../core/msp430/bsl.c

test/msp430_test : $(MSP430_TEST_SRC) test/bslsim.h msp430cmd.h ../core/msp430/bsl.h ../bus/mp_i2c.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -Itest -o $@ $(MSP430_TEST_SRC)

test/core_test : ../core/msp430/bsl.c ../core/msp430/bsl.h ../core/mmod/mmod.c ../core/mmod/mmod.h ../bus/mp_spi.h \
		../core/jtag/jtag.c ../core/jtag/jtag.h ../core/jtag/svf.c ../core/jtag/svf.h ../bus/mp_jtag.h \
		../core/sechs/sfiles.c ../core/sechs/sfiles.h ../bus/mp_i2c.h
	$(CC) -std=c99 -pedantic -Wall -Wextra -Werror -ffreestanding -I../bus -c \
		-o test/core_test.o ../core/mmod/mmod.c
	$(CC) -std=c99 -pedantic -Wall -Wextra -Werror -ffreestanding -I../bus \
		-I$(SECHS)/master -I$(SECHS)/module -c -o test/core_test.o ../core/sechs/sfiles.c
	$(CC) -std=c99 -pedantic -Wall -Wextra -Werror -ffreestanding -I../bus -c \
		-o test/core_test.o ../core/jtag/jtag.c
	$(CC) -std=c99 -pedantic -Wall -Wextra -Werror -ffreestanding -I../bus -c \
		-o test/core_test.o ../core/jtag/svf.c
	$(CC) -std=c99 -pedantic -Wall -Wextra -Werror -ffreestanding -I../bus -c \
		-o test/core_test.o ../core/msp430/bsl.c
	touch $@

test/bus_test : test/bus_test.c ../bus/mp_spi.h ../bus/mp_i2c.h ../bus/mp_dmi.h
	$(CC) -std=c99 -pedantic -Wall -Wextra -Werror -ffreestanding -I../bus -o $@ test/bus_test.c

test : test/bus_test test/core_test test/spi_test test/mmod_test test/mmodcmd_test test/sechsfile_test test/proto_test test/swio_test test/dbg_test test/flash_test test/sechs_test test/jtag_test test/msp430_test
	./test/bus_test
	./test/swio_test
	./test/dbg_test
	./test/flash_test
	./test/sechs_test
	./test/spi_test
	./test/mmod_test
	./test/mmodcmd_test
	./test/jtag_test
	./test/msp430_test
	./test/sechsfile_test
	./test/proto_test 5000 0
	./test/proto_test 20000 5
	./test/proto_test 5000 30

clean :
	rm -f machprog test/sechsfile_test test/mmod_test test/mmodcmd_test test/core_test test/core_test.o test/spi_test test/bus_test test/proto_test test/swio_test test/dbg_test test/flash_test test/sechs_test test/jtag_test test/msp430_test

.PHONY : all test clean deps
