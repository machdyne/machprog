/*
 * mmod_test: the MMOD stack end to end: core/mmod, the host's bus over
 * the protocol (mmodbus.c), the client, the device side of the protocol
 * (mpdev.c), the firmware's SPI commands and MMOD engine (spicmds.c), and
 * simulated memories (memsim.h) on an MMOD or MMOD-D socket.
 *
 * Every case runs twice: with the programmer's MMOD engine (SPI_OP,
 * SPI_CRC), and with transfers only (the core's fallbacks, as on a local
 * bus or an older firmware). The checks look at the simulated memory
 * itself, not only at what the core reports.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mpproto.h"
#include "mpdev.h"
#include "mpclient.h"
#include "spicmds.h"
#include "mmod.h"
#include "mmodbus.h"


static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %d [%s]: ", \
	__LINE__, engine ? "engine" : "xfer"); printf(__VA_ARGS__); printf("\n"); } } while (0)

static int engine;

#include "mmodsim.h"

static struct mmodbus mb;
static struct mp_spi bus;

/* a fresh socket and SPI on */
static void socket(void)
{
	mem_free(&dev[0]);
	mem_free(&dev[1]);
	memset(dev, 0, sizeof(dev));
	ss_stuck_low = 0;
	mmodbus_off(&cl);
	unsigned got;
	mmodbus_on(&cl, 6000, &got);
	mmodbus_init(&mb, &bus, &cl, got, engine);
}

static uint32_t rnd = 12345;
static uint8_t rb(void)
{
	rnd ^= rnd << 13; rnd ^= rnd >> 17; rnd ^= rnd << 5;
	return (uint8_t)rnd;
}

static void fill_rand(uint8_t *p, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) p[i] = rb();
}

/* the stack's view of the device, in the simulation's terms */
static const uint8_t ID_W25Q32[] = { 0xEF, 0x40, 0x16 };
static const uint8_t ID_W25Q256[] = { 0xEF, 0x40, 0x19 };
static const uint8_t ID_AT25FF321A[] = { 0x1F, 0x47, 0x08 };
static const uint8_t ID_SST26VF016B[] = { 0xBF, 0x26, 0x41 };
static const uint8_t ID_M95P32[] = { 0x20, 0x00, 0x16 };
static const uint8_t ID_MB85RS2MTA[] = { 0x04, 0x7F, 0x48, 0x03 };
static const uint8_t ID_MB85RS64V[] = { 0x04, 0x7F, 0x03, 0x02 };
static const uint8_t ID_FM25V10[] = { 0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0xC2, 0x24, 0x00 };
static const uint8_t ID_ODD[] = { 0x12, 0x34, 0x56 };

/* ---- the cases ---- */

