/*
 * jtagcmd: `machprog jtag ...`. See jtagcmd.h and docs/jtag.md.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "mpproto.h"
#include "mpclient.h"
#include "jtagbus.h"
#include "jtag.h"
#include "svf.h"
#include "jtagcmd.h"

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static const char *jtag_err(int e)
{
	switch (e) {
	case MP_JTAG_E_IO:     return "the programmer did not answer as it should";
	case MP_JTAG_E_OFF:    return "JTAG is off on the programmer";
	case MP_JTAG_E_RANGE:  return "an argument the programmer cannot do";
	case JTAG_E_STATE:     return "not a state this can end in";
	case JTAG_E_NOCHAIN:   return "no JTAG chain (TDO stuck: nothing connected, "
	                              "no target power, or TDI/TDO swapped)";
	case JTAG_E_TOOMANY:   return "more devices than machprog handles (32)";
	case SVF_E_SYNTAX:     return "a statement machprog cannot read";
	case SVF_E_UNSUP:      return "a statement machprog does not support";
	case SVF_E_TOOLONG:    return "a scan or wait too long";
	case SVF_E_TDO:        return "TDO did not match";
	default:               return "error";
	}
}

static int port_on(struct mp_client *cl, unsigned khz, unsigned *got)
{
	int st = jtagbus_on(cl, khz, got);
	if (st) {
		fprintf(stderr, "machprog: jtag: %s\n",
		        st == MP_ST_BAD_CMD ? "this programmer has no JTAG" : mp_status_name(st));
		return -1;
	}
	return 0;
}

static void link_error(const struct jtagbus *jb)
{
	if (jb->last_status) fprintf(stderr, "machprog: jtag: link: %s\n", mp_status_name(jb->last_status));
	if (jb->last_result) fprintf(stderr, "machprog: jtag: result %d\n", jb->last_result);
}

static int scan(struct mp_client *cl, const struct jtag_opts *o)
{
	unsigned got;
	if (port_on(cl, o->khz, &got)) return 1;
	struct jtagbus jb;
	struct mp_jtag bus;
	struct jtag j;
	jtagbus_init(&jb, &bus, cl, got);
	jtag_init(&j, &bus);
	struct jtag_dev d[32];
	int n = 0, irt = 0;
	int e = jtag_chain(&j, d, 32, &n, &irt);
	jtagbus_off(cl);
	if (e) {
		fprintf(stderr, "machprog: jtag scan: %s\n", jtag_err(e));
		if (e == MP_JTAG_E_IO) link_error(&jb);
		return 1;
	}
	if (o->json) {
		printf("{\"khz\":%u,\"ir_total\":%d,\"devices\":[", got, irt);
		for (int i = 0; i < n; i++) {
			const char *v = d[i].idcode ? jtag_vendor(d[i].idcode) : NULL;
			printf("%s{\"idcode\":\"0x%08x\",\"irlen\":%d,\"vendor\":%s%s%s,\"part\":%s%s%s}",
			       i ? "," : "", d[i].idcode, d[i].irlen,
			       v ? "\"" : "", v ? v : "null", v ? "\"" : "",
			       d[i].part ? "\"" : "", d[i].part ? d[i].part->name : "null",
			       d[i].part ? "\"" : "");
		}
		printf("]}\n");
		return 0;
	}
	printf("JTAG at %u kHz: %d device%s, IR %d bits in all (nearest TDO first)\n",
	       got, n, n == 1 ? "" : "s", irt);
	for (int i = 0; i < n; i++) {
		if (!d[i].idcode) {
			printf("  %d: no IDCODE (BYPASS after reset)\n", i);
			continue;
		}
		const char *v = jtag_vendor(d[i].idcode);
		printf("  %d: 0x%08x  %-8s %-14s", i, d[i].idcode, v ? v : "?",
		       d[i].part ? d[i].part->name : "(unknown part)");
		if (d[i].irlen) printf(" IR %d", d[i].irlen);
		printf("\n");
	}
	return 0;
}

static int prog_shown;
static double prog_last;

static void progress(void *ctx, size_t done, size_t total)
{
	(void)ctx;
	double t = now_s();
	if (t - prog_last < 0.2 && done < total) return;
	prog_last = t;
	fprintf(stderr, "\r  svf %3u%%", (unsigned)(total ? done * 100 / total : 100));
	prog_shown = 1;
}

static int svf_file(struct mp_client *cl, const char *path, const struct jtag_opts *o)
{
	FILE *f = fopen(path, "rb");
	if (!f) { perror(path); return 1; }
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len < 0 || len > 512L * 1024 * 1024) { fprintf(stderr, "machprog: %s: too big\n", path); fclose(f); return 1; }
	char *text = malloc((size_t)len + 1);
	if (!text || fread(text, 1, (size_t)len, f) != (size_t)len) {
		fprintf(stderr, "machprog: %s: cannot read\n", path);
		fclose(f);
		free(text);
		return 1;
	}
	fclose(f);
	/* no scan has more bits than 4 per character of the file (plus a
	 * header and trailer) */
	uint32_t max_bits = (uint32_t)len * 4 + 4 * SVF_HT_MAX + 64;
	void *ws = malloc(svf_workspace(max_bits));
	if (!ws) { fprintf(stderr, "machprog: out of memory\n"); free(text); return 1; }

	unsigned got;
	if (port_on(cl, o->khz, &got)) { free(text); free(ws); return 1; }
	struct jtagbus jb;
	struct mp_jtag bus;
	struct jtag j;
	struct svf s;
	jtagbus_init(&jb, &bus, cl, got);
	jtag_init(&j, &bus);
	svf_init(&s, &j, ws, max_bits);
	if (!o->quiet && isatty(2)) s.progress = progress;

	double t0 = now_s();
	int e = jtag_reset(&j);
	if (!e) e = svf_run(&s, text, (size_t)len);
	double dt = now_s() - t0;
	if (prog_shown) fprintf(stderr, "\r%20s\r", "");
	jtagbus_off(cl);

	if (e) {
		fprintf(stderr, "machprog: %s:%u: %s (%s)\n", path, s.line,
		        s.why ? s.why : jtag_err(e), jtag_err(e));
		if (e == SVF_E_TDO)
			fprintf(stderr, "machprog: bit %u of the scan: read %d, expected %d\n",
			        s.fail_bit, s.fail_got, s.fail_want);
		if (e == MP_JTAG_E_IO || e == MP_JTAG_E_OFF) link_error(&jb);
		free(text);
		free(ws);
		return 1;
	}
	printf("%s: done in %.1f s: %u statements, %u scans (%llu bits, %u checked), "
	       "%llu idle cycles at %u kHz\n", path, dt, s.statements, s.scans,
	       (unsigned long long)s.scan_bits, s.compares, (unsigned long long)s.run_cycles, got);
	free(text);
	free(ws);
	return 0;
}

