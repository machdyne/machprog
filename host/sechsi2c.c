/*
 * sechsi2c: bus/mp_i2c.h over a programmer's I2C commands (I2C, I2C_SCAN;
 * docs/protocol.md), for core/sechs and the Sechs master. See sechsi2c.h.
 */

#include <string.h>
#include <time.h>
#include "mpproto.h"
#include "sxcheck.h"
#include "sechsi2c.h"

static int xfer(void *ctx, uint8_t addr, const uint8_t *w, uint32_t wn, uint8_t *r,
                uint32_t rn)
{
	struct mp_client *cl = ctx;
	if (wn > MP_PAYLOAD_MAX - 2 || rn > MP_I2C_MAX) return MP_I2C_R_IO;
	int k = sx_xfer(cl, addr, w, (int)wn, r, (int)rn);
	if (k == SX_E_POWER) return MP_I2C_R_POWER;
	if (k < 0) return MP_I2C_R_IO;
	return k;
}

static int scan(void *ctx, uint8_t map[16])
{
	struct mp_client *cl = ctx;
	uint8_t out[32];
	int n = 0;
	int st = mp_cmd(cl, MP_CMD_I2C_SCAN, NULL, 0, out, sizeof(out), &n, 5000);
	if (st == MP_ST_NO_POWER) return MP_I2C_R_POWER;
	if (st || n < 17) return MP_I2C_R_IO;
	if (out[0]) return out[0];
	memcpy(map, out + 1, 16);
	return MP_I2C_R_OK;
}

static uint32_t now_ms(void *ctx)
{
	(void)ctx;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000);
}

static void idle(void *ctx)
{
	(void)ctx;
	struct timespec ts = { 0, 1000000L };
	nanosleep(&ts, NULL);
}

void sechsi2c_init(struct mp_i2c *b, struct mp_client *cl, unsigned khz)
{
	memset(b, 0, sizeof(*b));
	b->ctx = cl;
	b->xfer = xfer;
	b->scan = scan;
	b->now_ms = now_ms;
	b->idle = idle;
	b->max_xfer = MP_I2C_MAX;
	b->khz = (uint16_t)khz;
}
