/*
 * mphid: the programmer through Linux hidraw.
 */

#ifndef MPHID_H
#define MPHID_H

#include "mpclient.h"

struct mphid {
	int fd;
	int gone;               /* the device disappeared (unplugged) */
	char path[300];
};

struct mphid_found {
	char path[300];         /* /dev/hidrawN */
	char serial[40];
	char name[128];         /* the HID name: "Machdyne Schnecke", ... */
};

/* 1 if name (a HID or product name) is one of the boards in MP_PRODUCT_NAMES */
int mphid_known_name(const char *name);

/* every programmer attached; returns how many */
int mphid_list(struct mphid_found *found, int max);

/* opens path, or the one programmer whose serial number is sel or whose
 * name contains sel ("schnecke"), or the only one if sel is 0;
 * 0, or -1 with a message in err */
int mphid_open(struct mphid *h, const char *path, const char *sel, char *err, int errlen);
void mphid_close(struct mphid *h);

void mphid_transport(struct mphid *h, struct mp_transport *t);

/* restart the programmer into its USB bootloader (docs/bootloader.md) */
void mphid_reboot_bootloader(struct mphid *h);

/* 1 if the rv003usb bootloader (1209:B003) is attached (its path in path) */
int mphid_find_bootloader(char *path, int pathlen);

#endif
