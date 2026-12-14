/*
 * bootcmd: the programmer's own firmware (bootloader, update).
 * See docs/bootloader.md.
 */

#ifndef BOOTCMD_H
#define BOOTCMD_H

#include "mphid.h"

/* restart the programmer into its USB bootloader; closes h */
int do_bootloader(struct mphid *h);

/* write file as the programmer's firmware through the bootloader. h: the
 * running programmer (closed here), or NULL if only the bootloader is
 * attached; board: its name ("Schnecke"), or NULL if unknown. Without
 * force, the image must name the same board. */
int do_update(struct mphid *h, const char *board, const char *file, int force);

#endif
