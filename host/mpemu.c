/*
 * mpemu: the programmer in an emulator, over TCP. See mpemu.h.
 *
 * Each request: [op u8][len u32][payload]; each reply: [len u32][payload].
 *   'S' a feature report (ID first)       -> [ok u8]
 *   'G' [id u8][len u16]                  -> the report (ID first)
 *   'W' [us u32]: run the emulator for us -> nothing
 *   'T'                                   -> [us u64] emulated time
 * Little-endian throughout.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <unistd.h>

#include "mpproto.h"
#include "mpemu.h"

static int full(int fd, void *buf, size_t n, int wr)
{
	uint8_t *p = buf;
	while (n) {
		ssize_t r = wr ? write(fd, p, n) : read(fd, p, n);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return -1;
		p += r;
		n -= (size_t)r;
	}
	return 0;
}

/* one exchange; the reply's length, or -1 */
static int xchg(struct mphid *h, uint8_t op, const void *in, uint32_t inlen, void *out, uint32_t outmax)
{
	uint8_t hdr[5] = { op, (uint8_t)inlen, (uint8_t)(inlen >> 8), (uint8_t)(inlen >> 16),
	                   (uint8_t)(inlen >> 24) };
	uint8_t rl[4];
	if (full(h->fd, hdr, 5, 1) || (inlen && full(h->fd, (void *)in, inlen, 1)) ||
	    full(h->fd, rl, 4, 0)) {
		h->gone = 1;
		return -1;
	}
	uint32_t n = rl[0] | rl[1] << 8 | rl[2] << 16 | (uint32_t)rl[3] << 24;
	uint8_t junk[256];
	uint32_t keep = n < outmax ? n : outmax;
	if (keep && full(h->fd, out, keep, 0)) { h->gone = 1; return -1; }
	for (uint32_t left = n - keep; left; ) {
		uint32_t k = left < sizeof(junk) ? left : sizeof(junk);
		if (full(h->fd, junk, k, 0)) { h->gone = 1; return -1; }
		left -= k;
	}
	return (int)keep;
}

int mpemu_open(struct mphid *h, const char *addr, char *err, int errlen)
{
	char host[256];
	const char *colon = strrchr(addr, ':');
	if (!colon || colon == addr || (size_t)(colon - addr) >= sizeof(host)) {
		snprintf(err, errlen, "MACHPROG_EMU=%s: HOST:PORT expected", addr);
		return -1;
	}
	memcpy(host, addr, (size_t)(colon - addr));
	host[colon - addr] = 0;
	struct addrinfo hints = { 0 }, *ai = NULL;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, colon + 1, &hints, &ai) || !ai) {
		snprintf(err, errlen, "MACHPROG_EMU=%s: unknown address", addr);
		return -1;
	}
	h->fd = socket(ai->ai_family, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (h->fd < 0 || connect(h->fd, ai->ai_addr, ai->ai_addrlen) < 0) {
		snprintf(err, errlen, "MACHPROG_EMU=%s: %s (is the emulator running?)", addr, strerror(errno));
		if (h->fd >= 0) close(h->fd);
		h->fd = -1;
		freeaddrinfo(ai);
		return -1;
	}
	freeaddrinfo(ai);
	int one = 1;
	setsockopt(h->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	h->gone = 0;
	snprintf(h->path, sizeof(h->path), "emu:%s", addr);
	return 0;
}

static int emu_set(void *ctx, const uint8_t *buf, int len)
{
	uint8_t ok = 0;
	int n = xchg(ctx, 'S', buf, (uint32_t)len, &ok, 1);
	return n == 1 && ok ? 0 : -1;
}

static int emu_get(void *ctx, uint8_t *buf, int len)
{
	uint8_t req[3] = { MP_REPORT_ID, (uint8_t)len, (uint8_t)(len >> 8) };
	return xchg(ctx, 'G', req, 3, buf, (uint32_t)len);
}

static void emu_sleep(void *ctx, unsigned us)
{
	uint8_t req[4] = { (uint8_t)us, (uint8_t)(us >> 8), (uint8_t)(us >> 16), (uint8_t)(us >> 24) };
	xchg(ctx, 'W', req, 4, NULL, 0);
}

static uint64_t emu_now(void *ctx)
{
	uint8_t t[8] = { 0 };
	if (xchg(ctx, 'T', NULL, 0, t, 8) != 8) return 0;
	uint64_t v = 0;
	for (int i = 7; i >= 0; i--) v = v << 8 | t[i];
	return v;
}

void mpemu_transport(struct mphid *h, struct mp_transport *t)
{
	t->set = emu_set;
	t->get = emu_get;
	t->sleep_us = emu_sleep;
	t->now_us = emu_now;
	t->ctx = h;
}
