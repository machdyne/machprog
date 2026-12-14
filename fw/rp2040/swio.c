/*
 * swio: SWIO for the Werkzeug, by bit-banging, ported from Machdyne
 * BASIC's Werkzeug programmer (machdyne/basic targets/werkzeug/swio.c,
 * timing measured on an LS10, 2026-10-04), behind fw/common/swio.h so
 * that the CH32 debug and programming code (ch32dbg.c, dbgcmds.c) runs
 * unchanged.
 *
 * The line (header pin 1, GPIO0) is driven high between bits and pulled
 * low for each bit; inside a read bit it is released, so the chip can
 * hold it low for a 0. The internal pull-up is enough. Runs on core 1
 * from RAM, with core 1's interrupts off for each packet, timed in CPU
 * cycles.
 *
 * The timing in the protocol's units (MP_TM_*, ticks of 1/48 us):
 *   PERIOD - ZERO  the gap after each pulse (line high)
 *   ONE_OD         the low time of a 1 (ONE_PP is kept but not used)
 *   ZERO           the low time of a 0
 *   READ           the low time that starts a read bit
 *   THRESH         the moment a read bit is sampled, from its falling edge
 *   MODE           0: the line driven high between bits; 1: released
 *                  (pulled up) except while pushing an edge
 *   STOP_US        the line high after each packet
 * The defaults are BASIC's: a 1 of 180 ns, a 0 of 900 ns, a gap and a
 * sample delay of 150 ns, 4 us between packets.
 *
 * The captures (SWIO_RAW, the link test statistics): written bits report
 * their low time as set; a read bit, when the line was high again: at
 * the release for a 1, measured for a 0, both counted from the falling
 * edge (SysTick, in CPU cycles).
 */

#include <string.h>
#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "hardware/clocks.h"
#include "hardware/structs/sio.h"
#include "hardware/structs/systick.h"
#include "board.h"
#include "swio.h"

uint8_t swio_tm[MP_TM_LEN] = { 50, 9, 9, 43, 9, 16, 0, 4 };
uint8_t swio_cap[48];
uint8_t swio_ncap;
uint32_t swio_packets, swio_bad;

#define MASK (1u << PIN_SWIO)

static int is_on;
static uint32_t c_one, c_zero, c_gap, c_read, c_sample, c_timeout, mhz;

static uint32_t cyc(uint32_t ticks) { return ticks * mhz / 48; }

static void timing_cycles(void)
{
	mhz = clock_get_hz(clk_sys) / 1000000;
	c_one = cyc(swio_tm[MP_TM_ONE_OD]);
	c_zero = cyc(swio_tm[MP_TM_ZERO]);
	c_gap = cyc(swio_tm[MP_TM_PERIOD] - swio_tm[MP_TM_ZERO]);
	c_read = cyc(swio_tm[MP_TM_READ]);
	c_sample = cyc(swio_tm[MP_TM_THRESH] - swio_tm[MP_TM_READ]);
	c_timeout = cyc(240);           /* a read bit low for 5 us: nobody let go */
}

int swio_set_timing(const uint8_t *t)
{
	uint8_t p = t[MP_TM_PERIOD], z = t[MP_TM_ZERO];
	if (p < 20 || p > 250) return -1;
	if (!t[MP_TM_ONE_OD] || !t[MP_TM_ONE_PP] || !t[MP_TM_READ]) return -1;
	if (t[MP_TM_ONE_OD] >= z || t[MP_TM_ONE_PP] >= z || t[MP_TM_READ] >= z) return -1;
	if (z > p - 2) return -1;
	if (t[MP_TM_THRESH] <= t[MP_TM_READ] || t[MP_TM_THRESH] >= p) return -1;
	if (t[MP_TM_MODE] > 1) return -1;
	if (!t[MP_TM_STOP_US] || t[MP_TM_STOP_US] > 200) return -1;
	memcpy(swio_tm, t, MP_TM_LEN);
	timing_cycles();
	return 0;
}

