/* The hard drives as files on a USB stick: see stick_h6.c */
#ifndef H6_STICK_H
#define H6_STICK_H

#include <stdint.h>

#include "share_h6.h"

/* the stick itself, in 512-byte sectors: 0, or -1 */
typedef int (*stick_raw_t)(uint32_t lba, uint32_t count, void *data, int write);

#define H6_STICK_DRIVES         2       /* unit 0 and unit 1, as in ide_h6.h */
/* a file without a rigid disk block is taken only as a blank one, to be partitioned: this much of its start (or all of a
 * shorter file) is zeros, and it is at least one cylinder of 16 heads of 63 sectors */
#define H6_STICK_BLANK_SECTORS  2048
#define H6_STICK_BLANK_LEAST    1008

/*
 * Or as one formatted partition and nothing else, as WinUAE makes them: "DOS" at its start, and the root block of the
 * Amiga's own file system where the partition's size puts it. The Amiga is shown a drive with a rigid disk block in
 * front, which is in no file (stick_h6.c). Not in a VHD, whose checkpoints know nothing of it
 */
#define H6_BARE_FRONT           32      /* sectors shown before the partition */
#define H6_BARE_SIZES           3

/* the sizes in sectors such a partition in a file of this many may have, the usual first; 0: none */
static inline uint32_t h6_bare_size(uint32_t sectors, int i)
{
    uint32_t cylinder = i == 0 ? 32 : i == 1 ? 1 : 1008;

    sectors -= sectors % cylinder;
    return sectors < 64 ? 0 : sectors;
}

/* where the root block is with two reserved blocks, the middle */
static inline uint32_t h6_bare_root(uint32_t size)
{
    return (size + 1) / 2;
}

static inline int h6_bare_dos(const uint8_t *first)
{
    return first[0] == 'D' && first[1] == 'O' && first[2] == 'S' && first[3] < 8;
}

static inline int h6_bare_is_root(const uint8_t *b)
{
    uint32_t sum = 0;

    for (int i = 0; i < 512; i += 4)
        sum += (uint32_t)b[i] << 24 | (uint32_t)b[i + 1] << 16 | (uint32_t)b[i + 2] << 8 | b[i + 3];
    /* a header, its table of 72 names, the root's kind */
    return !sum && !b[0] && !b[1] && !b[2] && b[3] == 2 && !b[12] && !b[13] && !b[14] && b[15] == 72 &&
           !b[508] && !b[509] && !b[510] && b[511] == 1;
}

/* find baremetal/drive.hdf or baremetal/drive.vhd (a fixed one) on the stick and take it as unit 0; its size in sectors,
 * or 0 */
uint32_t h6_stick_open(stick_raw_t raw);
/* likewise a named file, as share_h6.c found it, as either unit; its size in sectors, or 0. A file the other unit holds
 * is refused */
uint32_t h6_stick_open_entry(int unit, stick_raw_t raw, const share_entry_t *entry);
/* neither unit holds a file any more: before taking another set */
void h6_stick_close(void);

/*
 * Whole files, footers and all, for a drive's checkpoint (checkpoint_h6.c). Slots 0 and 1 are the drive units' own, so a
 * drive taken by h6_stick_open_entry() can be read and written here up to its footer, and 2 and 3 are their side files.
 * No file may share sectors with one in another slot. Nothing is asked of the content
 */
#define H6_STICK_SLOTS          4
#define H6_STICK_SIDE(unit)     (H6_STICK_DRIVES + (unit))
/* h6_stick_open() looks here instead of in "baremetal": see share_set_home() */
void h6_stick_set_home(const char *folder);

/* the file's length in sectors, or 0 */
uint32_t h6_stick_file_open(int slot, stick_raw_t raw, const share_entry_t *entry);
void h6_stick_file_close(int slot);
int h6_stick_file_rw(int slot, uint32_t lba, uint32_t count, void *data, int write);

/* sectors of a unit's file: 0, or -1. Writes go to the stick before it returns */
int h6_stick_rw(int unit, uint32_t lba, uint32_t count, uint8_t *data, int write);

#endif
