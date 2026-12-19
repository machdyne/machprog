/*
 * machprog: the command-line tool for the Machdyne programmers
 * (Wolfskralle, Schnecke, Werkzeug) and their targets (MMOD and Sechs modules, and
 * the CH32 microcontrollers on Sechs modules). See docs/machprog.md.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mpproto.h"
#include "mpclient.h"
#include "mphid.h"
#include "mpemu.h"
#include "swiocmd.h"
#include "dbgcmd.h"
#include "sechscmd.h"
#include "bootcmd.h"
#include "spicmd.h"
#include "mmodcmd.h"
#include "selftest.h"
#include "mmod.h"
#include "jtagcmd.h"
#include "msp430cmd.h"
#include "sechsi2c.h"

static const char *usage_text =
"usage: machprog [-p PROGRAMMER] [-v] GROUP COMMAND [ARGS] [OPTIONS]\n"
"\n"
"  -p PROGRAMMER   which programmer: a board name (schnecke, wolfskralle, werkzeug),\n"
"                  a serial number (see list) or a /dev/hidrawN path;\n"
"                  default: the only one attached\n"
"  -v              more output: the transfer counters\n"
"  -y              do not ask before destructive operations\n"
"  -q              less output (no progress)\n"
"  --json          results as JSON, one object per line (mmod)\n"
"  --dry-run       show what would change, change nothing (mmod write, erase)\n"
"  --help-expert   also show the expert commands\n"
"\n"
"The programmer:\n"
"  list                          the programmers attached\n"
"  info                          board, firmware, capabilities, supply, counters\n"
"  led on|off|auto|blink         the LED (auto: lit, dark on activity)\n"
"  power [on|off|status] [-m MS] target power (boards that switch it);\n"
"                                -m watches the supply for MS ms (max 200)\n"
"  ping [COUNT] [-l BYTES] [-w MS] [--cycle N]\n"
"                                round trips with random data, checked;\n"
"                                -l payload size (default: random 0..118),\n"
"                                -w the programmer waits MS in each,\n"
"                                --cycle: power-cycle the target every N\n"
"  profile [--reset]             where the programmer's time went\n"
"  bootloader                    restart the programmer into its USB bootloader\n"
"                                (Werkzeug: into the Toolbelt menu)\n"
"  update FW.bin [--force]       write the programmer's own firmware through the\n"
"                                bootloader (needs minichlink; docs/bootloader.md)\n"
"  selftest                      production test of the programmer (socket empty)\n"
"\n"
"Sechs modules (docs/sechs.md; -a ADDR: the module, default the only one):\n"
"  sechs scan                    the modules on the Sechs bus (pins A, B)\n"
"  sechs info [ADDR]             a module's registers and INFO\n"
"  sechs check [IMAGE] [--no-restart] [--no-console]\n"
"                                is Machdyne BASIC installed and running?\n"
"                                (restarts the module first where the\n"
"                                programmer switches target power)\n"
"  sechs halt|run|reset|hold|identify|program\n"
"                                CONTROL (hold, identify, program: if CAPS says so)\n"
"  sechs addr [OLD] NEW          move a module to another address (stored)\n"
"  sechs label TEXT              the module's label (CAPS bit 3)\n"
"  sechs reg N [VALUE]           program register N (0-15): read or write\n"
"  sechs console                 the I2C console, interactive (Ctrl-C: break)\n"
"  sechs send FILE               type FILE's lines at the console, show the output\n"
"  sechs ls                      the files on the module (DIR)\n"
"  sechs get NAME [-o FILE]      a file (TYPE)\n"
"  sechs put FILE.bas [--as NAME] [--no-verify] [--run] [--all]\n"
"                                upload a BASIC program (default as BOOT.BAS),\n"
"                                read it back and compare; --all: every module;\n"
"                                --factory-loop: module after module\n"
"  sechs verify FILE.bas [--as NAME]\n"
"                                does the module hold this program?\n"
"  sechs rm NAME                 delete a file\n"
"  sechs backup DIR              every file, INFO and the registers into DIR\n"
"  sechs restore DIR             the programs (*.BAS) in DIR back onto the module\n"
"\n"
"MSP430 through its ROM BSL on the Sechs bus (docs/msp430.md; LS30, MSP430FR2433;\n"
"-a ADDR: default 0x48). A WRONG PASSWORD ERASES THE CHIP.\n"
"  msp430 probe [--blank|--password IMAGE]\n"
"                                does a BSL answer? (with a password: its version)\n"
"  msp430 flash IMAGE [--password OLD|--blank] [--run] [--no-verify]\n"
"                                write an Intel HEX or TI-TXT image and verify it;\n"
"                                without a password: erase the chip first (asks)\n"
"  msp430 verify IMAGE (--password IMAGE|--blank)\n"
"  msp430 read ADDR LEN (--password IMAGE|--blank) [-o FILE]\n"
"  msp430 diag (--blank|--password IMAGE)\n"
"                                send the password with each way of reading the\n"
"                                BSL's answer; shows the bytes and which works\n"
"  msp430 erase                  all code and information FRAM (asks)\n"
"  msp430 test (--password IMAGE|--blank)\n"
"                                write, read back and restore 64 bytes of\n"
"                                information FRAM: the first test of a module\n"
"     --blank             the password of a blank chip (32 x 0xFF)\n"
"     --password IMAGE    the vectors (0xFFE0-0xFFFF) of the image on the chip\n"
"     --wait SEC          how long to wait for a BSL to answer (10): plug the\n"
"                         module in meanwhile (an LS30 with BASIC starts its\n"
"                         BSL when addressed at 0x48 in its first 300 ms)\n"
"     --read-mode one|ack|bytes|combined, --settle MS\n"
"                         how the BSL's answers are read (see msp430 diag)\n"
"\n"
"Module microcontrollers, CH32V003/CH32V005 (docs/programming.md):\n"
"  ch32 id                       connect, stop the chip, show what it is, restart it\n"
"  ch32 flash IMAGE.bin [--force] [--check]\n"
"                                write a module's firmware (Machdyne BASIC for\n"
"                                LS10A or LS11A; --force: any firmware);\n"
"                                --check: then check BASIC over Sechs\n"
"  ch32 verify IMAGE.bin         does the module hold this image?\n"
"  ch32 read [ADDR [LEN]] [-o FILE]\n"
"                                read memory (default: the whole flash), twice;\n"
"                                a hex dump, or into FILE\n"
"  ch32 crc [ADDR [LEN]]         CRC-32 of memory, computed on the programmer\n"
"  ch32 resume                   restart the chip's program\n"
"     id, read, crc:  --attach   only talk to the running chip\n"
"                     --restart  restart it first (power cycle or reset)\n"
"                     --halt     leave it stopped afterwards\n"
"     all but resume: --slow     without the fast paths\n"
"\n"
"MMOD memory modules (docs/mmod.md; ADDR, LEN: 4096, 0x1000, 64K, 2M):\n"
"  mmod info                     what is in the socket: MMOD or MMOD-D, each device's\n"
"                                ID, type, size, layout, protection\n"
"  mmod read [ADDR [LEN]] [-o FILE]\n"
"                                a hex dump (default 256 bytes), or into FILE\n"
"                                (default the whole device); checked by CRC\n"
"  mmod write FILE [ADDR]        write only what differs (sector CRCs), keeping\n"
"                                the rest of partial sectors; verify by CRC;\n"
"                                --full, --no-verify, --no-preserve, --dry-run\n"
"  mmod verify FILE [ADDR]       does the memory hold FILE?\n"
"  mmod erase ADDR LEN | --all   whole sectors (asks if more than asked)\n"
"  mmod blank [ADDR [LEN]]       is it erased (all 0xFF)?\n"
"  mmod crc [ADDR [LEN]]         CRC-32 (as crc32 of a file), on the programmer\n"
"  mmod protect [status|off]     block protection; off clears it\n"
"  mmod test [--destructive]     read checks; --destructive: a pattern test of the\n"
"                                whole device, left erased\n"
"     --dev 0|1    the device (an MMOD-D has two; default 0)\n"
"     --khz N      the SPI clock (default 6000)\n"
"     --factory-loop  (write, test) for each module inserted: run, PASS/FAIL\n"
"                  (LED steady/blinking), wait for its removal; Ctrl-C: totals\n"
"\n"
"JTAG (docs/jtag.md; boards with JTAG: Werkzeug):\n"
"  jtag scan                     the devices on the chain: IDCODE, part, IR length\n"
"  jtag svf FILE.svf             play an SVF file (configure an FPGA, program\n"
"                                its flash); stops at the first TDO mismatch\n"
"  jtag reset                    reset the TAP (Test-Logic-Reset)\n"
"  jtag off                      release the JTAG pins\n"
"     --khz N      the TCK clock (default 1000)\n";

static const char *usage_expert =
"\n"
"Expert (docs/swio.md, docs/debug.md):\n"
"  expert swio on|off            the SWIO pins\n"
"  expert swio timing [NAME=TICKS...]\n"
"                                show or set the SWIO timing (period one one-pp\n"
"                                zero read thresh mode stop), until a restart\n"
"  expert swio test [COUNT] [--load]\n"
"                                write and read back a debug register COUNT\n"
"                                times; --load: with USB traffic in between\n"
"  expert swio scan [COUNT] [--apply]\n"
"                                find the working timing for this module\n"
"  expert swio raw read REG | write REG VALUE\n"
"                                one packet, with every pulse measured\n"
"  expert dmi (r REG | w REG VALUE)...\n"
"                                debug module registers\n"
"\n"
"  expert spi on [--mode 0-3] [--khz N] | expert spi off\n"
"                                SPI on the socket (Schnecke, Werkzeug), or the pins released\n"
"  expert spi xfer [--dev 0|1] [--keep] [--pulldown] [-r N] [HEX...]\n"
"                                one SPI transaction: write HEX, read N bytes;\n"
"                                --dev 1: the second device of an MMOD-D\n"
"  expert spi id [--dev 0|1]     the JEDEC ID (0x9F) of a memory\n"
"  expert spi bench [KB]         read KB from the memory: the link's speed\n"
"  expert i2c speed [KHZ]        show or set the Sechs bus clock (1-100)\n"
"\n"
"MMOD expert (docs/mmod.md):\n"
"  mmod widths [ADDR]            16 bytes read with 2, 3 and 4 address bytes\n"
"  mmod ... -t nor|fram|eeprom --size N [--addr-bytes 2|3|4] [--page N] [--sector N]\n"
"                                the profile of a device without an ID; or\n"
"                                --size, --addr-bytes, ... alone: correct a detection\n"
"  mmod ... --no-engine          transfers only, without the programmer's MMOD engine\n";

struct mphid hid;
struct mp_client cl;
int verbose;

static void usage(void)
{
	fputs(usage_text, stderr);
	exit(2);
}

static void usage_full(int expert)
{
	fputs(usage_text, stdout);
	if (expert) fputs(usage_expert, stdout);
	exit(0);
}

void die_status(const char *what, int st)
{
	fprintf(stderr, "machprog: %s: %s", what, mp_status_name(st));
	if (hid.gone) fprintf(stderr, ": the programmer was unplugged");
	else if (st == MP_E_TIMEOUT) fprintf(stderr, ": %s", mp_timeout_why(&cl));
	fprintf(stderr, "\n");
	if (verbose) print_client_stats();
	exit(1);
}

static int cmd(uint8_t c, const void *in, int inlen, void *out, int outmax, int *outlen,
               unsigned timeout_ms)
{
	return mp_cmd(&cl, c, in, inlen, out, outmax, outlen, timeout_ms);
}

static int get_info(uint8_t *info)
{
	int n = 0;
	int st = cmd(MP_CMD_INFO, NULL, 0, info, MP_PAYLOAD_MAX, &n, 2000);
	if (st == MP_ST_OK && n < MP_INFO_SWIO) return MP_ST_BAD_FRAME;
	return st;
}

void print_client_stats(void)
{
	printf("host:   %u commands, %u sets, %u gets, %u busy, %u resends, "
	       "%u set errors, %u get errors, %u bad replies, %u timeouts\n",
	       cl.st.cmds, cl.st.sets, cl.st.gets, cl.st.busy, cl.st.resends,
	       cl.st.set_errors, cl.st.get_errors, cl.st.bad_replies, cl.st.timeouts);
}

/* ---- boards and capabilities ---- */

