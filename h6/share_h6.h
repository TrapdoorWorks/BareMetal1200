/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * A folder on a USB stick, read for a read-only directory drive: see share_h6.c
 */
#ifndef SHARE_H6_H
#define SHARE_H6_H

#include <stdint.h>

/* count 512-byte sectors of the stick from lba into data: 0, or -1. There is no way to write. */
typedef int (*share_raw_t)(uint32_t lba, uint32_t count, void *data);

#define SHARE_NAME_MAX  255

typedef struct {
    /* Latin-1, case as on the stick. A character the Amiga could not use in a name is a '?' */
    char name[SHARE_NAME_MAX + 1];
    uint64_t size;              /* of a file in bytes; 0 for a directory */
    uint32_t days, mins, ticks; /* as an AmigaDOS DateStamp (from 1978-01-01, 50 ticks a second), local time */
    uint8_t directory, hidden;  /* hidden: the hidden or the system attribute */
    uint8_t readonly;           /* the read-only attribute */
    uint8_t attr;               /* the attribute byte as on the stick */

    /* where it is: for share_h6.c only */
    uint8_t contiguous;
    uint32_t cluster;
    uint64_t length, valid;     /* bytes on the stick, and how many of them have been written */
} share_entry_t;

/* a walk along a cluster chain: for share_h6.c only */
typedef struct {
    uint32_t cluster, index, left, mark, power, run;
    uint8_t contiguous;
} share_chain_t;

/* where a directory listing has got to: for share_h6.c only */
typedef struct {
    share_chain_t chain;
    uint32_t entry, seen;       /* entry: in this cluster */
    uint8_t done;
} share_dir_t;

/* find the FAT32 or exFAT volume: 0, or -1. One volume at a time; anything got from an earlier one is void */
int share_open(share_raw_t raw);

/* the volume's root directory */
void share_root(share_entry_t *out);

/*
 * Find a path such as "baremetal/shared/C/List" below a directory (from 0: the root), ignoring case. Empty parts are
 * skipped, so "" is the directory itself, and "." and ".." are never found. 1 found, 0 not there, -1 trouble
 */
int share_lookup(const share_entry_t *from, const char *path, share_entry_t *out);

/*
 * Take "baremetal" at the top of the stick to mean this folder, such as "trapdoor/apps/BareMetal" ("" as at the start:
 * itself). Kept by pointer. h6_write_set_home() and h6_stick_set_home() do the same for writing and for stick_h6.c
 */
void share_set_home(const char *folder);

/* start listing a directory: 0, or -1 */
int share_dir_open(const share_entry_t *dir, share_dir_t *at);

/* the next name in it: 1, or 0 at the end, or -1 on trouble (then every further call is -1 too) */
int share_dir_next(share_dir_t *at, share_entry_t *out);

/* read a file from a byte offset: how many bytes were read (less than asked only at the end), or -1 */
int32_t share_read(const share_entry_t *file, uint64_t offset, void *data, uint32_t count);

#endif
