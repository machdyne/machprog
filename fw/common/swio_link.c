/*
 * swio_link: the SWIO link test (SWIO_TEST): writes and reads back the
 * debug module's DATA0, with the pulse statistics of every packet.
 * Portable: it needs only swio.h (each board's swio.c).
 */

#include "mpproto.h"
#include "swio.h"
#include "ch32dbg.h"

/* The link alone, as machdyne/basic's ch32_link_test: enable the chip's
 * debug output, then write and read back DATA0 n times. The chip keeps
 * running. Also measures every pulse. */
void swio_link_test(uint32_t n, uint8_t *out)
{
	struct swio_stats st;
	uint32_t cfgr = 0, errors = 0, incomplete = 0, want0 = 0, got0 = 0, i;

	swio_stats_init(&st);
	for (i = 0; i < 2; i++) {
		swio_write(DM_SHDWCFGR, DM_CFG_KEY);
		swio_write(DM_CFGR, DM_CFG_KEY);
	}
	swio_write(DM_DMCONTROL, 0x00000001u);      /* debug module on, no halt */
	swio_write(DM_DMCONTROL, 0x00000001u);

	int chip = !swio_read(DM_CFGR, &cfgr) && (cfgr & 0xFFFF0000u) == 0x5AA50000u;

	for (i = 0; chip && i < n; i++) {
		uint32_t want = 0xA5A50000u ^ (i * 0x9E3779B9u), got = 0;
		int bad = 0;
		if (swio_write(DM_DATA0, want)) {
			bad = 1;
			incomplete++;
		} else {
			swio_stats_add(&st, swio_cap, 1, DM_DATA0, want);
		}
		if (swio_read(DM_DATA0, &got)) {
			bad = 1;
			incomplete++;
		} else {
			swio_stats_add(&st, swio_cap, 0, DM_DATA0, want);
			if (got != want) bad = 1;
		}
		if (bad) {
			if (!errors) { want0 = want; got0 = got; }
			errors++;
		}
	}

	out[MP_LT_RESULT] = chip ? 0 : 1;
	mp_put32(out + MP_LT_CFGR, cfgr);
	mp_put32(out + MP_LT_DONE, i);
	mp_put32(out + MP_LT_ERRORS, errors);
	mp_put32(out + MP_LT_INCOMPLETE, incomplete);
	mp_put32(out + MP_LT_BAD_WANT, want0);
	mp_put32(out + MP_LT_BAD_GOT, got0);
	for (int k = 0; k < SWS_KINDS; k++) {
		out[MP_LT_W1 + 2 * k] = st.min[k];
		out[MP_LT_W1 + 2 * k + 1] = st.max[k];
	}
}
