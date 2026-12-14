/*
 * bootcmd: the programmer's own firmware: restart into the USB
 * bootloader, and update the firmware through it. See docs/bootloader.md.
 *
 * The bootloader is rv003usb's (1209:B003); the flashing itself is done
 * by minichlink (ch32fun), which knows its protocol: machprog checks the
 * image, puts the programmer into the bootloader, runs minichlink and
 * waits for the programmer to come back.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "mpproto.h"
#include "mphid.h"
#include "bootcmd.h"

extern char **environ;

static void sleep_ms(unsigned ms) { usleep(ms * 1000u); }

/* waits up to ms for the bootloader; 1 if it is there */
static int wait_bootloader(unsigned ms, char *path, int pathlen)
{
	for (unsigned t = 0; t <= ms; t += 100) {
		if (mphid_find_bootloader(path, pathlen)) return 1;
		sleep_ms(100);
	}
	return 0;
}

int do_bootloader(struct mphid *h)
{
	char path[300];
	mphid_reboot_bootloader(h);
	mphid_close(h);
	if (!wait_bootloader(5000, path, sizeof(path))) {
		fprintf(stderr, "machprog: no bootloader appeared: is it installed "
		        "(docs/bootloader.md)? Unplug and plug in the programmer.\n");
		return 1;
	}
	printf("in the bootloader: %s (1209:b003)\n", path);
	return 0;
}

/* name as the USB string descriptor holds it: UTF-16LE */
static int image_names(const uint8_t *img, size_t len, const char *name)
{
	size_t n = strlen(name);
	if (!n || 2 * n > len) return 0;
	for (size_t i = 0; i + 2 * n <= len; i++) {
		size_t k = 0;
		while (k < n && img[i + 2 * k] == (uint8_t)name[k] && img[i + 2 * k + 1] == 0) k++;
		if (k == n) return 1;
	}
	return 0;
}

static const char *const boards[] = { MP_PRODUCT_NAMES };

/* which board an image was built for, or NULL */
static const char *image_board(const uint8_t *img, size_t len)
{
	for (unsigned i = 0; i < sizeof(boards) / sizeof(boards[0]); i++)
		if (image_names(img, len, boards[i])) return boards[i];
	return NULL;
}

static int run_minichlink(const char *file)
{
	const char *mcl = getenv("MINICHLINK");
	if (!mcl || !*mcl) mcl = "minichlink";
	char *argv[] = { (char *)mcl, "-C", "b003boot", "-w", (char *)file, "flash", "-b", NULL };
	pid_t pid;
	int r = posix_spawnp(&pid, mcl, NULL, NULL, argv, environ);
	if (r) {
		fprintf(stderr, "machprog: %s: %s (install minichlink from ch32fun, or set "
		        "MINICHLINK; docs/bootloader.md)\n", mcl, strerror(r));
		return -1;
	}
	int st;
	if (waitpid(pid, &st, 0) < 0) return -1;
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

int do_update(struct mphid *h, const char *board, const char *file, int force)
{
	FILE *f = fopen(file, "rb");
	if (!f) {
		fprintf(stderr, "machprog: %s: %s\n", file, strerror(errno));
		return 2;
	}
	static uint8_t img[20000];
	size_t len = fread(img, 1, sizeof(img), f);
	fclose(f);
	if (!len || len > 16384) {
		fprintf(stderr, "machprog: %s: %zu bytes: not a CH32V003 firmware (at most 16 KB)\n",
		        file, len);
		return 2;
	}
	const char *for_board = image_board(img, len);
	if (!force) {
		if (!for_board) {
			fprintf(stderr, "machprog: %s is not a machprog firmware (no board name in it); "
			        "--force writes it anyway\n", file);
			return 2;
		}
		if (!board) {
			fprintf(stderr, "machprog: only the bootloader is attached, so its board is "
			        "unknown: this image is for the %s; --force writes it\n", for_board);
			return 2;
		}
		if (strcmp(board, for_board)) {
			fprintf(stderr, "machprog: %s is for the %s, this is a %s; --force writes it "
			        "anyway\n", file, for_board, board);
			return 2;
		}
	}

	char path[300];
	if (h) {
		printf("restarting the %s into its bootloader\n", board ? board : "programmer");
		mphid_reboot_bootloader(h);
		mphid_close(h);
	}
	if (!wait_bootloader(5000, path, sizeof(path))) {
		fprintf(stderr, "machprog: no bootloader appeared: is it installed "
		        "(docs/bootloader.md)? Unplug and plug in the programmer.\n");
		return 1;
	}
	printf("writing %s (%zu bytes) with minichlink\n", file, len);
	int r = run_minichlink(file);
	if (r) {
		fprintf(stderr, "machprog: minichlink failed (%d): the programmer stays in its "
		        "bootloader; run the update again\n", r);
		return 1;
	}

	/* the new firmware enumerates */
	for (unsigned t = 0; t <= 8000; t += 100) {
		struct mphid_found fd[16];
		int n = mphid_list(fd, 16);
		for (int i = 0; i < n; i++) {
			if (!for_board || strstr(fd[i].name, for_board)) {
				printf("updated: %s, serial %s\n", fd[i].name, fd[i].serial);
				return 0;
			}
		}
		sleep_ms(100);
	}
	fprintf(stderr, "machprog: written, but the programmer did not come back: unplug "
	        "and plug it in\n");
	return 1;
}