static void nor_write_cases(void)
{
	struct mmod m;
	struct mmod_write_stats st;
	uint32_t bad = 0;
	const uint32_t size = 4u << 20;

	socket();
	mem_init(&dev[0], SIM_NOR, size, ID_W25Q32, 3);
	for (uint32_t i = 0; i < size; i++) dev[0].mem[i] = (uint8_t)(i * 7 + 3);  /* old contents */
	uint8_t *before = malloc(size);
	memcpy(before, dev[0].mem, size);

	mmod_init(&m, &bus, 0);
	CHECK(mmod_detect(&m) == MMOD_OK, "detect");
	CHECK(m.p.cls == MMOD_NOR && m.p.size == size && m.p.addr_bytes == 3 &&
	      m.p.source == MMOD_SRC_JEDEC && m.confirmed && m.select_ok,
	      "W25Q32: cls %d size %u ab %d src %d conf %d sel %d", m.p.cls, m.p.size,
	      m.p.addr_bytes, m.p.source, m.confirmed, m.select_ok);
	CHECK(!strcmp(mmod_vendor(m.id), "Winbond"), "vendor");

	/* a write across partial sectors at both ends: the rest kept */
	uint8_t *img = malloc(20000), *scratch = malloc(mmod_unit(&m));
	fill_rand(img, 20000);
	memset(img + 4096, 0xff, 512);          /* blank pages inside */
	const uint32_t at = 0x1234;
	CHECK(mmod_write(&m, at, img, 20000, 0, scratch, &st, &bad, NULL, NULL) == MMOD_OK,
	      "write (bad %u)", bad);
	CHECK(!memcmp(dev[0].mem + at, img, 20000), "written");
	CHECK(!memcmp(dev[0].mem, before, at), "kept before");
	CHECK(!memcmp(dev[0].mem + at + 20000, before + at + 20000, 0x7000 - at - 20000),
	      "kept after");
	CHECK(!memcmp(dev[0].mem + 0x7000, before + 0x7000, size - 0x7000), "rest untouched");
	CHECK(st.units == 6 && st.erased == 6 && st.preserved == 2 && st.same == 0,
	      "stats: units %u erased %u preserved %u same %u", st.units, st.erased,
	      st.preserved, st.same);
	CHECK(st.blank_skipped >= 1, "blank pages skipped: %u", st.blank_skipped);
	CHECK(dev[0].stray == 0 && dev[0].ignored_busy == 0, "no stray (%d) or busy (%d) bytes",
	      dev[0].stray, dev[0].ignored_busy);

	/* the same again: nothing erased or programmed */
	int e0 = dev[0].erases, p0 = dev[0].programs;
	CHECK(mmod_write(&m, at, img, 20000, 0, scratch, &st, &bad, NULL, NULL) == MMOD_OK,
	      "rewrite");
	CHECK(dev[0].erases == e0 && dev[0].programs == p0 && st.same == 6,
	      "unchanged: erases +%d, programs +%d, same %u", dev[0].erases - e0,
	      dev[0].programs - p0, st.same);

	/* one byte changed: one sector */
	img[9000] ^= 0x5a;
	CHECK(mmod_write(&m, at, img, 20000, 0, scratch, &st, &bad, NULL, NULL) == MMOD_OK &&
	      dev[0].erases == e0 + 1 && st.erased == 1 && st.same == 5, "one sector: %u erased",
	      st.erased);
	CHECK(!memcmp(dev[0].mem + at, img, 20000), "written");

	/* dry run: nothing changes */
	img[100] ^= 1;
	e0 = dev[0].erases; p0 = dev[0].programs;
	CHECK(mmod_write(&m, at, img, 20000, MMOD_W_DRY_RUN, scratch, &st, &bad, NULL, NULL) ==
	      MMOD_OK && st.erased == 1 && dev[0].erases == e0 && dev[0].programs == p0,
	      "dry run");

	/* no preserve: the rest of the edge sectors becomes 0xFF */
	CHECK(mmod_write(&m, at, img, 20000, MMOD_W_NO_PRESERVE | MMOD_W_FULL, scratch, &st,
	                 &bad, NULL, NULL) == MMOD_OK, "no preserve");
	int ff = 1;
	for (uint32_t i = 0x1000; i < at; i++) if (dev[0].mem[i] != 0xff) ff = 0;
	CHECK(ff && st.preserved == 0 && st.erased == 6, "not preserved: ff %d preserved %u erased %u", ff, st.preserved, st.erased);

	/* verify finds a difference, and where */
	dev[0].mem[at + 12345] ^= 0x10;
	CHECK(mmod_verify(&m, at, img, 20000, &bad, NULL, NULL) == MMOD_E_VERIFY && bad == 12345,
	      "verify: first bad %u", bad);
	dev[0].mem[at + 12345] ^= 0x10;
	CHECK(mmod_verify(&m, at, img, 20000, &bad, NULL, NULL) == MMOD_OK, "verify ok");

	/* the CRC of the whole device, in pieces combined */
	uint32_t crc = 0;
	CHECK(mmod_crc(&m, 0, size, &crc, NULL, NULL) == MMOD_OK &&
	      crc == mmod_crc32(0, dev[0].mem, size), "whole-device CRC");
	CHECK(mmod_crc(&m, 7, 300001, &crc, NULL, NULL) == MMOD_OK &&
	      crc == mmod_crc32(0, dev[0].mem + 7, 300001), "odd-range CRC");

	/* read across the bus's transfer limit */
	uint8_t rd[1000];
	CHECK(mmod_read(&m, at + 3, rd, sizeof(rd)) == MMOD_OK && !memcmp(rd, img + 3, sizeof(rd)),
	      "read");

	/* erase: whole sectors only; blank */
	CHECK(mmod_erase(&m, 0x1000, 0x1800, NULL, NULL) == MMOD_E_ALIGN, "unaligned erase refused");
	CHECK(mmod_erase(&m, 0x1000, 0x2000, NULL, NULL) == MMOD_OK, "erase");
	CHECK(mmod_blank(&m, 0x1000, 0x2000, &bad, NULL, NULL) == MMOD_OK, "blank");
	CHECK(mmod_blank(&m, 0x1000, 0x2001, &bad, NULL, NULL) == MMOD_E_VERIFY && bad == 0x2000,
	      "not blank at %u", bad);
	e0 = dev[0].erases;
	CHECK(mmod_erase(&m, 0x1000, 0x2000, NULL, NULL) == MMOD_OK && dev[0].erases == e0,
	      "blank sectors not erased again");
	CHECK(mmod_write(&m, size - 10, img, 11, 0, scratch, &st, &bad, NULL, NULL) == MMOD_E_RANGE,
	      "past the end refused");

	/* block protection: refused until unprotected */
	dev[0].bp = 0x3;
	CHECK(mmod_write(&m, 0, img, 100, 0, scratch, &st, &bad, NULL, NULL) == MMOD_E_PROTECTED,
	      "protected");
	uint8_t bits = 0;
	CHECK(mmod_protection(&m, &bits) == MMOD_OK && bits == 0x0C, "protection bits %02x", bits);
	CHECK(mmod_unprotect(&m) == MMOD_OK && dev[0].bp == 0 && dev[0].wrsr == 1, "unprotect");
	CHECK(mmod_write(&m, 0, img, 100, 0, scratch, &st, &bad, NULL, NULL) == MMOD_OK &&
	      !memcmp(dev[0].mem, img, 100), "written after unprotect");

	/* the whole chip */
	CHECK(mmod_erase_chip(&m) == MMOD_OK && dev[0].chip_erases == 1 &&
	      mmod_blank(&m, 0, size, &bad, NULL, NULL) == MMOD_OK, "chip erase");

	/* widths: 16 bytes at 2, 3, 4 address bytes */
	uint8_t w[3][16];
	memcpy(dev[0].mem + 0x10, "abcdefghijklmnop", 16);
	CHECK(mmod_probe_widths(&m, 0x10, w) == MMOD_OK && !memcmp(w[1], "abcdefghijklmnop", 16),
	      "widths");

	CHECK(engine ? (mb.ops && mb.crcs && mb.loads) : (!mb.ops && !mb.crcs && !mb.loads),
	      "the engine used (or not): %u ops, %u loads, %u CRCs, %u transfers",
	      mb.ops, mb.loads, mb.crcs, mb.xfers);
	free(img);
	free(scratch);
	free(before);
}

