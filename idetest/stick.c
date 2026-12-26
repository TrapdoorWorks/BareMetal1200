/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Test h6/stick_h6.c on a PC, against an image of a whole stick with baremetal/drive.vhd on it: compare the file as
 * found with the file itself, write to it, and save the image for the file system's own tools to judge.
 * usage: stick stick.img the-same-drive.vhd stick-after.img expected-after.vhd
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stick_h6.h"

static uint8_t *image;
static uint32_t image_sectors;

static int raw(uint32_t lba, uint32_t count, void *data, int write)
{
    if (lba >= image_sectors || count > image_sectors - lba)
        return -1;
    if (write)
        memcpy(image + lba * 512ULL, data, count * 512ULL);
    else
        memcpy(data, image + lba * 512ULL, count * 512ULL);
    return 0;
}

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("FAILED: %s\n", what);
        exit(1);
    }
}

static uint8_t *load(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    check(f != NULL, path);
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    rewind(f);
    uint8_t *p = malloc(*size);
    check(fread(p, 1, *size, f) == *size, "read");
    fclose(f);
    return p;
}

static void save(const char *path, const uint8_t *p, size_t size)
{
    FILE *f = fopen(path, "wb");
    check(f && fwrite(p, 1, size, f) == size, path);
    fclose(f);
}

int main(int argc, char **argv)
{
    size_t image_size, drive_size;
    check(argc == 5, "usage: stick stick.img drive.vhd stick-after.img expected-after.vhd");
    image = load(argv[1], &image_size);
    image_sectors = image_size / 512;
    uint8_t *drive = load(argv[2], &drive_size);
    static uint8_t data[256 * 512];

    uint32_t sectors = h6_stick_open(raw);
    check(sectors == drive_size / 512 - 1, "the drive was not found, or has the wrong size");
    for (uint32_t lba = 0; lba < sectors; lba += 16) {
        int n = sectors - lba < 16 ? sectors - lba : 16;
        check(!h6_stick_rw(0, lba, n, data, 0) && !memcmp(data, drive + lba * 512ULL, n * 512), "the content differs");
    }

    uint32_t at[] = { 0, 1000, sectors / 2 + 7, sectors - 256, 1020 };
    for (unsigned t = 0; t < sizeof at / sizeof *at; t++) {
        uint32_t skip = at[t] ? 0 : 64;             /* leave the rigid disk block alone */
        for (uint32_t i = 0; i < sizeof data; i++)
            data[i] = i * 7 + t * 13 + (i >> 9);
        check(!h6_stick_rw(0, at[t] + skip, 256, data, 1), "write");
        memcpy(drive + (at[t] + skip) * 512ULL, data, sizeof data);
    }
    for (uint32_t lba = 0; lba < sectors; lba += 16) {
        int n = sectors - lba < 16 ? sectors - lba : 16;
        check(!h6_stick_rw(0, lba, n, data, 0) && !memcmp(data, drive + lba * 512ULL, n * 512), "after writing");
    }
    check(h6_stick_rw(0, sectors - 1, 2, data, 1) == -1, "a write past the end was taken");
    check(h6_stick_rw(0, sectors, 1, data, 0) == -1, "a read past the end was taken");

    save(argv[3], image, image_size);
    save(argv[4], drive, drive_size);
    printf("passed: %u sectors\n", sectors);
    return 0;
}
