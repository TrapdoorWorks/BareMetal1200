/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * A CD image (.iso) on the stick, read for the volume CD0: see iso_h6.c
 *
 * One image at a time. What it gives are share_h6.h's structures, filled so that only the functions here can use them:
 * never pass one to share_h6.c, or one of its to these.
 */
#ifndef ISO_H6_H
#define ISO_H6_H

#include "share_h6.h"

/* the image is this file, as share_h6.c found it: 0, or -1 and there is none then. The file must stay as it is */
int h6_iso_open(const share_entry_t *file);
void h6_iso_close(void);

/* the disc's name, "" if it has none, and its root directory, dated as the disc is */
const char *h6_iso_label(void);
void h6_iso_root(share_entry_t *out);

/* as the functions of the same names in share_h6.h; from is never 0. attr is not FAT's but the low byte of AmigaDOS's
 * protection bits, where the disc has them, else 0 */
int h6_iso_lookup(const share_entry_t *from, const char *path, share_entry_t *out);
int h6_iso_dir_open(const share_entry_t *dir, share_dir_t *at);
int h6_iso_dir_next(share_dir_t *at, share_entry_t *out);
int32_t h6_iso_read(const share_entry_t *file, uint64_t offset, void *data, uint32_t count);

#endif
