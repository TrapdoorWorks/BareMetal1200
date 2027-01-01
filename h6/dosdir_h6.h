/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The folder baremetal/shared on the USB stick as the AmigaDOS volume "Shared": see dosdir_h6.c
 */
#ifndef DOSDIR_H6_H
#define DOSDIR_H6_H

#include <stdint.h>

#include "share_h6.h"
#include "store_h6.h"

/* the dp_Type of the packet the last register write worked on: 1, or 0 where there was none since the last call */
int h6_dosdir_kind(uint32_t *kind);

#define H6_DOSDIR_VOLUMES 4     /* Shared: (SH0:), Device 0 and 1 where they are folders (DH0:, DH1:), and CD0: */

extern const uint8_t h6_dosdir_nibbles[0x30];   /* what the board says at autoconfig */

/*
 * Look for the folder: 1 if it is there, and then the board should be offered to the Amiga. raw reads the stick, and
 * is kept for h6_dosdir_reset().
 */
int h6_dosdir_init(share_raw_t raw);
/* another folder than baremetal/shared (a path from the stick's root, "" for none), from the next init or reset */
void h6_dosdir_folder(const char *path);
/*
 * The folder that is Device 0 or 1 (a path from the stick's root, "" for none), from the next init or reset. The volume
 * is named after it ("Stick" for the whole stick), and is booted from if it has s/startup-sequence
 */
void h6_dosdir_drive(int device, const char *path);
/*
 * The CD image in CD0: (a path from the stick's root, as share_full() names it), from the next init or reset; "" for no
 * drive at all. An image that cannot be read leaves the drive empty
 */
void h6_dosdir_cd(const char *path);
/*
 * Put another disc in, or with "" take it out, while the Amiga runs: with what h6_dosdir_write() needs held. 0: done, and
 * the Amiga notices within a second or two. -1: that is no CD image, and the one that was in still is. 1: there is no drive
 */
int h6_dosdir_cd_change(const char *path);
/* the image that is in, "" for none; is there a drive? The image must not be written, and h6_dosdir_busy() says so */
const char *h6_dosdir_cd_path(void);
int h6_dosdir_cd_drive(void);
/*
 * What writes the stick (kept, not copied; 0: none, and the volume is read-only, as at the start). Call before the
 * Amiga runs, or with whatever h6_dosdir_write() needs held
 */
void h6_dosdir_store(const h6_store_t *store);
/*
 * Call often, with what h6_dosdir_write() needs held, and the time in milliseconds. The stick is not asked to store what
 * it was sent after every change, which made copies crawl, but once the Amiga has changed nothing for a second, or five
 * seconds after the first change not yet stored. AmigaDOS's own flush and a reset ask at once
 */
void h6_dosdir_poll(uint32_t now_ms);
/*
 * Can the Amiga boot from the volume, and with what priority (-127..127; DF0 has 5, a hard drive partition usually 0).
 * Read when the Amiga sets the boards up: call before that, at the start and after a reset. Not bootable at the start
 */
void h6_dosdir_boot(int bootable, int priority);
/* 1: the Amiga can change nothing on the folder that is Device 0 or 1, or with -1 on Shared:. 0 (as at the start): it can */
void h6_dosdir_read_only(int device, int read_only);
/*
 * A file the Amiga must not change, because something else writes its sectors (a hard drive or disk image in use): the
 * path from the stick's root, as share_canonical() names it. Neither it nor a folder it is in can then be written, deleted or renamed. 0 forgets all.
 * 1, or 0 if there is no room for it, and then nothing on the volume can be changed until h6_dosdir_keep(0)
 */
int h6_dosdir_keep(const char *path);
/* start_h6.c's: is a disk that is in a floppy drive at path, or in the folder there? It is then kept likewise */
int h6_dosdir_disk(const char *path);
/*
 * Does the Amiga have a lock or an open file on path (as share_canonical() names it) or on something in it? Another
 * writer of the stick must then leave it alone
 */
int h6_dosdir_busy(const char *path);
/* someone else has written the stick (call share_open first, or let this do it): forget what was read from it */
void h6_dosdir_changed(void);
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
/* and the Zorro III memory: length bytes from address on, which this processor sees at memory; 0 for none */
void h6_dosdir_fast32(uintptr_t memory, uint32_t address, uint32_t length);

#endif
