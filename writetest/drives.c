/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * For drives.sh: make a new hard drive on a stick's image, make a VHD of a file without a partition table, or get a
 * file out or put one in:   drives IMAGE new FILE MB vhd|hdf ready|table;  drives IMAGE vhd FILE NEWNAME;  drives IMAGE get|put FILE PC-FILE
 */
#define _FILE_OFFSET_BITS 64
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

#include "share_h6.h"
#include "write_h6.h"

static int image;
static uint64_t sectors;

static int raw(uint32_t lba, uint32_t count, void *data, int write)
{
    static uint8_t is[1 << 20];
    size_t bytes = (size_t)count * 512;
    off_t at = (off_t)lba * 512;

    if ((uint64_t)lba + count > sectors || bytes > sizeof is) {
        printf("outside the stick: %u\n", lba);
        exit(1);
    }
    if (!write)
        return pread(image, data, bytes, at) == (ssize_t)bytes ? 0 : -1;
    /* the image stays sparse */
    if (pread(image, is, bytes, at) == (ssize_t)bytes && !memcmp(is, data, bytes))
        return 0;
    return pwrite(image, data, bytes, at) == (ssize_t)bytes ? 0 : -1;
}

static int reader(uint32_t lba, uint32_t count, void *data)
{
    return raw(lba, count, data, 0);
}

int main(int argc, char **argv)
{
    static h6_job_t job;
    static uint8_t block[65536];
    char err[128] = "";
    int r;

    if (argc < 5 || (image = open(argv[1], O_RDWR)) < 0)
        return 2;
    sectors = (uint64_t)lseek(image, 0, SEEK_END) / 512;
    if (share_open(reader))
        return printf("no volume\n"), 2;
    if (!strcmp(argv[2], "get")) {
        share_entry_t e;
        FILE *to = fopen(argv[4], "wb");
        if (!to || share_lookup(0, argv[3], &e) != 1)
            return 2;
        for (uint64_t at = 0; at < e.size;) {
            int32_t n = share_read(&e, at, block, sizeof block);
            if (n <= 0)
                return printf("cannot be read at %llu\n", (unsigned long long)at), 1;
            int any = 0;
            for (int32_t i = 0; i < n; i++)
                any |= block[i];
            if (any ? fwrite(block, 1, (size_t)n, to) != (size_t)n : fseeko(to, n, SEEK_CUR))
                return 1;
            at += (uint64_t)n;
        }
        fflush(to);
        return ftruncate(fileno(to), (off_t)e.size) || fclose(to);
    }
    h6_write_seed(12345);
    if (!strcmp(argv[2], "put")) {
        FILE *from = fopen(argv[4], "rb");
        size_t n;
        if (!from || h6_stream_begin(&job, raw, argv[3], err, sizeof err))
            return printf("%s\n", err), 1;
        while ((n = fread(block, 1, sizeof block, from)) > 0)
            if (h6_stream_write(&job, block, (uint32_t)n, err, sizeof err))
                return printf("%s\n", err), 1;
        return h6_stream_end(&job, err, sizeof err) ? printf("%s\n", err), 1 : 0;
    }
    if (!strcmp(argv[2], "new") && argc == 7)
        r = h6_create_drive_begin(&job, raw, argv[3], (uint32_t)atoi(argv[4]) << 20, !strcmp(argv[5], "vhd"),
                                  !strcmp(argv[6], "ready"), 1546300800, err, sizeof err);
    else
        r = h6_table_vhd_begin(&job, raw, argv[3], argv[4], err, sizeof err);
    if (r == 1)
        printf("not one without a table\n");
    else if (!r)
        while ((r = h6_job_step(&job, err, sizeof err)) == 1)
            ;
    if (r < 0)
        printf("%s\n", err);
    return r != 0;
}
