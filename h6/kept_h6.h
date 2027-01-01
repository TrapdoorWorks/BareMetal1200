/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sectors of the stick kept in memory: see kept_h6.c
 */
#ifndef KEPT_H6_H
#define KEPT_H6_H

#include <stdint.h>

#define H6_KEPT_MOST    128     /* sectors: longer reads are file data, and are not kept */

/* all count sectors from lba into to, if all are kept: 1, or 0 and to may be partly written */
int h6_kept_read(uint32_t lba, uint32_t count, void *to);
/* what has just been read from the stick */
void h6_kept_fill(uint32_t lba, uint32_t count, const void *data);
/* what has just been written to the stick: those of them that are kept follow */
void h6_kept_written(uint32_t lba, uint32_t count, const void *data);
/* what the stick has at these is not known */
void h6_kept_drop(uint32_t lba, uint32_t count);
void h6_kept_forget(void);

#endif