static const char *board_name(uint8_t b)
{
	switch (b) {
	case MP_BOARD_WOLFSKRALLE_V0: return "Wolfskralle v0";
	case MP_BOARD_WOLFSKRALLE_V1: return "Wolfskralle v1";
	case MP_BOARD_SCHNECKE:       return "Schnecke";
	case MP_BOARD_WERKZEUG:       return "Werkzeug";
	default:                      return "unknown";
	}
}

/* what the board can do; a protocol 7 Wolfskralle says nothing: it can do
 * what a Wolfskralle v0 does */
static uint32_t info_caps(const uint8_t *i, int n)
{
	if (n >= MP_INFO_CAPS + 4) return mp_get32(i + MP_INFO_CAPS);
	return MP_CAP_TPOWER | MP_CAP_SWIO | MP_CAP_I2C;
}

static void print_caps(uint32_t caps)
{
	static const char *names[] = { "target power", "target reset", "SWIO", "Sechs/I2C",
	                               "SPI/MMOD", "UART", "button", "SWIO on pin A", "JTAG" };
	int first = 1;
	for (unsigned b = 0; b < sizeof(names) / sizeof(names[0]); b++) {
		if (!(caps & (1u << b))) continue;
		printf("%s%s", first ? "" : ", ", names[b]);
		first = 0;
	}
	printf("%s\n", first ? "nothing" : "");
}

