/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Save, delete, rename, copy and create files on the USB stick: see write_h6.c
 */
#ifndef WRITE_H6_H
#define WRITE_H6_H

#include <stdint.h>

/* count 512-byte sectors of the stick from lba, read (write 0) or written (write 1): 0, or -1. As stick_raw_t */
typedef int (*write_raw_t)(uint32_t lba, uint32_t count, void *data, int write);

#define H6_WRITE_MOST       4096    /* bytes in a file */
#define H6_WRITE_NAME_MOST  104     /* characters in its name: 100 and ".cfg" */

/*
 * Create or replace the file at path, such as "baremetal/configs/My setup.cfg", with size bytes (0..H6_WRITE_MOST).
 * The folders must exist. Names are matched ignoring case; the file's name is printable ASCII that FAT allows.
 * 0: saved. -1: not saved, with a short reason in err (errlen 0: no reason wanted).
 *
 * Whatever share_h6.c or anything else had read from the stick before this call is out of date after it (whether it
 * succeeded or not): call share_open again.
 */
int h6_write_file(write_raw_t raw, const char *path, const void *data, uint32_t size, char *err, uint32_t errlen);

/*
 * The calls below find and check as above. All return 0, or -1 with a short reason in err and nothing changed (or, if
 * the stick failed while writing, perhaps changed). Folders are refused. Call share_open again after any of them
 */

/* delete a file of any size. Not a read-only one */
int h6_delete_file(write_raw_t raw, const char *path, char *err, uint32_t errlen);

/* give the file at path the name new_name (no folder in it), in the same folder. Not a read-only file */
int h6_rename_file(write_raw_t raw, const char *path, const char *new_name, char *err, uint32_t errlen);

/*
 * Make a fixed VHD of the file at path, which holds the drive's sectors and nothing else (an .hdf): the 512 byte footer
 * goes on its end and it gets new_name. Nothing of what it holds is moved or changed. Refused if it is not whole sectors,
 * is read-only, has a footer of some other shape, or the name is taken. A file that already ends in the right footer is
 * only renamed: that is what a power cut can leave, with at worst lost clusters, so converting again finishes it
 */
int h6_make_vhd(write_raw_t raw, const char *path, const char *new_name, char *err, uint32_t errlen);

/*
 * A large file, made a step at a time so that the caller can show progress and stop. One at a time: from a successful
 * begin until h6_job_step returns 0 or -1, or h6_job_cancel, the other writing calls here refuse. The job is the
 * caller's (static, say) and needs no setting up. The name appears only when the file is complete; a power cut before
 * that leaves at worst lost clusters. Nothing else may write the stick's file system meanwhile
 */
typedef struct {
    uint64_t room[64];          /* for write_h6.c only: 512 bytes */
} h6_job_t;

/* a new file of size bytes (up to 4 GB less one), all zeros. Refused if the name is there already or there is not room */
int h6_create_begin(h6_job_t *job, write_raw_t raw, const char *path, uint32_t size, char *err, uint32_t errlen);

/*
 * A new fixed VHD of data_size bytes (whole sectors): that many zeros and the 512 byte footer after them, which is what
 * PCs and emulators know it by. Otherwise as h6_create_begin
 */
int h6_create_vhd_begin(h6_job_t *job, write_raw_t raw, const char *path, uint32_t data_size, char *err, uint32_t errlen);

/*
 * A new hard drive of data_size bytes, with vhd in a VHD, else as it is. It always has a partition table, so that other
 * programs (WinUAE) take it for a whole drive too: with ready, one partition DH0 over all of it, formatted (FFS,
 * international) and empty, named after the file and dated as a floppy is; else none, for HDToolBox to set up
 */
int h6_create_drive_begin(h6_job_t *job, write_raw_t raw, const char *path, uint32_t data_size, int vhd, int ready,
                          uint32_t amiga_seconds, char *err, uint32_t errlen);

/*
 * A VHD beside a hard file that is one formatted partition without a table (stick_h6.h), with a table before what it
 * holds; the file itself stays. 1, and nothing is begun, if it is not such a file: h6_make_vhd() is for the others
 */
int h6_table_vhd_begin(h6_job_t *job, write_raw_t raw, const char *path, const char *new_name, char *err, uint32_t errlen);

/*
 * A new floppy image: 880 KB, formatted and empty, named after the file, dated amiga_seconds (since 1978, 0 if the time
 * is not known). Otherwise as h6_create_begin
 */
int h6_create_adf_begin(h6_job_t *job, write_raw_t raw, const char *path, uint32_t amiga_seconds, char *err,
                        uint32_t errlen);

/* a copy of the file at path under new_name, in the same folder. Refused likewise */
int h6_copy_begin(h6_job_t *job, write_raw_t raw, const char *path, const char *new_name, char *err, uint32_t errlen);

/* about 1 MB more: 1 there is more to do, 0 done, -1 failed (and what was taken has been given back, if it can be) */
int h6_job_step(h6_job_t *job, char *err, uint32_t errlen);

/* stop, and give the room back */
void h6_job_cancel(h6_job_t *job);

/* bytes written so far, and in all */
uint32_t h6_job_done(const h6_job_t *job);
uint32_t h6_job_size(const h6_job_t *job);

/*
 * A file whose size is not known in advance (an upload), up to 4 GB less one: h6_stream_begin, then h6_stream_write for
 * each piece, then h6_stream_end. A file of that name is replaced: it stays whole and in place until the end, so there
 * must be room for both. A folder or a read-only file is refused. It is one of the jobs above: while it goes on the other
 * writing calls refuse, h6_job_cancel() stops it and gives the room back, and h6_job_done()/_size() say how much has
 * come. h6_job_step() is not for it. A power cut before h6_stream_end() leaves at worst lost clusters. The folder is not
 * made longer
 */
int h6_stream_begin(h6_job_t *job, write_raw_t raw, const char *path, char *err, uint32_t errlen);
/* any count; the time it takes is in proportion. -1: the job is over, and the room given back if it can be */
int h6_stream_write(h6_job_t *job, const void *data, uint32_t count, char *err, uint32_t errlen);
/* the name appears. 0, or -1 as above */
int h6_stream_end(h6_job_t *job, char *err, uint32_t errlen);

/* 1 while any job (of this file's kinds) is at work */
int h6_job_active(void);
/* is this a name that a file made here can have? 0, or -1 with the reason */
int h6_name_ok(const char *name, char *err, uint32_t errlen);

/*
 * The date and time to give files written from now on, as FAT and exFAT keep it: (year - 1980) << 25 | month << 21 |
 * day << 16 | hour << 11 | minute << 5 | second / 2. 0 (as at the start): a new file is dated 1980-01-01 and a
 * replaced one keeps its date
 */
void h6_write_time(uint32_t stamp);

/* "baremetal/" at the start of a path means this folder: see share_set_home() */
void h6_write_set_home(const char *folder);

/* something that differs between starts and machines, for the identifiers of new VHDs */
void h6_write_seed(uint64_t seed);

#endif
