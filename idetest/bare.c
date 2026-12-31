/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * A hard file that is one partition with no rigid disk block, through stick_h6.c and config_h6.c: see bare.sh.
 *
 * usage: bare stick.img NAME.hdf size out.img      size: the partition's in sectors, 0 if the file is to be refused
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config_h6.h"
#include "stick_h6.h"

static uint8_t *image;
static uint32_t image_sectors;

static int raw(uint32_t lba, uint32_t count, void *data, int write)
{
    if (lba >= image_sectors || count > image_sectors - lba)
        return -1;
    if (write)
        memcpy(image + lba * 512ULL, data, count * 512);
    else
        memcpy(data, image + lba * 512ULL, count * 512);
    return 0;
}
static int raw_read(uint32_t lba, uint32_t count, void *data) { return raw(lba, count, data, 0); }

#define CHECK(x) do { if (!(x)) { printf("FAIL: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

int main(int argc, char **argv)
{
    static uint8_t data[64 * 512], was[64 * 512];
    static h6_config_t config;
    char err[H6_CONFIG_ERR_MAX], path[128];
    share_entry_t file;

    CHECK(argc == 5);
    FILE *f = fopen(argv[1], "rb");
    CHECK(f && !fseek(f, 0, SEEK_END));
    long size = ftell(f);
    rewind(f);
    image = malloc(size);
    CHECK(image && fread(image, 1, size, f) == (size_t)size);
    fclose(f);
    image_sectors = size / 512;
    uint32_t want = atoi(argv[3]);

    CHECK(!share_open(raw_read));
    snprintf(path, sizeof path, "baremetal/%s", argv[2]);
    CHECK(share_lookup(0, path, &file) == 1);
    uint32_t sectors = h6_stick_open_entry(1, raw, &file);
    strcpy(config.kickstart, "kick.rom");
    strcpy(config.harddrive, argv[2]);
    int valid = !h6_config_validate(&config, 1, err, sizeof err);
    if (!want) {
        CHECK(!sectors && !valid);
        printf("refused: %s\n", err);
        return 0;
    }
    if (!valid)
        printf("%s\n", err);
    CHECK(valid);
    CHECK(sectors >= want + 32 && sectors % 1008 == 0 && sectors < want + 32 + 1008);

    /* all of it, in pieces that cross from one part to the next, into a file */
    f = fopen(argv[4], "wb");
    for (uint32_t lba = 0; lba < sectors;) {
        uint32_t n = sectors - lba < 13 ? sectors - lba : 13;
        CHECK(!h6_stick_rw(1, lba, n, data, 0));
        fwrite(data, 512, n, f);
        lba += n;
    }
    fclose(f);

    /* nothing around the partition is written, nor a piece that begins or ends there */
    uint8_t *before = malloc(size);
    memcpy(before, image, size);
    memset(data, 0x5a, sizeof data);
    CHECK(h6_stick_rw(1, 0, 1, data, 1) == -1);
    CHECK(h6_stick_rw(1, 31, 2, data, 1) == -1);
    CHECK(h6_stick_rw(1, 32 + want - 1, 2, data, 1) == -1);
    CHECK(h6_stick_rw(1, 32 + want, 1, data, 1) == -1);
    CHECK(h6_stick_rw(1, sectors, 1, data, 0) == -1);
    CHECK(!memcmp(before, image, size));

    /* the first and the last of it are the file's own */
    uint32_t at[] = { 0, 100, want / 2 - 5, want - 64 };
    for (int i = 0; i < 4; i++) {
        CHECK(!h6_stick_file_rw(1, at[i], 64, was, 0));
        CHECK(!h6_stick_rw(1, 32 + at[i], 64, data, 0) && !memcmp(was, data, sizeof data));
        for (unsigned k = 0; k < sizeof data; k++)
            data[k] ^= 0xa5;
        CHECK(!h6_stick_rw(1, 32 + at[i], 64, data, 1));
        CHECK(!h6_stick_file_rw(1, at[i], 64, was, 0) && !memcmp(was, data, sizeof data));
        CHECK(!h6_stick_rw(1, 32 + at[i], 64, was, 0) && !memcmp(was, data, sizeof data));
        for (unsigned k = 0; k < sizeof data; k++)
            data[k] ^= 0xa5;
        CHECK(!h6_stick_rw(1, 32 + at[i], 64, data, 1));
    }
    CHECK(!memcmp(before, image, size));
    free(before);
    printf("passed: %u sectors shown for %u\n", sectors, want);
    return 0;
}