static uint32_t board_caps;

/* stops with a clear message if the board cannot do what a command needs */
static void need(uint32_t cap, const char *what)
{
	if (board_caps & cap) return;
	uint8_t i[MP_PAYLOAD_MAX];
	memset(i, 0, sizeof(i));
	get_info(i);
	fprintf(stderr, "machprog: %s: the %s cannot do this\n", what,
	        i[MP_INFO_NAME] ? (char *)i + MP_INFO_NAME : "programmer");
	exit(2);
}

/* ---- commands ---- */

static int do_list(void)
{
	struct mphid_found f[16];
	int n = mphid_list(f, 16);
	for (int i = 0; i < n; i++)
		printf("%-14s %-24s serial %s\n", f[i].path, f[i].name, f[i].serial);
	if (!n) printf("no programmer found\n");
	return 0;
}

static int do_info(void)
{
	uint8_t i[MP_PAYLOAD_MAX];
	int n = 0;
	memset(i, 0, sizeof(i));
	int st = cmd(MP_CMD_INFO, NULL, 0, i, sizeof(i), &n, 2000);
	if (st == MP_ST_OK && n < MP_INFO_SWIO) st = MP_ST_BAD_FRAME;
	if (st) die_status("info", st);
	uint32_t caps = info_caps(i, n);
	uint16_t fw = mp_get16(i + MP_INFO_FW);
	uint32_t up = mp_get32(i + MP_INFO_UPTIME);
	static const char *leds[] = { "off", "on", "auto", "blink" };
	printf("device:      %s, %s\n", (char *)i + MP_INFO_NAME, hid.path);
	printf("board:       %s\n", board_name(i[MP_INFO_BOARD]));
	printf("firmware:    %u.%u (protocol %u)\n", fw >> 8, fw & 0xff, i[MP_INFO_PROTO]);
	printf("uptime:      %u.%03u s\n", up / 1000, up % 1000);
	if (mp_get16(i + MP_INFO_VDD)) printf("supply:      %u mV\n", mp_get16(i + MP_INFO_VDD));
	else printf("supply:      not measured\n");
	printf("target:      power %s%s\n", i[MP_INFO_TPOWER] ? "on" : "off",
	       caps & MP_CAP_TPOWER ? "" : " (always)");
	printf("led:         %s\n", i[MP_INFO_LED] <= 3 ? leds[i[MP_INFO_LED]] : "?");
	if (caps & MP_CAP_SWIO) printf("swio:        %s\n", i[MP_INFO_SWIO] ? "on" : "off");
	printf("can do:      ");
	print_caps(caps);
	if (caps & MP_CAP_I2C && n > MP_INFO_I2C_KHZ)
		printf("sechs bus:   about %u kHz\n", i[MP_INFO_I2C_KHZ]);
	if (caps & MP_CAP_BUTTON)
		printf("button:      %s\n", i[MP_INFO_BUTTON] ? "pressed" : "released");
	if (n >= MP_INFO_RESET + 1) {
		static const char *why[] = { "power-on", "reset pin or debugger", "software",
		                             "WATCHDOG (the firmware hung: please report)", "other" };
		uint8_t r = i[MP_INFO_RESET];
		printf("started by:  %s\n", r <= 4 ? why[r] : "?");
	}
	printf("commands:    %u executed, %u repeats answered, %u bad, %u rejected while busy\n",
	       mp_get32(i + MP_INFO_CMDS), mp_get32(i + MP_INFO_DUPS),
	       mp_get32(i + MP_INFO_BAD), mp_get32(i + MP_INFO_REJECTED));
	if (i[MP_INFO_PROTO] != MP_PROTO_VERSION)
		printf("warning: protocol %u, this machprog speaks %u\n",
		       i[MP_INFO_PROTO], MP_PROTO_VERSION);
	return 0;
}