static void nor_4byte_case(void)
{
	struct mmod m;
	uint32_t bad;
	socket();
	mem_init(&dev[0], SIM_NOR, 32u << 20, ID_W25Q256, 3);
	mmod_init(&m, &bus, 0);
	CHECK(mmod_detect(&m) == MMOD_OK && m.p.size == 32u << 20 && m.p.addr_bytes == 4 &&
	      m.p.read_cmd == 0x13 && m.p.prog_cmd == 0x12 && m.p.erase_cmd == 0x21,
	      "W25Q256: size %u ab %d", m.p.size, m.p.addr_bytes);
	uint8_t img[6000], scratch[4096];
	fill_rand(img, sizeof(img));
	const uint32_t at = 0x1FF0100;
	CHECK(mmod_write(&m, at, img, sizeof(img), 0, scratch, NULL, &bad, NULL, NULL) == MMOD_OK &&
	      !memcmp(dev[0].mem + at, img, sizeof(img)), "above 16 MB");
	CHECK(dev[0].cmd_count[0x03] == 0 && dev[0].cmd_count[0x02] == 0 &&
	      dev[0].cmd_count[0x20] == 0 && dev[0].cmd_count[0xB7] == 0,
	      "only the 4-byte opcodes, no EN4B");
	int fallow = 1;
	for (uint32_t i = 0; i < 0x1000000; i += 4096) if (dev[0].mem[i] != 0xff) fallow = 0;
	CHECK(fallow, "the bottom 16 MB untouched");
}

