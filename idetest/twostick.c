/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Two hard drive files and blank ones, through h6/stick_h6.c, against an image of a whole stick made by twostick.sh.
 * usage: twostick stick.img stick-after.img
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "share_h6.h"
#include "stick_h6.h"

static uint8_t *image;
static uint32_t image_sectors;

static int raw_rw(uint32_t lba, uint32_t count, void *data, int write)
{
    if (lba >= image_sectors || count > image_sectors - lba)
        return -1;
    if (write)
        memcpy(image + lba * 512ULL, data, count * 512ULL);
    else
        memcpy(data, image + lba * 512ULL, count * 512ULL);
    return 0;
}

static int raw_read(uint32_t lba, uint32_t count, void *data)
{
    return raw_rw(lba, count, data, 0);
}

static void check_at(int ok, int line)
{
    if (!ok) {
        printf("FAILED at line %d\n", line);
        exit(1);
    }
}
#define check(x) check_at(!!(x), __LINE__)

static share_entry_t find(const char *path)
{
    share_entry_t e;
    check(!share_open(raw_read));
    check(share_lookup(0, path, &e) == 1);
    return e;
}

static uint32_t open_as(int unit, const char *path)
{
    share_entry_t e = find(path);
    return h6_stick_open_entry(unit, raw_rw, &e);
}

static uint8_t data[64 * 512], want[64 * 512];

static void put(int unit, uint32_t lba, int seed)
{
    for (uint32_t i = 0; i < sizeof data; i++)
        data[i] = i * 7 + seed + (i >> 9);
    check(!h6_stick_rw(unit, lba, 64, data, 1));
}

static void got(int unit, uint32_t lba, int seed)
{
    for (uint32_t i = 0; i < sizeof want; i++)
        want[i] = i * 7 + seed + (i >> 9);
    check(!h6_stick_rw(unit, lba, 64, data, 0) && !memcmp(data, want, sizeof data));
}

int main(int argc, char **argv)
{
    check(argc == 3);
    FILE *f = fopen(argv[1], "rb");
    check(f);
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    image = malloc(size);
    check(fread(image, 1, size, f) == (size_t)size);
    fclose(f);
    image_sectors = size / 512;

    check(open_as(0, "a.hdf") == 8192);
    check(open_as(1, "a.hdf") == 0);                    /* the other unit's */
    check(h6_stick_rw(1, 0, 1, data, 0) == -1);
    check(open_as(1, "blank.hdf") == 4096);
    check(open_as(1, "nordb.hdf") == 0);                /* not blank, no RDSK */
    check(open_as(1, "dos.hdf") == 0);
    check(open_as(1, "late.hdf") == 0);                 /* something near 1 MB, no RDSK */
    check(open_as(1, "tiny.hdf") == 0);                 /* blank, below a cylinder */
    check(open_as(1, "least.hdf") == 1008);
    check(open_as(1, "blank.vhd") == 4096);             /* the footer is not the drive's */
    check(h6_stick_rw(1, 4096, 1, data, 0) == -1);
    check(open_as(1, "blank.hdf") == 4096);

    /* both at once, at the same places, through the same cache */
    check(open_as(1, "b.hdf") == 8192);
    check(open_as(0, "b.hdf") == 0 && h6_stick_rw(0, 0, 1, data, 0) == -1);    /* unit 0 is left empty */
    check(!h6_stick_rw(1, 0, 1, data, 0));
    check(open_as(0, "a.hdf") == 8192);
    static const uint32_t at[] = { 100, 1000, 4003, 8192 - 64 };
    for (int i = 0; i < 4; i++) {
        /* into the cache first, so that the writes have something to bring up to date */
        check(!h6_stick_rw(0, at[i], 64, data, 0) && !h6_stick_rw(1, at[i], 64, data, 0));
        put(0, at[i], 10 + i);
        put(1, at[i], 50 + i);
        got(0, at[i], 10 + i);
        got(1, at[i], 50 + i);
    }
    check(h6_stick_rw(1, 8191, 2, data, 1) == -1 && h6_stick_rw(2, 0, 1, data, 0) == -1);

    /* closed, neither answers, and each file can go to the other unit */
    h6_stick_close();
    check(h6_stick_rw(0, 0, 1, data, 0) == -1 && h6_stick_rw(1, 0, 1, data, 0) == -1);
    check(open_as(0, "b.hdf") == 8192 && open_as(1, "a.hdf") == 8192);
    for (int i = 0; i < 4; i++) {
        got(1, at[i], 10 + i);
        got(0, at[i], 50 + i);
    }

    f = fopen(argv[2], "wb");
    check(f && fwrite(image, 1, size, f) == (size_t)size);
    fclose(f);
    printf("passed\n");
    return 0;
}