static int power(int op, unsigned mon_ms, int quiet)
{
	uint8_t in[3], out[MP_PAYLOAD_MAX];
	int n = 0;
	in[0] = (uint8_t)op;
	mp_put16(in + 1, (uint16_t)mon_ms);
	int st = cmd(MP_CMD_POWER, in, 3, out, sizeof(out), &n, 2000 + mon_ms);
	if (st) die_status("power", st);
	if (n < MP_PWR_LEN) die_status("power", MP_ST_BAD_FRAME);
	if (!quiet || verbose) {
		printf("target power %s, supply %u mV", out[MP_PWR_STATE] ? "on" : "off",
		       mp_get16(out + MP_PWR_VDD_BEFORE));
		if (mp_get16(out + MP_PWR_SAMPLES))
			printf(" before; then for %u ms: lowest %u mV, average %u mV (%u samples)",
			       mon_ms, mp_get16(out + MP_PWR_VDD_MIN), mp_get16(out + MP_PWR_VDD_AVG),
			       mp_get16(out + MP_PWR_SAMPLES));
		printf("\n");
	}
	return 0;
}

static int do_power(int argc, char **argv, unsigned mon_ms)
{
	int op = MP_POWER_QUERY;
	if (argc > 0) {
		if (!strcmp(argv[0], "on")) op = MP_POWER_ON;
		else if (!strcmp(argv[0], "off")) op = MP_POWER_OFF;
		else if (!strcmp(argv[0], "status")) op = MP_POWER_QUERY;
		else usage();
	}
	if (mon_ms > MP_POWER_MON_MAX_MS) {
		fprintf(stderr, "machprog: -m: at most %u ms\n", MP_POWER_MON_MAX_MS);
		return 2;
	}
	return power(op, mon_ms, 0);
}

