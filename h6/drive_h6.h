/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * What a hard drive holds before anything is put on it: the rigid disk block and its one partition, and an empty volume
 * of the Amiga's own file system. For the drives made on the stick (write_h6.c) and the table shown before a file that
 * has none (stick_h6.c). Every sector is all zeros on the way in, but for those said here
 */
#ifndef H6_DRIVE_H
#define H6_DRIVE_H

#include <stdint.h>

/* all of a drive that ide_h6.c tells of is whole cylinders of 16 heads of 63 sectors */
#define H6_DRIVE_CYLINDER   1008u

static inline void h6_drive_put(uint8_t *s, uint32_t at, uint32_t value)
{
    s[at] = (uint8_t)(value >> 24), s[at + 1] = (uint8_t)(value >> 16), s[at + 2] = (uint8_t)(value >> 8);
    s[at + 3] = (uint8_t)value;
}

/* what the long at holds makes the first bytes of the block add up to nothing */
static inline void h6_drive_sum(uint8_t *s, uint32_t bytes, uint32_t at)
{
    uint32_t sum = 0;

    for (uint32_t i = 0; i < bytes; i += 4)
        sum += (uint32_t)s[i] << 24 | (uint32_t)s[i + 1] << 16 | (uint32_t)s[i + 2] << 8 | s[i + 3];
    h6_drive_put(s, at, 0u - sum);
}

struct h6_drive {
    uint32_t heads, track;          /* the table's own: sectors in a track */
    uint32_t low, high;             /* the partition's first and last cylinder; the drive ends with it */
    int partition;                  /* there is one */
    char name[4];                   /* DH0, say */
    uint8_t dos[4];                 /* its file system */
    int priority;                   /* as a drive to start from */
};

/* sector 0 or 1 of it: the rigid disk block, and the partition's */
static inline void h6_drive_table(uint8_t *s, uint32_t n, const struct h6_drive *d)
{
#define LONG(i, value) h6_drive_put(s, 4 * (i), value)
    uint32_t cylinder = d->heads * d->track;

    if (n > 1 || (n && !d->partition))
        return;
    for (int i = 0; i < 4; i++)
        s[i] = (uint8_t)(n ? "PART" : "RDSK")[i];
    LONG(1, 64);                            /* longs in the sum */
    LONG(3, 7);
    if (!n) {
        LONG(4, 512);
        LONG(5, 0x12);                      /* no more LUNs; the names are set */
        for (uint32_t i = 6; i < 16; i++)
            LONG(i, i == 7 && d->partition ? 1 : 0xffffffff);   /* the partition's block; no other lists */
        LONG(16, d->high + 1);
        LONG(17, d->track);
        LONG(18, d->heads);
        LONG(19, 1);
        LONG(20, d->high + 1);
        LONG(24, d->high + 1);
        LONG(25, d->high + 1);
        LONG(26, 3);
        LONG(33, d->low * cylinder - 1);
        LONG(34, d->low);
        LONG(35, d->high);
        LONG(36, cylinder);
        LONG(38, d->partition);             /* the last block used */
        for (int i = 0; i < 28; i++)
            s[160 + i] = (uint8_t)"BM1200  Hard file       1.0 "[i];
    } else {
        LONG(4, 0xffffffff);                /* the last */
        LONG(5, 1);                         /* can be booted */
        for (int i = 0; i < 3; i++)
            s[37 + i] = (uint8_t)d->name[i];
        s[36] = 3;
        LONG(32, 16);
        LONG(33, 512 / 4);
        LONG(35, d->heads);
        LONG(36, 1);
        LONG(37, d->track);
        LONG(38, 2);                        /* reserved blocks */
        LONG(41, d->low);
        LONG(42, d->high);
        LONG(43, 30);                       /* buffers */
        LONG(45, 0x1fe00);                  /* the most in one transfer */
        LONG(46, 0x7ffffffe);
        LONG(47, (uint32_t)d->priority);
        for (int i = 0; i < 4; i++)
            s[4 * 48 + i] = d->dos[i];
    }
    h6_drive_sum(s, 256, 8);
#undef LONG
}

/*
 * Block n of an empty volume of blocks, with two of them reserved: the boot block (no boot code), the root block in the
 * middle, its bitmap after it, and after that the lists of the bitmap's blocks the root has no room for. date: days
 * since 1978, minutes, ticks
 */
static inline void h6_drive_volume(uint8_t *s, uint32_t n, uint32_t blocks, uint8_t kind, const char *name,
                                   uint32_t length, const uint32_t *date)
{
    const uint32_t each = 127 * 32;                         /* blocks a block of the bitmap tells of */
    uint32_t root = (blocks + 1) / 2, maps = (blocks - 2 + each - 1) / each;
    uint32_t lists = maps > 25 ? (maps - 25 + 126) / 127 : 0, end = root + 1 + maps + lists;

    if (n == 0) {
        s[0] = 'D', s[1] = 'O', s[2] = 'S', s[3] = kind;
    } else if (n == root) {
        h6_drive_put(s, 0, 2);                              /* a header block */
        h6_drive_put(s, 12, 72);                            /* its hash table's size */
        h6_drive_put(s, 312, 0xffffffffu);                  /* the bitmap is good */
        for (uint32_t i = 0; i < 25 && i < maps; i++)
            h6_drive_put(s, 316 + 4 * i, root + 1 + i);
        if (lists)
            h6_drive_put(s, 416, root + 1 + maps);
        for (uint32_t k = 0; k < 3; k++) {
            h6_drive_put(s, 420 + 4 * k, date[k]);          /* last changed */
            h6_drive_put(s, 472 + 4 * k, date[k]);          /* the disk */
            h6_drive_put(s, 484 + 4 * k, date[k]);          /* made */
        }
        s[432] = (uint8_t)length;
        for (uint32_t i = 0; i < length; i++)
            s[433 + i] = (uint8_t)name[i];
        h6_drive_put(s, 508, 1);                            /* the root */
        h6_drive_sum(s, 512, 20);
    } else if (n > root && n <= root + maps) {
        /* a bit for each block from the third, set where it is free */
        uint32_t first = 2 + (n - root - 1) * each;
        for (uint32_t i = 0; i < each && first + i < blocks; i++)
            if (first + i < root || first + i >= end)
                s[4 + 4 * (i / 32) + 3 - i % 32 / 8] |= (uint8_t)(1u << i % 8);
        h6_drive_sum(s, 512, 0);
    } else if (n > root + maps && n < end) {
        uint32_t list = n - root - 1 - maps;
        for (uint32_t i = 0; i < 127 && 25 + list * 127 + i < maps; i++)
            h6_drive_put(s, 4 * i, root + 1 + 25 + list * 127 + i);
        if (n + 1 < end)
            h6_drive_put(s, 508, n + 1);
    }
}

#endif