static void sfdp_case(void)
{
	struct mmod m;
	uint32_t bad;
	socket();
	mem_init(&dev[0], SIM_NOR, 4u << 20, ID_AT25FF321A, 3);
	mem_sfdp(&dev[0]);
	mmod_init(&m, &bus, 0);
	CHECK(mmod_detect(&m) == MMOD_OK && m.sfdp && m.p.source == MMOD_SRC_SFDP &&
	      m.p.size == 4u << 20 && m.p.sector == 4096 && m.p.erase_cmd == 0x20 &&
	      m.p.page == 256 && m.p.addr_bytes == 3 && m.confirmed,
	      "AT25FF321A by SFDP: size %u sector %u page %u", m.p.size, m.p.sector, m.p.page);
	uint8_t img[3000], scratch[4096];
	fill_rand(img, sizeof(img));
	CHECK(mmod_write(&m, 100, img, sizeof(img), 0, scratch, NULL, &bad, NULL, NULL) == MMOD_OK &&
	      !memcmp(dev[0].mem + 100, img, sizeof(img)), "written");

	/* the same ID shape without SFDP: unconfirmed, writes refused */
	socket();
	mem_init(&dev[0], SIM_NOR, 4u << 20, ID_ODD, 3);
	mmod_init(&m, &bus, 0);
	CHECK(mmod_detect(&m) == MMOD_OK && !m.confirmed && m.p.cls == MMOD_UNKNOWN,
	      "unknown ID: unconfirmed");
	CHECK(mmod_write(&m, 0, img, 10, 0, scratch, NULL, &bad, NULL, NULL) == MMOD_E_PROFILE &&
	      dev[0].programs == 0, "refused");
	CHECK(mmod_set_profile(&m, MMOD_NOR, 4u << 20, 0, 0, 0) == MMOD_OK &&
	      mmod_write(&m, 0, img, 10, 0, scratch, NULL, &bad, NULL, NULL) == MMOD_OK,
	      "written once the profile is given");
}

static void sst26_case(void)
{
	struct mmod m;
	uint32_t bad;
	uint8_t bits = 0;
	socket();
	mem_init(&dev[0], SIM_SST26, 2u << 20, ID_SST26VF016B, 3);
	mmod_init(&m, &bus, 0);
	CHECK(mmod_detect(&m) == MMOD_OK && m.p.size == 2u << 20 && m.confirmed &&
	      m.p.unlock == MMOD_UNLOCK_ULBPR, "SST26VF016B: size %u", m.p.size);
	CHECK(mmod_protection(&m, &bits) == MMOD_OK && bits, "locked at power-up");
	uint8_t img[5000], scratch[4096];
	fill_rand(img, sizeof(img));
	CHECK(mmod_write(&m, 0x3000, img, sizeof(img), 0, scratch, NULL, &bad, NULL, NULL) ==
	      MMOD_OK && !memcmp(dev[0].mem + 0x3000, img, sizeof(img)) && dev[0].ulbpr == 1,
	      "unlocked and written");
	CHECK(mmod_protection(&m, &bits) == MMOD_OK && !bits, "unlocked");
}

static void m95p_case(void)
{
	struct mmod m;
	struct mmod_write_stats st;
	uint32_t bad;
	socket();
	mem_init(&dev[0], SIM_M95P, 4u << 20, ID_M95P32, 3);
	for (uint32_t i = 0; i < 0x4000; i++) dev[0].mem[i] = (uint8_t)i;
	mmod_init(&m, &bus, 0);
	CHECK(mmod_detect(&m) == MMOD_OK && m.p.cls == MMOD_EEPROM && m.p.size == 4u << 20 &&
	      m.p.page == 512 && m.p.prog_cmd == 0x0A && !m.p.needs_erase && m.confirmed,
	      "M95P32: cls %d page %u", m.p.cls, m.p.page);
	uint8_t img[3000], scratch[4096];
	fill_rand(img, sizeof(img));
	CHECK(mmod_write(&m, 0x1F0, img, sizeof(img), 0, scratch, &st, &bad, NULL, NULL) ==
	      MMOD_OK && !memcmp(dev[0].mem + 0x1F0, img, sizeof(img)), "page writes over data");
	CHECK(dev[0].mem[0x1EF] == 0xEF && dev[0].mem[0x1F0 + 3000] == (uint8_t)(0x1F0 + 3000),
	      "neighbours kept");
	CHECK(dev[0].erases == 0 && dev[0].cmd_count[0x02] == 0 && st.erased == 0,
	      "no erase, no page program");
}