static int do_led(int argc, char **argv)
{
	if (argc < 1) usage();
	uint8_t m;
	if (!strcmp(argv[0], "off")) m = MP_LED_OFF;
	else if (!strcmp(argv[0], "on")) m = MP_LED_ON;
	else if (!strcmp(argv[0], "auto")) m = MP_LED_AUTO;
	else if (!strcmp(argv[0], "blink")) m = MP_LED_BLINK;
	else usage();
	int st = cmd(MP_CMD_LED, &m, 1, NULL, 0, NULL, 2000);
	if (st) die_status("led", st);
	return 0;
}

static double now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static int do_ping(int argc, char **argv, int len, unsigned wait_ms, unsigned cycle_every)
{
	unsigned count = argc > 0 ? (unsigned)strtoul(argv[0], NULL, 0) : 10;
	if (len > MP_PAYLOAD_MAX - 2 || wait_ms > MP_PING_DELAY_MAX) usage();

	uint8_t info0[MP_PAYLOAD_MAX], info1[MP_PAYLOAD_MAX];
	int st = get_info(info0);
	if (st) die_status("info", st);

	srand((unsigned)time(NULL));
	unsigned ok = 0, bad = 0, cycles = 0;
	double tmin = 1e9, tmax = 0, tsum = 0;
	uint64_t bytes = 0;
	double t0 = now_ms();

	for (unsigned i = 0; i < count; i++) {
		uint8_t in[MP_PAYLOAD_MAX], out[MP_PAYLOAD_MAX];
		int n = len >= 0 ? len : rand() % (MP_PAYLOAD_MAX - 1);
		mp_put16(in, (uint16_t)wait_ms);
		for (int k = 0; k < n; k++) in[2 + k] = (uint8_t)rand();
		int outlen = -1;
		double t = now_ms();
		st = cmd(MP_CMD_PING, in, n + 2, out, sizeof(out), &outlen, 2000 + wait_ms);
		t = now_ms() - t;
		if (st == MP_ST_OK && outlen == n && !memcmp(out, in + 2, n)) {
			ok++;
			bytes += 2 * (uint64_t)(n + 2);
		} else {
			bad++;
			fprintf(stderr, "ping %u: %s%s\n", i,
			        st ? mp_status_name(st) : "wrong data echoed",
			        hid.gone ? " (the programmer was unplugged)" : "");
			if (hid.gone) {
				print_client_stats();
				return 1;
			}
		}
		if (t < tmin) tmin = t;
		if (t > tmax) tmax = t;
		tsum += t;
		if (cycle_every && (i + 1) % cycle_every == 0) {
			power(MP_POWER_OFF, 20, 1);
			power(MP_POWER_ON, 50, 1);
			cycles++;
		}
		if (count >= 1000 && (i + 1) % (count / 10) == 0)
			fprintf(stderr, "  %u/%u, %u failed\n", i + 1, count, bad);
	}
	double total = now_ms() - t0;

	st = get_info(info1);
	if (st) die_status("info", st);

	unsigned done = ok + bad;
	printf("%u pings: %u ok, %u failed", done, ok, bad);
	if (cycles) printf(" (target power cycled %u times)", cycles);
	printf("\n");
	if (done)
		printf("round trip: min %.2f ms, average %.2f ms, max %.2f ms; "
		       "%.0f payload bytes/s\n", tmin, tsum / done, tmax,
		       total > 0 ? bytes * 1000.0 / total : 0.0);
	print_client_stats();
	printf("device: %u repeats answered, %u bad requests, %u rejected while busy "
	       "(during this run)\n",
	       mp_get32(info1 + MP_INFO_DUPS) - mp_get32(info0 + MP_INFO_DUPS),
	       mp_get32(info1 + MP_INFO_BAD) - mp_get32(info0 + MP_INFO_BAD),
	       mp_get32(info1 + MP_INFO_REJECTED) - mp_get32(info0 + MP_INFO_REJECTED));
	return bad ? 1 : 0;
}

