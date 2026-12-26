/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * What the Amiga writes to a floppy, saved in the .adf file on the USB stick: see adf_h6.c
 */
#ifndef ADF_H6_H
#define ADF_H6_H

#include <stdint.h>

#include "share_h6.h"

#define ADF_H6_DRIVES   2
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

/* what the drive is doing, as the chip core says */
typedef struct {
    int dirty;              /* the image has been written to since it was last clean */
    uint32_t writes;        /* counts the writes to the image */
    int motor;              /* the drive's motor runs */
    int writing;            /* a disk DMA write is under way */
} adf_h6_state_t;

/*
 * From the machine's loop, with a clock in milliseconds: saves when the time has come. 1: saved now, the core's image can
 * be marked clean. 0: nothing to do yet. -1, -2: as h6_adf_save(), said once per try
 */
int h6_adf_poll(int drive, const adf_h6_state_t *state, const void *image, uint32_t now_ms);

#endif