static void fram_cases(void)
{
	struct mmod m;
	uint32_t bad;
	uint8_t img[3000], scratch[4096];
	fill_rand(img, sizeof(img));

	socket();
	mem_init(&dev[0], SIM_FRAM, 256u << 10, ID_MB85RS2MTA, 4);
	mmod_init(&m, &bus, 0);
	CHECK(mmod_detect(&m) == MMOD_OK && m.p.cls == MMOD_FRAM && m.p.size == 256u << 10 &&
	      m.p.addr_bytes == 3 && m.confirmed, "MB85RS2MTA: size %u ab %d", m.p.size,
	      m.p.addr_bytes);
	CHECK(mmod_write(&m, 0x40000 - 3000, img, sizeof(img), 0, scratch, NULL, &bad, NULL,
	                 NULL) == MMOD_OK && !memcmp(dev[0].mem + 0x40000 - 3000, img, sizeof(img)),
	      "written");
	CHECK(!strcmp(mmod_vendor(m.id), "Fujitsu"), "vendor %s", mmod_vendor(m.id));

	socket();
	mem_init(&dev[0], SIM_FRAM, 8u << 10, ID_MB85RS64V, 4);
	mmod_init(&m, &bus, 0);
	CHECK(mmod_detect(&m) == MMOD_OK && m.p.size == 8192 && m.p.addr_bytes == 2,
	      "MB85RS64V: size %u ab %d", m.p.size, m.p.addr_bytes);
	CHECK(mmod_write(&m, 5000, img, 3000, 0, scratch, NULL, &bad, NULL, NULL) == MMOD_OK &&
	      !memcmp(dev[0].mem + 5000, img, 3000), "written");

	socket();
	mem_init(&dev[0], SIM_FRAM, 128u << 10, ID_FM25V10, 9);
	mmod_init(&m, &bus, 0);
	CHECK(mmod_detect(&m) == MMOD_OK && m.p.size == 128u << 10 && m.p.addr_bytes == 3 &&
	      !strcmp(mmod_vendor(m.id), "Cypress (Ramtron)"), "FM25V10: size %u", m.p.size);
	CHECK(mmod_write(&m, 0, img, 3000, 0, scratch, NULL, &bad, NULL, NULL) == MMOD_OK &&
	      !memcmp(dev[0].mem, img, 3000), "written");

	/* no ID: it answers, so not an empty socket; the profile is given */
	socket();
	mem_init(&dev[0], SIM_FRAM, 8u << 10, NULL, 0);
	mmod_init(&m, &bus, 0);
	CHECK(mmod_detect(&m) == MMOD_E_NOID && !m.confirmed && m.select_ok, "no ID");
	CHECK(mmod_present(&m), "present");
	CHECK(mmod_write(&m, 0, img, 10, 0, scratch, NULL, &bad, NULL, NULL) == MMOD_E_PROFILE,
	      "refused without a profile");
	CHECK(mmod_set_profile(&m, MMOD_FRAM, 8192, 0, 0, 0) == MMOD_OK && m.p.addr_bytes == 2,
	      "profile: ab %d", m.p.addr_bytes);
	CHECK(mmod_write(&m, 8192 - 3000, img, 3000, 0, scratch, NULL, &bad, NULL, NULL) ==
	      MMOD_OK && !memcmp(dev[0].mem + 8192 - 3000, img, 3000), "written");
	/* the 2-byte write was not read as 3 bytes: nothing else changed */
	int ff = 1;
	for (uint32_t i = 0; i < 8192 - 3000; i++) if (dev[0].mem[i] != 0xff) ff = 0;
	CHECK(ff, "nothing else written");
	CHECK(mmod_erase(&m, 0, 8192, NULL, NULL) == MMOD_OK &&
	      mmod_blank(&m, 0, 8192, &bad, NULL, NULL) == MMOD_OK, "F-RAM erase writes 0xFF");
}