static int reset(struct mp_client *cl, const struct jtag_opts *o)
{
	unsigned got;
	if (port_on(cl, o->khz, &got)) return 1;
	struct jtagbus jb;
	struct mp_jtag bus;
	struct jtag j;
	jtagbus_init(&jb, &bus, cl, got);
	jtag_init(&j, &bus);
	int e = jtag_reset(&j);
	jtagbus_off(cl);
	if (e) {
		fprintf(stderr, "machprog: jtag reset: %s\n", jtag_err(e));
		link_error(&jb);
		return 1;
	}
	printf("TAP reset (Test-Logic-Reset, then Run-Test/Idle)\n");
	return 0;
}

int do_jtag(struct mp_client *cl, int argc, char **argv, const struct jtag_opts *opts)
{
	struct jtag_opts o = *opts;
	if (!o.khz) o.khz = JTAG_KHZ_DEFAULT;
	if (argc >= 1 && !strcmp(argv[0], "scan")) return scan(cl, &o);
	if (argc >= 2 && !strcmp(argv[0], "svf")) return svf_file(cl, argv[1], &o);
	if (argc >= 1 && !strcmp(argv[0], "reset")) return reset(cl, &o);
	if (argc >= 1 && !strcmp(argv[0], "off")) {
		int st = jtagbus_off(cl);
		if (st) { fprintf(stderr, "machprog: jtag: %s\n", mp_status_name(st)); return 1; }
		printf("JTAG off: its pins are inputs\n");
		return 0;
	}
	fprintf(stderr, "usage: machprog jtag scan | svf FILE.svf | reset | off  [--khz N]\n");
	return 2;
}