/* ---- main ---- */

static int group_ch32(int argc, char **argv, int mode, int keep_halted, int force,
                      int check, const char *outfile)
{
	if (argc < 1) usage();
	need(MP_CAP_SWIO, "ch32");
	const char *c = argv[0];
	argc--; argv++;
	if (!strcmp(c, "id")) return do_id(mode, keep_halted);
	if (!strcmp(c, "flash")) return do_flash(argc, argv, mode, force, check);
	if (!strcmp(c, "verify")) return do_verify(argc, argv, mode);
	if (!strcmp(c, "read")) return do_read(argc, argv, mode, outfile, keep_halted);
	if (!strcmp(c, "crc")) return do_crc(argc, argv, mode, keep_halted);
	if (!strcmp(c, "resume")) return do_resume();
	usage();
	return 2;
}

static int group_expert(int argc, char **argv, int load, int apply,
                        const struct spi_opts *so)
{
	if (argc < 1) usage_full(1);
	const char *c = argv[0];
	if (!strcmp(c, "spi")) {
		need(MP_CAP_SPI, "expert spi");
		return do_spi(argc - 1, argv + 1, so);
	}
	if (!strcmp(c, "i2c") && argc >= 2 && !strcmp(argv[1], "speed")) {
		need(MP_CAP_I2C, "expert i2c");
		return do_i2c_speed(argc - 2, argv + 2);
	}
	if (!strcmp(c, "dmi")) {
		need(MP_CAP_SWIO, "expert dmi");
		return do_dmi(argc - 1, argv + 1);
	}
	if (!strcmp(c, "swio") && argc >= 2) {
		need(MP_CAP_SWIO, "expert swio");
		const char *s = argv[1];
		argc -= 2; argv += 2;
		if (!strcmp(s, "on") || !strcmp(s, "off")) return do_swio(1, (char **)&s);
		if (!strcmp(s, "timing")) return do_swio_timing(argc, argv);
		if (!strcmp(s, "test")) return do_swio_test(argc, argv, load);
		if (!strcmp(s, "scan")) return do_swio_scan(argc, argv, apply);
		if (!strcmp(s, "raw")) return do_swio_raw(argc, argv);
	}
	usage_full(1);
	return 2;
}