static void mmod_d_cases(void)
{
	struct mmod m0, m1;
	uint32_t bad;
	uint8_t img[3000], scratch[4096];
	fill_rand(img, sizeof(img));

	/* NOR32 + FRAM64K */
	socket();
	mem_init(&dev[0], SIM_NOR, 4u << 20, ID_W25Q32, 3);
	mem_init(&dev[1], SIM_FRAM, 8u << 10, ID_MB85RS64V, 4);
	mmod_init(&m0, &bus, 0);
	mmod_init(&m1, &bus, 1);
	CHECK(mmod_detect(&m0) == MMOD_OK && m0.p.cls == MMOD_NOR && m0.select_ok, "dev 0 NOR");
	CHECK(mmod_detect(&m1) == MMOD_OK && m1.p.cls == MMOD_FRAM && m1.select_ok, "dev 1 F-RAM");
	CHECK(mmod_write(&m1, 0, img, 3000, 0, scratch, NULL, &bad, NULL, NULL) == MMOD_OK &&
	      !memcmp(dev[1].mem, img, 3000), "dev 1 written");
	CHECK(dev[0].programs == 0 && dev[0].erases == 0 && dev[0].stray == 0,
	      "dev 0 untouched: %d programs, %d stray", dev[0].programs, dev[0].stray);
	CHECK(mmod_write(&m0, 0x2000, img, 3000, 0, scratch, NULL, &bad, NULL, NULL) == MMOD_OK &&
	      !memcmp(dev[0].mem + 0x2000, img, 3000), "dev 0 written");
	CHECK(!memcmp(dev[1].mem, img, 3000) && dev[1].stray == 0, "dev 1 untouched");

	/* NOR32 + NOR32: the same ID on both; still told apart */
	socket();
	mem_init(&dev[0], SIM_NOR, 4u << 20, ID_W25Q32, 3);
	mem_init(&dev[1], SIM_NOR, 4u << 20, ID_W25Q32, 3);
	mmod_init(&m0, &bus, 0);
	mmod_init(&m1, &bus, 1);
	CHECK(mmod_detect(&m0) == MMOD_OK && m0.select_ok && mmod_detect(&m1) == MMOD_OK &&
	      m1.select_ok, "two NORs");
	CHECK(mmod_write(&m1, 0, img, 3000, 0, scratch, NULL, &bad, NULL, NULL) == MMOD_OK &&
	      !memcmp(dev[1].mem, img, 3000) && dev[0].mem[0] == 0xff && dev[0].programs == 0,
	      "only dev 1 written");

	/* a plain MMOD: no device 1 */
	socket();
	mem_init(&dev[0], SIM_NOR, 4u << 20, ID_W25Q32, 3);
	mmod_init(&m1, &bus, 1);
	CHECK(mmod_detect(&m1) == MMOD_E_NODEV && !mmod_present(&m1), "no device 1");
	CHECK(dev[0].stray == 0 && dev[0].programs == 0, "the MMOD saw nothing");

	/* an empty socket */
	socket();
	mmod_init(&m0, &bus, 0);
	CHECK(mmod_detect(&m0) == MMOD_E_NODEV && !mmod_present(&m0), "empty socket");

	/* a stuck chip select: identified, but never written */
	socket();
	mem_init(&dev[0], SIM_NOR, 4u << 20, ID_W25Q32, 3);
	ss_stuck_low = 1;
	update_selects();
	dev[0].stuck = 1;
	mmod_init(&m0, &bus, 0);
	mmod_detect(&m0);
	CHECK(!m0.select_ok, "stuck chip select found");
	CHECK(mmod_write(&m0, 0, img, 100, 0, scratch, NULL, &bad, NULL, NULL) != MMOD_OK &&
	      dev[0].programs == 0 && dev[0].erases == 0, "and nothing written");
}

