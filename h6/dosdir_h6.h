/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The folder baremetal/shared on the USB stick as the read-only AmigaDOS volume "Shared": see dosdir_h6.c
 */
#ifndef DOSDIR_H6_H
#define DOSDIR_H6_H

#include <stdint.h>

#include "share_h6.h"

extern const uint8_t h6_dosdir_nibbles[0x30];   /* what the board says at autoconfig */

/*
 * Look for the folder: 1 if it is there, and then the board should be offered to the Amiga. raw reads the stick, and
 * is kept for h6_dosdir_reset().
 */
int h6_dosdir_init(share_raw_t raw);
/* another folder than baremetal/shared (a path from the stick's root, "" for none), from the next init or reset */
void h6_dosdir_folder(const char *path);
/* the Amiga was reset: every lock and file is gone, the board is not placed; looks for the folder again */
void h6_dosdir_reset(void);
int h6_dosdir_present(void);
void h6_dosdir_placed(uint32_t address);

/*
 * The board's addresses. A write may read the stick: hold whatever keeps other users of the stick and of share_h6.c
 * out. Reads of the board touch neither.
 */
int h6_dosdir_address(uint64_t far);
uint64_t h6_dosdir_read(uint64_t far, int size);
void h6_dosdir_write(uint64_t far, uint64_t value, int size);

/*
 * Where the Amiga's address 0 is for this processor, and the end of the Amiga's memory. Not needed on the H6, where
 * the two are the same and the end is 0xA00000; the test on a PC uses it.
 */
void h6_dosdir_memory(uintptr_t zero, uint32_t top);

#endif