void swio_on(void)
{
	if (is_on) return;
	timing_cycles();
	/* SysTick on this core: a free-running cycle counter for the captures */
	systick_hw->rvr = 0x00ffffff;
	systick_hw->cvr = 0;
	systick_hw->csr = 0x5;          /* on, the processor clock, no interrupt */
	gpio_init(PIN_SWIO);
	gpio_set_pulls(PIN_SWIO, true, false);
	gpio_set_drive_strength(PIN_SWIO, GPIO_DRIVE_STRENGTH_12MA);
	gpio_set_slew_rate(PIN_SWIO, GPIO_SLEW_RATE_FAST);
	gpio_put(PIN_SWIO, 1);
	gpio_set_dir(PIN_SWIO, swio_tm[MP_TM_MODE] == 0);
	busy_wait_us(100);              /* the line high for a moment */
	is_on = 1;
}

void swio_off(void)
{
	if (!is_on) return;
	gpio_init(PIN_SWIO);            /* an input again */
	gpio_set_pulls(PIN_SWIO, false, false);
	is_on = 0;
}

int swio_is_on(void) { return is_on; }

static inline void __not_in_flash_func(drive_low)(void)
{
	sio_hw->gpio_clr = MASK;
	sio_hw->gpio_oe_set = MASK;
}

static inline void __not_in_flash_func(end_pulse)(int mode)
{
	sio_hw->gpio_set = MASK;
	sio_hw->gpio_oe_set = MASK;
	if (mode) {
		busy_wait_at_least_cycles(3);
		sio_hw->gpio_oe_clr = MASK;
	}
}

static inline uint32_t elapsed(uint32_t t0)
{
	return (t0 - systick_hw->cvr) & 0x00ffffff;     /* SysTick counts down */
}

static uint8_t to_ticks(uint32_t cycles)
{
	uint32_t t = cycles * 48 / mhz;
	return t > 255 ? 255 : (uint8_t)t;
}

/* one packet: 9 header bits, then 32 written bits or 32 read bits.
 * 0, or -1 if a read bit stayed low (no chip, or a line held low) */
static int __not_in_flash_func(packet)(int write, uint8_t reg, uint32_t val, uint32_t *rd)
{
	uint64_t bits = ((uint64_t)1 << 40) | ((uint64_t)(reg & 0x7f) << 33) |
	                ((uint64_t)(write ? 1 : 0) << 32) | val;
	int mode = swio_tm[MP_TM_MODE], ok = 1;
	uint8_t c1 = swio_tm[MP_TM_ONE_OD], c0 = swio_tm[MP_TM_ZERO];
	uint32_t v = 0, n = write ? SWIO_BITS : SWIO_HDR_BITS;

	swio_ncap = 0;
	uint32_t ints = save_and_disable_interrupts();
	for (int i = SWIO_BITS - 1; i >= SWIO_BITS - (int)n; i--) {
		int b = (bits >> i) & 1;
		drive_low();
		busy_wait_at_least_cycles(b ? c_one : c_zero);
		end_pulse(mode);
		busy_wait_at_least_cycles(c_gap);
		swio_cap[swio_ncap++] = b ? c1 : c0;
	}
	for (int i = 0; !write && i < 32; i++) {
		uint32_t t0 = systick_hw->cvr;
		drive_low();
		busy_wait_at_least_cycles(c_read);
		uint32_t t_rel = elapsed(t0);
		sio_hw->gpio_set = MASK;            /* high, then let go: the chip */
		sio_hw->gpio_oe_clr = MASK;         /* may now hold the line low */
		busy_wait_at_least_cycles(c_sample);
		int b = (sio_hw->gpio_in & MASK) ? 1 : 0;
		uint32_t t;
		while (!(sio_hw->gpio_in & MASK) && elapsed(t0) < c_timeout) ;
		t = elapsed(t0);
		if (!(sio_hw->gpio_in & MASK)) { ok = 0; break; }
		end_pulse(mode);
		busy_wait_at_least_cycles(c_gap);
		uint8_t c = b ? to_ticks(t_rel) : to_ticks(t);
		if (!b && c < swio_tm[MP_TM_THRESH]) c = swio_tm[MP_TM_THRESH];    /* rounding */
		swio_cap[swio_ncap++] = c;
		v = (v << 1) | (uint32_t)b;
	}
	restore_interrupts(ints);
	if (!ok) end_pulse(mode);
	busy_wait_us(swio_tm[MP_TM_STOP_US]);
	swio_packets++;
	if (!ok) { swio_bad++; return -1; }
	if (rd) *rd = v;
	return 0;
}

int swio_write(uint8_t reg, uint32_t val)
{
	return packet(1, reg, val, NULL);
}

int swio_read(uint8_t reg, uint32_t *val)
{
	return packet(0, reg, 0, val);
}