/* profiles given by hand, and sizes that are not whole units */
static void profile_cases(void)
{
	struct mmod m;
	struct mmod_write_stats st;
	uint32_t bad;
	uint8_t img[6000], scratch[65536];
	fill_rand(img, sizeof(img));

	/* an EEPROM of 6000 bytes: the last unit is short */
	socket();
	mem_init(&dev[0], SIM_FRAM, 6000, NULL, 0);
	mmod_init(&m, &bus, 0);
	mmod_detect(&m);
	CHECK(mmod_set_profile(&m, MMOD_FRAM, 6000, 0, 0, 0) == MMOD_OK, "profile");
	CHECK(mmod_write(&m, 0, img, 6000, MMOD_W_DRY_RUN, scratch, &st, &bad, NULL, NULL) ==
	      MMOD_OK && st.units == 2, "dry run ends: %u units", st.units);
	CHECK(mmod_write(&m, 0, img, 6000, 0, scratch, &st, &bad, NULL, NULL) == MMOD_OK &&
	      !memcmp(dev[0].mem, img, 6000) && st.units == 2, "written, %u units", st.units);

	/* a NOR whose size is not a multiple of its sector: the end is reached,
	 * sector 0 is not erased over and over */
	socket();
	mem_init(&dev[0], SIM_NOR, 1u << 20, ID_ODD, 3);
	mmod_init(&m, &bus, 0);
	mmod_detect(&m);
	CHECK(mmod_set_profile(&m, MMOD_NOR, 1000000, 0, 0, 0) == MMOD_OK, "NOR profile");
	memset(dev[0].mem, 0x55, 4096);
	memset(dev[0].mem + 243 * 4096, 0x33, 1000000 - 243 * 4096);
	CHECK(mmod_write(&m, 1000000 - 1000, img, 1000, 0, scratch, &st, &bad, NULL, NULL) ==
	      MMOD_OK && !memcmp(dev[0].mem + 1000000 - 1000, img, 1000) && dev[0].erases == 2 &&
	      st.units == 2 && dev[0].mem[0] == 0x55 && dev[0].mem[999000 - 1] == 0x33,
	      "the short last sector: %d erases, %u units", dev[0].erases, st.units);

	/* sectors only of sizes with an erase command; the command follows */
	CHECK(mmod_set_profile(&m, MMOD_NOR, 1u << 20, 0, 0, 1024) == MMOD_E_PROFILE,
	      "1 KB sectors refused");
	CHECK(mmod_set_profile(&m, MMOD_NOR, 1u << 20, 0, 0, 65536) == MMOD_OK &&
	      m.p.erase_cmd == 0xD8 && m.p.sector == 65536, "64 KB sectors: erase 0x%02x",
	      m.p.erase_cmd);
	CHECK(mmod_set_profile(&m, MMOD_NOR, 32u << 20, 4, 0, 65536) == MMOD_OK &&
	      m.p.erase_cmd == 0xDC && m.p.read_cmd == 0x13, "64 KB, 4-byte: erase 0x%02x",
	      m.p.erase_cmd);
	CHECK(mmod_adjust(&m, 0, 3, 0, 0) == MMOD_E_PROFILE && m.p.addr_bytes == 4,
	      "3-byte addresses cannot reach 32 MB: refused, profile unchanged");
	CHECK(mmod_adjust(&m, 8u << 20, 0, 0, 4096) == MMOD_OK && m.p.addr_bytes == 3 &&
	      m.p.erase_cmd == 0x20 && m.p.read_cmd == 0x03 && m.p.prog_cmd == 0x02,
	      "back to 3-byte opcodes");
	CHECK(mmod_set_profile(&m, MMOD_FRAM, 128u << 10, 2, 0, 0) == MMOD_E_PROFILE,
	      "2-byte addresses cannot reach 128 KB");

	/* SFDP of a 32 MB part with no 4 KB erase: its 64 KB erase, in the
	 * 4-byte form */
	socket();
	mem_init(&dev[0], SIM_NOR, 32u << 20, ID_ODD, 3);
	mem_sfdp(&dev[0]);
	dev[0].sfdp[0x30] = 0x03;               /* no 4 KB erase */
	dev[0].sfdp[0x31] = 0xff;
	memset(dev[0].sfdp + 0x30 + 28, 0, 8);  /* erase types: 64 KB 0xD8 only */
	dev[0].sfdp[0x30 + 28] = 0x10;
	dev[0].sfdp[0x30 + 29] = 0xD8;
	mmod_init(&m, &bus, 0);
	CHECK(mmod_detect(&m) == MMOD_OK && m.p.sector == 65536 && m.p.erase_cmd == 0xDC &&
	      m.p.addr_bytes == 4, "SFDP 64 KB erase, 4-byte: sector %u erase 0x%02x ab %d",
	      m.p.sector, m.p.erase_cmd, m.p.addr_bytes);
}

