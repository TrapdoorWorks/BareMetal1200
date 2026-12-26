/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * What the Amiga writes to a floppy, saved in the .adf file on the USB stick: see adf_h6.c
 */
#ifndef ADF_H6_H
#define ADF_H6_H

#include <stdint.h>

#include "share_h6.h"

struct aga;

#define ADF_H6_DRIVES   4
#define ADF_H6_DD       901120u
#define ADF_H6_HD       1802240u

/* the stick in 512-byte sectors: 0, or -1. The same type as stick_raw_t */
typedef int (*adf_raw_t)(uint32_t lba, uint32_t count, void *data, int write);

/*
 * A disk goes into a drive. file: its entry, as share_h6.c found it on this stick; image: the whole content, as just read
 * from it. 0: it can be saved to, insert it writable. -1: it cannot, insert it write protected. Whatever the drive held
 * before is forgotten without saving: h6_adf_save() first
 */
int h6_adf_open(int drive, adf_raw_t raw, const share_entry_t *file, const void *image, uint32_t size);

/* forget the drive's file; nothing is written */
void h6_adf_close(int drive);

/* 1 if the drive's file can be saved to */
int h6_adf_writable(int drive);

/*
 * Write the sectors in which image differs from the file. 0: the file holds the image. -1: the stick failed, try again.
 * -2: the stick no longer holds what was there, or the drive has no writable file: nothing will ever be written
 */
int h6_adf_save(int drive, const void *image);

/*
 * The same for a drive of the chip core. All of them are to be called where the chips stand still. Before the disk in a
 * drive is changed: h6_disk_ready(), then read the new file, then h6_disk_put(); or, to leave it empty, h6_disk_take()
 */

/* finish a write under way and save what the drive holds. 0: it may be changed. -1: the stick would not, keep the disk */
int h6_disk_ready(struct aga *a, int drive);

/* h6_disk_ready(), then stop saving: the disk is protected and another drive may take its file. 0, or -1 */
int h6_disk_release(struct aga *a, int drive);

/* a file into a drive that is ready, writable if h6_adf_open() allows. at_once: no moment with the drive empty. 0, or -1 */
int h6_disk_put(struct aga *a, int drive, adf_raw_t raw, const share_entry_t *file, const void *image, uint32_t size,
                int at_once);

/* empty the drive. -1: it could not be saved and stays in; asked once more, the changes are thrown away. 0: empty */
int h6_disk_take(struct aga *a, int drive);

/*
 * Each turn of the machine, with a clock in milliseconds: save what has been written. 0: there was nothing. 1: saved.
 * -1: the stick failed, it is tried again later. -2: as h6_adf_save(), that disk is protected from now on
 */
int h6_disk_poll(struct aga *a, uint32_t now_ms);

/* something is not on the stick yet; with motors, or a writable drive still turns and AmigaDOS may have more to write */
int h6_disk_busy(const struct aga *a, int motors);

#endif
