/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Checkpoints of the hard drives on the stick: NAME.avhd beside a fixed NAME.vhd (diffvhd_h6.c). See checkpoint_h6.c.
 * Nothing here touches the H6, so the file also builds on a PC (cptest/).
 *
 * Paths are in UTF-8, as a configuration has them: below baremetal/ ("harddrives/Work.vhd"), or from the top of the stick
 * ("/Amiga/harddrives/Work.vhd"). Every function that looks a
 * path up opens the volume itself (share_open), except h6_cp_attach().
 */
#ifndef CHECKPOINT_H6_H
#define CHECKPOINT_H6_H

#include <stdint.h>

#include "share_h6.h"
#include "stick_h6.h"

#define H6_CP_PATH_MAX      255
#define H6_CP_MB_LEAST      4u
#define H6_CP_MB_MOST       4095u
#define H6_CP_MB_DEFAULT    256u
#define H6_CP_WARN          80u     /* percent full */

/*
 * Before anything else: the stick as the drives are to use it, the same for the file system's own reading and writing
 * (without whatever the first does besides), and what asks the stick to store what it holds (0: nothing does)
 */
void h6_cp_init(stick_raw_t drive, stick_raw_t files, int (*flush)(void));

/* "x.vhd" gives "x.avhd": 1, or 0 for a path that is not a .vhd (or does not fit) */
int h6_cp_side_path(const char *path, char *out, uint32_t room);

enum {
    H6_CP_NONE,         /* no checkpoint (a side file that holds none counts as none) */
    H6_CP_ACTIVE,       /* writes go to the side file */
    H6_CP_MERGING,      /* a merge has begun: only finishing it is possible */
    H6_CP_UNUSABLE      /* a side file that cannot be used: the drive is not attached; why says why */
};
typedef struct {
    uint8_t state;
    uint8_t percent;        /* of the side file taken, with H6_CP_ACTIVE and _MERGING */
    uint32_t mb;            /* the side file's size */
    const char *why;        /* "" but with H6_CP_UNUSABLE */
} h6_cp_info_t;

/* what is beside the drive at path. Nothing is written */
void h6_cp_info(const char *path, h6_cp_info_t *out);

/*
 * 1 if path (a file, or a folder) is a drive with a checkpoint, the checkpoint of a drive, or has one in it: then it is
 * not to be deleted, renamed, copied or written. 1 too if the stick cannot say
 */
int h6_cp_protected(const char *path);

/*
 * Take the file at path, found as `file` (share_open() done), as a drive unit: its sectors, or 0. Without a side file
 * this is h6_stick_open_entry(). With one, both files are taken and reads and writes go through the checkpoint; a merge
 * that was interrupted is finished first. 0 also when the side file cannot be used: the drive must then not be had at
 * all, as the drive's file alone is not what the Amiga last saw. After it, call share_open() again
 */
uint32_t h6_cp_attach(int unit, const char *path, const share_entry_t *file);
/* as h6_stick_rw(), for a unit h6_cp_attach() took */
int h6_cp_rw(int unit, uint32_t lba, uint32_t count, uint8_t *data, int write);
/* let go of both units and their side files */
void h6_cp_close(void);
/* 1 and how full, if the unit was taken with a checkpoint */
int h6_cp_attached(int unit, uint32_t *percent);

/*
 * The three actions, only with the Amiga off and both units closed (h6_cp_close): refused otherwise. 0, or -1 with a
 * reason in err. Take and merge only begin: call h6_cp_step() until it is no longer 1
 */
int h6_cp_take(const char *path, uint32_t mb, const uint8_t id[16], uint32_t seconds, char *err, uint32_t errlen);
int h6_cp_revert(const char *path, char *err, uint32_t errlen);
int h6_cp_merge(const char *path, char *err, uint32_t errlen);

enum { H6_CP_IDLE, H6_CP_TAKING, H6_CP_IN_MERGE };
int h6_cp_job(void);
/* a piece more: 1 there is more to do, 0 done, -1 failed (err) */
int h6_cp_step(char *err, uint32_t errlen);
/* give up: a checkpoint half made is taken away. A merge stays begun, to be finished later */
void h6_cp_cancel(void);
/* the stick has gone: forget the job, writing nothing */
void h6_cp_abandon(void);
void h6_cp_progress(uint32_t *done, uint32_t *total);

#endif
