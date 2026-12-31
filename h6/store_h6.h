/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * What dosdir_h6.c needs of whatever writes the stick. Reading stays with share_h6.c.
 *
 * Paths are from the stick's root, '/' between the parts, no '/' at either end, Latin-1 (byte = code point), matched
 * ignoring case as share_lookup() does. A name is 1..106 characters, none of "*:<>?/\| , a double quote or a control
 * character, not ending in '.' or ' '.
 *
 * Every call returns 0, or one of the errors below (they are AmigaDOS's). When it returns, everything it did must be
 * visible to a reader that opens the volume afresh (share_open): nothing held back in the writer.
 *
 * Power cut: at any moment the volume must be one a PC mounts, no file or folder other than the one named may be
 * changed or lost, and no two files may share clusters. Lost clusters are acceptable. Data goes before the size and
 * the chain that make it part of the file. A file being written may be left at its old length, or with old or partial
 * contents inside its length; a rename leaves the old name or the new one, never both.
 *
 * An entry that is removed or renamed must not move the other entries of its folder (no compacting): a listing under
 * way resumes by entry position.
 */
#ifndef STORE_H6_H
#define STORE_H6_H

#include <stdint.h>

#define H6_STORE_BUSY       202     /* cannot just now, or ever for this one */
#define H6_STORE_EXISTS     203
#define H6_STORE_NOT_FOUND  205
#define H6_STORE_BAD_NAME   210
#define H6_STORE_FAILED     213     /* the stick failed, or the volume looks damaged */
#define H6_STORE_NOT_EMPTY  216
#define H6_STORE_FULL       221     /* no room, or a folder that cannot grow */

#define H6_ATTR_READ_ONLY   0x01    /* FAT's and exFAT's attribute bits */
#define H6_ATTR_ARCHIVE     0x20

typedef struct {
    /* a new, empty file, ARCHIVE set, dated now. The folder exists. H6_STORE_EXISTS if the name does, hidden or not */
    int (*create)(const char *path);
    /*
     * count bytes (1..CHUNK, 32 KB) at offset, which is at most the file's size; the file grows as needed. Sets ARCHIVE
     * and the date. data may have any alignment. On H6_STORE_FULL the file may have grown by part of it
     */
    int (*write)(const char *path, uint32_t offset, const void *data, uint32_t count);
    /* cut the file off, or make it longer with zeros (exFAT: they must read as zeros). Sets ARCHIVE and the date */
    int (*resize)(const char *path, uint32_t size);
    int (*make_dir)(const char *path);
    /* a file, or a folder with nothing at all in it (else H6_STORE_NOT_EMPTY). Read-only is checked by the caller */
    int (*remove)(const char *path);
    /*
     * a file or folder, with all that is in it, to another name and/or folder. `to` is not there, except when it is
     * `from` in other case. Never into itself. Attributes and date are kept; read-only ones are renamed too
     */
    int (*rename)(const char *from, const char *to);
    /* set the READ_ONLY and ARCHIVE bits to those in attr, leaving the others */
    int (*set_attributes)(const char *path, uint8_t attr);
    /* stamp as h6_write_time() takes it */
    int (*set_date)(const char *path, uint32_t stamp);
    /* size and free room of the volume in bytes. Asked often: keep it cheap */
    int (*space)(uint64_t *size, uint64_t *free);
    /* everything so far is on the stick's medium (SYNCHRONIZE CACHE) */
    int (*flush)(void);
} h6_store_t;

/* count 512-byte sectors of the stick from lba, read (write 0) or written (write 1): 0, or -1. As write_raw_t */
typedef int (*h6_store_raw_t)(uint32_t lba, uint32_t count, void *data, int write);

/*
 * The writer of store_h6.c. flush: asks the stick to store what it holds (usb_h6_disk_flush), or 0. clock: the time now
 * as h6_write_time() takes it, or 0 (new files are then dated 1980-01-01 and changed ones keep their date). One stick,
 * one caller at a time: hold the same lock as for share_h6.c and write_h6.c
 */
const h6_store_t *h6_store(h6_store_raw_t raw, int (*flush)(void), uint32_t (*clock)(void));
/* someone else has written the stick (write_h6.c), or it was changed: forget what is remembered of it */
void h6_store_changed(void);
/* "baremetal/" at the start of a path means this folder: see share_set_home() */
void h6_store_set_home(const char *folder);
/* while held (a write_h6.c job is making a file), every change is refused with H6_STORE_BUSY */
void h6_store_hold(int hold);

/*
 * How many write commands the stick has had, from anyone. With it, FSInfo's free count is written back at the flush and
 * not after each change; without it, at once. After h6_store()
 */
void h6_store_writes(uint32_t (*count)(void));

#endif