int main(int argc, char **argv)
{
	const char *sel = NULL;
	unsigned mon_ms = 0, wait_ms = 0, cycle_every = 0;
	int len = -1, load = 0, apply = 0, mode = 0, keep_halted = 0, force = 0;
	int check = 0, restart = 1, console = 1;
	uint8_t addr = 0;
	const char *outfile = NULL;
	char *args[160];
	int nargs = 0;
	struct spi_opts so = { 0, 0, 0, 0, 0, 0 };
	struct sechs_opts xo;
	memset(&xo, 0, sizeof(xo));
	struct mmod_opts mo;
	memset(&mo, 0, sizeof(mo));
	struct jtag_opts jo;
	memset(&jo, 0, sizeof(jo));
	struct msp430_opts po;
	memset(&po, 0, sizeof(po));
	po.settle_ms = -1;
	po.wait_s = -1;
	mo.dev = -1;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		int more = i + 1 < argc;
		if (!strcmp(a, "-p") && more) sel = argv[++i];
		else if (!strcmp(a, "-v")) verbose = 1;
		else if (!strcmp(a, "-m") && more) mon_ms = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(a, "-l") && more) len = atoi(argv[++i]);
		else if (!strcmp(a, "-w") && more) wait_ms = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(a, "--cycle") && more) cycle_every = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(a, "--load")) load = 1;
		else if (!strcmp(a, "--attach")) mode = (mode & MP_CN_MODE_SLOW) | 1;
		else if (!strcmp(a, "--restart")) mode = (mode & MP_CN_MODE_SLOW) | 2;
		else if (!strcmp(a, "--halt")) keep_halted = 1;
		else if (!strcmp(a, "--force")) force = 1;
		else if (!strcmp(a, "--check")) check = 1;
		else if (!strcmp(a, "--no-restart")) restart = 0;
		else if (!strcmp(a, "--no-console")) console = 0;
		else if (!strcmp(a, "-a") && more) {
			unsigned long v = strtoul(argv[++i], NULL, 0);
			if (v < 0x08 || v > 0x77) {
				fprintf(stderr, "machprog: -a: Sechs addresses are 0x08-0x77\n");
				return 2;
			}
			addr = (uint8_t)v;
		}
		else if (!strcmp(a, "--slow")) mode |= MP_CN_MODE_SLOW;
		else if (!strcmp(a, "--reset") && i > 1) args[nargs < 48 ? nargs++ : 47] = "reset";
		else if (!strcmp(a, "-o") && more) mo.outfile = outfile = argv[++i];
		else if (!strcmp(a, "--full")) mo.full = 1;
		else if (!strcmp(a, "--no-verify")) mo.no_verify = 1;
		else if (!strcmp(a, "--no-preserve")) mo.no_preserve = 1;
		else if (!strcmp(a, "--all")) mo.all = 1;
		else if (!strcmp(a, "--destructive")) mo.destructive = 1;
		else if (!strcmp(a, "--factory-loop")) mo.factory_loop = 1;
		else if (!strcmp(a, "--no-engine")) mo.no_engine = 1;
		else if (!strcmp(a, "--as") && more) xo.as = argv[++i];
		else if (!strcmp(a, "--run")) xo.run = 1;
		else if (!strcmp(a, "--blank")) po.blank = 1;
		else if (!strcmp(a, "--password") && more) po.password = argv[++i];
		else if (!strcmp(a, "--read-mode") && more) po.read_mode = argv[++i];
		else if (!strcmp(a, "--settle") && more) po.settle_ms = atoi(argv[++i]);
		else if (!strcmp(a, "--wait") && more) po.wait_s = atoi(argv[++i]);
		else if (!strcmp(a, "-y")) mo.yes = 1;
		else if (!strcmp(a, "-q")) mo.quiet = 1;
		else if (!strcmp(a, "--json")) mo.json = 1;
		else if (!strcmp(a, "--dry-run")) mo.dry_run = 1;
		else if (!strcmp(a, "-t") && more) {
			if (!(mo.type = mmod_type_arg(argv[++i]))) usage();
		} else if ((!strcmp(a, "--size") || !strcmp(a, "--page") || !strcmp(a, "--sector") ||
		            !strcmp(a, "--addr-bytes")) && more) {
			uint32_t v;
			if (parse_num(argv[++i], &v) || !v) usage();
			if (!strcmp(a, "--size")) mo.size = v;
			else if (!strcmp(a, "--page")) mo.page = v;
			else if (!strcmp(a, "--sector")) mo.sector = v;
			else if (v < 2 || v > 4) usage();
			else mo.addr_bytes = (int)v;
		}
		else if (!strcmp(a, "--apply")) apply = 1;
		else if (!strcmp(a, "--mode") && more) so.mode = atoi(argv[++i]) & 3;
		else if (!strcmp(a, "--khz") && more) mo.khz = so.khz = jo.khz = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(a, "--dev") && more) mo.dev = so.dev = atoi(argv[++i]) ? 1 : 0;
		else if (!strcmp(a, "--keep")) so.keep = 1;
		else if (!strcmp(a, "--pulldown")) so.pulldown = 1;
		else if (!strcmp(a, "-r") && more) so.rlen = atoi(argv[++i]);
		else if (!strcmp(a, "-h") || !strcmp(a, "--help")) usage_full(0);
		else if (!strcmp(a, "--help-expert")) usage_full(1);
		else if (a[0] == '-' && !(a[1] >= '0' && a[1] <= '9')) usage();
		else if (nargs < 160) args[nargs++] = argv[i];
	}
	if (!nargs) usage();
	if (!strcmp(args[0], "list")) return do_list();

	/* a path selects that device; anything else is a serial or a board */
	const char *path = sel && sel[0] == '/' ? sel : NULL;
	char err[200];
	const char *emu = getenv("MACHPROG_EMU");      /* the emulator (mpemu.h) */
	if (emu && emu[0]) {
		if (mpemu_open(&hid, emu, err, sizeof(err))) {
			fprintf(stderr, "machprog: %s\n", err);
			return 1;
		}
	} else if (mphid_open(&hid, path, path ? NULL : sel, err, sizeof(err))) {
		/* a programmer that is only in its bootloader can still be updated */
		char bl[300];
		if (!strcmp(args[0], "update") && nargs > 1 && mphid_find_bootloader(bl, sizeof(bl)))
			return do_update(NULL, NULL, args[1], force);
		fprintf(stderr, "machprog: %s\n", err);
		if (mphid_find_bootloader(bl, sizeof(bl)))
			fprintf(stderr, "machprog: a programmer is in its bootloader (%s): "
			        "machprog update FW.bin, or unplug and plug it in\n", bl);
		return 1;
	}
	struct mp_transport t;
	if (emu && emu[0]) mpemu_transport(&hid, &t);
	else mphid_transport(&hid, &t);
	mp_client_init(&cl, &t);

	uint8_t info[MP_PAYLOAD_MAX];
	int ilen = 0;
	memset(info, 0, sizeof(info));
	int st = cmd(MP_CMD_INFO, NULL, 0, info, sizeof(info), &ilen, 2000);
	if (st) die_status("info", st);
	board_caps = info_caps(info, ilen);

	const char *g = args[0];
	int r;
	if (!strcmp(g, "info")) r = do_info();
	else if (!strcmp(g, "led")) r = do_led(nargs - 1, args + 1);
	else if (!strcmp(g, "ping")) {
		if (cycle_every) need(MP_CAP_TPOWER, "ping --cycle");
		r = do_ping(nargs - 1, args + 1, len, wait_ms, cycle_every);
	} else if (!strcmp(g, "power")) {
		if (nargs > 1 && strcmp(args[1], "status")) need(MP_CAP_TPOWER, "power");
		r = do_power(nargs - 1, args + 1, mon_ms);
	} else if (!strcmp(g, "profile")) r = do_profile(nargs > 1 && !strcmp(args[1], "reset"));
	else if (info[MP_INFO_BOARD] == MP_BOARD_WERKZEUG &&
	         (!strcmp(g, "bootloader") || !strcmp(g, "update"))) {
		if (!strcmp(g, "update")) {
			fprintf(stderr, "machprog: update: the Werkzeug's firmware is a .uf2: copy it into "
			        "the Toolbelt drive's apps/ folder (or onto RPI-RP2, BOOT held while "
			        "plugging in): docs/boards/werkzeug.md\n");
			return 2;
		}
		/* the same report as the CH32 boards' bootloader entry; the
		 * Werkzeug restarts into the Toolbelt menu */
		uint8_t rb[8] = { 0xFD, 0x12, 0x34, 0xAA, 0xBB, 0xCC, 0xDD, 0x00 };
		t.set(t.ctx, rb, sizeof(rb));
		mphid_close(&hid);
		printf("the Werkzeug restarts into the Toolbelt menu (without Toolbelt: into "
		       "this firmware again)\n");
		return 0;
	}
	else if (!strcmp(g, "bootloader")) return do_bootloader(&hid);
	else if (!strcmp(g, "update")) {
		if (nargs < 2) usage();
		return do_update(&hid, (char *)info + MP_INFO_NAME, args[1], force);
	}
	else if (!strcmp(g, "sechs")) {
		need(MP_CAP_I2C, "sechs");
		if (restart && !(board_caps & MP_CAP_TPOWER) && nargs > 1 && !strcmp(args[1], "check")) {
			fprintf(stderr, "machprog: this programmer cannot switch the module's power: "
			        "checking the running module (--no-restart)\n");
			restart = 0;
		}
		xo.addr = addr;
		xo.restart = restart;
		xo.console = console;
		xo.outfile = outfile;
		xo.no_verify = mo.no_verify;
		xo.all = mo.all;
		xo.factory_loop = mo.factory_loop;
		xo.yes = mo.yes;
		xo.quiet = mo.quiet;
		xo.json = mo.json;
		xo.dry_run = mo.dry_run;
		r = do_sechs(nargs - 1, args + 1, &xo);
	} else if (!strcmp(g, "msp430")) {
		need(MP_CAP_I2C, "msp430");
		struct mp_i2c i2c;
		unsigned khz = ilen > MP_INFO_I2C_KHZ && info[MP_INFO_I2C_KHZ] ? info[MP_INFO_I2C_KHZ] : 10;
		sechsi2c_init(&i2c, &cl, khz);
		po.addr = addr;
		po.run = xo.run;
		po.no_verify = mo.no_verify;
		po.force = force;
		po.yes = mo.yes;
		po.quiet = mo.quiet;
		po.outfile = outfile;
		r = do_msp430(&i2c, nargs - 1, args + 1, &po);
	} else if (!strcmp(g, "selftest")) {
		r = do_selftest(mo.yes);
	} else if (!strcmp(g, "mmod")) {
		need(MP_CAP_SPI, "mmod");
		uint16_t fw = mp_get16(info + MP_INFO_FW);
		r = do_mmod(nargs - 1, args + 1, &mo, fw >= 0x000C);
	} else if (!strcmp(g, "jtag")) {
		need(MP_CAP_JTAG, "jtag");
		jo.quiet = mo.quiet;
		jo.json = mo.json;
		r = do_jtag(&cl, nargs - 1, args + 1, &jo);
	} else if (!strcmp(g, "ch32")) r = group_ch32(nargs - 1, args + 1, mode, keep_halted,
	                                             force, check, outfile);
	else if (!strcmp(g, "expert")) r = group_expert(nargs - 1, args + 1, load, apply, &so);
	else usage();

	if (verbose && strcmp(g, "ping") && strcmp(g, "ch32") && strcmp(g, "expert") &&
	    strcmp(g, "mmod") && strcmp(g, "jtag"))
		print_client_stats();
	mphid_close(&hid);
	return r;
}