/* the engine's own checks, below the core */
static void engine_cases(void)
{
	if (!engine) return;
	uint8_t in[MP_PAYLOAD_MAX], out[MP_PAYLOAD_MAX];
	int n = 0;
	socket();
	mem_init(&dev[0], SIM_NOR, 1u << 20, ID_W25Q32, 3);

	/* a buffer whose CRC is wrong: nothing written */
	memset(in, 0, sizeof(in));
	in[MP_SO_FLAGS] = MP_OP_WREN | MP_OP_POLL;
	in[MP_SO_WREN_CMD] = 0x06;
	in[MP_SO_CMD] = 0x02;
	in[MP_SO_ADDR_BYTES] = 3;
	in[MP_SO_POLL_CMD] = 0x05;
	in[MP_SO_BUSY_MASK] = 1;
	mp_put32(in + MP_SO_TIMEOUT_MS, 100);
	mp_put16(in + MP_SO_LEN, 16);
	mp_put32(in + MP_SO_CRC, 0x12345678);
	CHECK(mp_cmd(&cl, MP_CMD_SPI_OP, in, MP_SO_HDR, out, sizeof(out), &n, 2000) == MP_ST_OK &&
	      out[0] == MP_SPI_BAD_BUFFER && dev[0].programs == 0, "bad buffer refused");

	/* loads past the buffer, CRC count 0: refused */
	mp_put16(in, MP_SPI_BUF - 4);
	CHECK(mp_cmd(&cl, MP_CMD_SPI_LOAD, in, 2 + 8, out, sizeof(out), &n, 2000) == MP_ST_BAD_ARG,
	      "load past the buffer");
	memset(in, 0, MP_SPI_CRC_REQ);
	CHECK(mp_cmd(&cl, MP_CMD_SPI_CRC, in, MP_SPI_CRC_REQ, out, sizeof(out), &n, 2000) ==
	      MP_ST_BAD_ARG, "CRC of nothing");

	/* a busy flag that never clears: timeout */
	dev[0].wip = 1000000;
	in[MP_SO_FLAGS] = MP_OP_POLL;
	in[MP_SO_CMD] = 0x00;
	in[MP_SO_ADDR_BYTES] = 0;
	in[MP_SO_POLL_CMD] = 0x05;
	in[MP_SO_BUSY_MASK] = 1;
	mp_put32(in + MP_SO_TIMEOUT_MS, 50);
	mp_put16(in + MP_SO_LEN, 0);
	CHECK(mp_cmd(&cl, MP_CMD_SPI_OP, in, MP_SO_HDR, out, sizeof(out), &n, 2000) == MP_ST_OK &&
	      out[0] == MP_SPI_TIMEOUT, "timeout: %d", out[0]);
	dev[0].wip = 0;

	/* the CRC on the programmer is zlib's */
	struct mmod m;
	mmod_init(&m, &bus, 0);
	mmod_detect(&m);
	fill_rand(dev[0].mem, 1u << 20);
	uint32_t c[3];
	CHECK(mmod_crc_blocks(&m, 1000, 777, 3, c) == MMOD_OK &&
	      c[0] == mmod_crc32(0, dev[0].mem + 1000, 777) &&
	      c[2] == mmod_crc32(0, dev[0].mem + 1000 + 2 * 777, 777), "CRC blocks");
	CHECK(mmod_crc32_combine(mmod_crc32(0, (const uint8_t *)"hello ", 6),
	                         mmod_crc32(0, (const uint8_t *)"world", 5), 5) ==
	      mmod_crc32(0, (const uint8_t *)"hello world", 11), "combine");
}

int main(void)
{
	struct mp_transport t = { t_set, t_get, t_sleep, t_now, NULL };
	mp_client_init(&cl, &t);

	for (engine = 1; engine >= 0; engine--) {
		nor_write_cases();
		nor_4byte_case();
		sfdp_case();
		sst26_case();
		m95p_case();
		fram_cases();
		mmod_d_cases();
		profile_cases();
		engine_cases();
	}
	mem_free(&dev[0]);
	mem_free(&dev[1]);

	if (failures) {
		printf("mmod_test: %d of %d checks failed\n", failures, checks);
		return 1;
	}
	printf("mmod_test: %d checks passed (NOR, 4-byte NOR, SFDP, SST26, M95P, F-RAM, "
	       "MMOD-D; with the engine and without)\n", checks);
	return 0;
}
