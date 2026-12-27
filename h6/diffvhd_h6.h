/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * A checkpoint of a hard drive: a differencing VHD in a side file of fixed length, over a fixed VHD that stays as it is
 * until the checkpoint is merged. See diffvhd_h6.c. Nothing here touches the H6 (difftest/ builds it on a PC).
 *
 * Every call that returns int returns 0 (or, for h6_diff_merge_step, 1 for "call again") or one of H6_DIFF_*, which are
 * all negative. None of them may run at the same time as another on the same h6_diff_t.
 */
#ifndef DIFFVHD_H6_H
#define DIFFVHD_H6_H

#include <stdint.h>

/*
 * A file of 512-byte sectors, by sector number inside the file: read (write 0) or written (write 1): 0, or -1.
 * What is written must be on the medium, in the order of the calls, when the call returns, and a power cut may leave
 * each sector old or new but not half of each. The file never grows.
 */
typedef struct {
    int (*rw)(void *context, uint32_t lba, uint32_t count, void *data, int write);
    void *context;
    uint32_t sectors;                   /* the file's length, its footer included */
} h6_diff_file_t;

#define H6_DIFF_IO          (-1)    /* a read or write failed */
#define H6_DIFF_BLANK       (-2)    /* the side file holds no checkpoint (never finished): make one, or ignore it */
#define H6_DIFF_BAD         (-3)    /* the side file is damaged: do not attach the drive */
#define H6_DIFF_FOREIGN     (-4)    /* a differencing VHD that was not made here: do not attach the drive */
#define H6_DIFF_PARENT      (-5)    /* the parent is not a fixed VHD */
#define H6_DIFF_PARENT_ID   (-6)    /* the checkpoint is of another disk: do not attach the drive */
#define H6_DIFF_PARENT_SIZE (-7)    /* the parent's size has changed: do not attach the drive */
#define H6_DIFF_SMALL       (-8)    /* the side file is too short to hold one block */
#define H6_DIFF_BIG         (-9)    /* the parent is larger than H6_DIFF_DISK_MOST sectors */
#define H6_DIFF_FULL        (-10)   /* no room in the side file: nothing of this write was done */
#define H6_DIFF_RANGE       (-11)   /* sectors beyond the end of the drive */
#define H6_DIFF_MERGING     (-12)   /* a merge has begun: only reading, and finishing the merge */
#define H6_DIFF_NAME        (-13)   /* the parent's name is empty, too long or not UTF-8 */

#define H6_DIFF_BLOCK       4096u   /* sectors in a block: 2 MB */
#define H6_DIFF_BAT_SECTORS 512u    /* of the block table, kept in memory: 256 KB */
#define H6_DIFF_DISK_MOST   (H6_DIFF_BAT_SECTORS * 128u * H6_DIFF_BLOCK)    /* 128 GB */
#define H6_DIFF_NAME_MOST   200u    /* UTF-16 units in the parent's name */
#define H6_DIFF_CACHE       32u     /* sector bitmaps kept */
#define H6_DIFF_STEP        64u     /* sectors a merge step copies at most */

/* a side file of this many bytes holds this many whole blocks, give or take one: for a screen that offers sizes */
#define H6_DIFF_BLOCKS_IN(bytes)    ((uint32_t)((bytes) / (512u * (H6_DIFF_BLOCK + 1u))))

/* about 310 KB, to be kept static; needs no setting up before h6_diff_open. The fields are diffvhd_h6.c's own */
typedef struct {
    h6_diff_file_t side, parent;
    uint32_t open;
    uint32_t disk;                      /* sectors of the drive */
    uint32_t table, entries;            /* the block table: its sector in the side file, and its entries in use */
    uint32_t data;                      /* first sector a block may be at */
    uint32_t next;                      /* where the next new block goes */
    uint32_t used;                      /* blocks allocated */
    uint32_t state;
    uint32_t merge_block, merge_sector;
    uint8_t id[16];                     /* the side file's own */
    uint8_t bat[H6_DIFF_BAT_SECTORS * 512];
    struct {
        uint32_t at;                    /* the block's sector in the side file; 0: empty */
        uint8_t bits[512];
    } cache[H6_DIFF_CACHE];
    uint8_t sector[512], other[512];
    uint8_t copy[H6_DIFF_STEP * 512];
} h6_diff_t;

/*
 * Take a checkpoint: make side into an empty differencing VHD over parent. Whatever side held is lost. side->sectors is
 * the length the file has and keeps. parent_name is the parent's file name, without folders ("drive.vhd"), in UTF-8;
 * Windows looks for that file beside the side file. id: 16 bytes that differ from one checkpoint to the next. seconds:
 * since 2000-01-01, or 0. A power cut leaves either a blank side file or a whole, empty checkpoint.
 * d is used for work space and is not open afterwards.
 * Never call it on a side file whose merge has begun and not finished: the parent is then half merged, and the side
 * file is the only way to finish it. (For the same reason, do not delete such a file, or let anything else use the
 * parent.)
 */
int h6_diff_create(h6_diff_t *d, const h6_diff_file_t *side, const h6_diff_file_t *parent, const char *parent_name,
                   const uint8_t id[16], uint32_t seconds);

/*
 * Check the side file against the parent and take both. Finishes a revert that a power cut interrupted (so it may
 * write to the side file, never to the parent). After a merge that was interrupted, h6_diff_merging says so.
 */
int h6_diff_open(h6_diff_t *d, const h6_diff_file_t *side, const h6_diff_file_t *parent);

/*
 * The same, but nothing is written, for saying what is there: a revert that was interrupted stays so (h6_diff_reverting)
 * and writing is then refused. What is opened this way is for h6_diff_usage, _merging and _read only
 */
int h6_diff_peek(h6_diff_t *d, const h6_diff_file_t *side, const h6_diff_file_t *parent);
int h6_diff_reverting(const h6_diff_t *d);

/* sectors of the drive */
uint32_t h6_diff_sectors(const h6_diff_t *d);

int h6_diff_read(h6_diff_t *d, uint32_t lba, uint32_t count, uint8_t *data);
/* a power cut during a write leaves each of its sectors old or new, and every other sector as it was */
int h6_diff_write(h6_diff_t *d, uint32_t lba, uint32_t count, const uint8_t *data);

/* blocks used, and blocks used and still free together */
void h6_diff_usage(const h6_diff_t *d, uint32_t *used, uint32_t *total);
/* 0..100: how much of the side file is taken */
uint32_t h6_diff_percent(const h6_diff_t *d);

/* forget everything written since the checkpoint; it stays, empty. Once begun it is carried through, if not by this
 * call then by the next h6_diff_open */
int h6_diff_revert(h6_diff_t *d);

/*
 * Copy what was written into the parent, a little at a time: 1 there is more to do, 0 done (the checkpoint is now empty
 * and the side file may be deleted), or H6_DIFF_* (call again, or open again later and call again). From the first call
 * on, writing and reverting are refused until a call has returned 0, through power cuts too.
 */
int h6_diff_merge_step(h6_diff_t *d);
/* a merge has been begun and not finished */
int h6_diff_merging(const h6_diff_t *d);
/* blocks looked at so far, and in all: for a progress bar */
void h6_diff_merge_progress(const h6_diff_t *d, uint32_t *done, uint32_t *total);

#endif
