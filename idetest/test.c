/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Test h6/ide_h6.c on a PC: read a whole drive image through the port, as the Amiga would, and compare it with the same
 * drive as a plain file; then write to it and read back.   usage: test drive.vhd plain.raw
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ide_h6.h"

#define ROOM    (64u << 20)
#define REG(n)  (0xda2002u + 4 * (n))
#define DATA    0xda2000u

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("FAILED: %s\n", what);
        exit(1);
    }
}

static void start(uint32_t lba, int count, int command)
{
    h6_ide_write(REG(2), count & 0xff, 1);
    h6_ide_write(REG(3), lba & 0xff, 1);
    h6_ide_write(REG(4), (lba >> 8) & 0xff, 1);
    h6_ide_write(REG(5), (lba >> 16) & 0xff, 1);
    h6_ide_write(REG(6), 0xe0 | ((lba >> 24) & 15), 1);
    h6_ide_write(REG(7), command, 1);
}

/* what the interrupt server does: see that it was us, and clear the drive's and Gayle's */
static void take_interrupt(void)
{
    check(h6_ide_irq(), "no interrupt");
    check(h6_ide_read(0xda8000, 1) == 0x80, "status register");
    check(h6_ide_read(0xda9000, 1) & 0x80, "change register");
    h6_ide_read(REG(7), 1);
    h6_ide_write(0xda9000, 0x7c, 1);
    check(!h6_ide_irq(), "interrupt not cleared");
}

static void read_sectors(uint32_t lba, int count, uint8_t *to)
{
    start(lba, count, 0x20);
    for (int s = 0; s < count; s++) {
        take_interrupt();
        check(h6_ide_read(REG(7), 1) & 0x08, "no data to read");
        for (int i = 0; i < 512; i += 4) {
            uint32_t v = h6_ide_read(DATA, 4);
            for (int b = 0; b < 4; b++)
                *to++ = v >> (24 - 8 * b);
        }
    }
    check(!(h6_ide_read(REG(7), 1) & 0x09), "read did not end");
}

static void write_sectors(uint32_t lba, int count, const uint8_t *from)
{
    start(lba, count, 0x30);
    check(!h6_ide_irq(), "interrupt before the first sector");
    for (int s = 0; s < count; s++) {
        check(h6_ide_read(REG(7), 1) & 0x08, "no room to write");
        for (int i = 0; i < 512; i += 2, from += 2)
            h6_ide_write(DATA, from[0] << 8 | from[1], 2);
        take_interrupt();
    }
    check(!(h6_ide_read(REG(7), 1) & 0x09), "write did not end");
}

static uint8_t *load(const char *path, uint32_t *size, uint32_t room)
{
    FILE *f = fopen(path, "rb");
    check(f != NULL, path);
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    rewind(f);
    uint8_t *p = calloc(1, *size > room ? *size : room);
    check(fread(p, 1, *size, f) == *size, "read the file");
    fclose(f);
    return p;
}

int main(int argc, char **argv)
{
    uint32_t vhd_size, raw_size;
    check(argc == 3, "usage: test drive.vhd plain.raw");
    uint8_t *vhd = load(argv[1], &vhd_size, ROOM);
    uint8_t *raw = load(argv[2], &raw_size, 0);
    uint32_t sectors = raw_size / 512;
    static uint8_t got[256 * 512], put[256 * 512];

    check(!h6_ide_address(0xda201e), "a port without a drive");
    check(h6_ide_attach(0, vhd, vhd_size, ROOM) == 0, "attach");
    check(h6_ide_address(0xda201e) && h6_ide_address(0xde1000), "addresses");

    h6_ide_write(0xde1000, 0, 1);
    int id = 0;
    for (int i = 0; i < 8; i++)
        id = id << 1 | h6_ide_read(0xde1000, 1) >> 7;
    check(id == 0xd1, "Gayle's identity");

    h6_ide_write(0xdaa000, 0x80, 1);
    h6_ide_write(REG(6), 0xb0, 1);
    check(h6_ide_read(REG(7), 1) == 0, "a second drive answers");
    h6_ide_write(REG(6), 0xa0, 1);
    check(h6_ide_read(REG(7), 1) == 0x50, "drive not ready");

    for (uint32_t lba = 0; lba < sectors; lba += 256) {
        int n = sectors - lba < 256 ? sectors - lba : 256;
        read_sectors(lba, n, got);
        check(!memcmp(got, raw + lba * 512ULL, n * 512), "the drive differs from the plain file");
    }
    printf("read %u sectors: the same\n", sectors);

    /* into blocks that are there, and into ones the image does not have yet */
    uint32_t at[] = { 1000, 3000, sectors / 2 + 7, sectors - 256, 1020 };
    for (unsigned t = 0; t < sizeof at / sizeof *at; t++) {
        for (uint32_t i = 0; i < sizeof put; i++)
            put[i] = i * 7 + t * 13 + (i >> 9);
        write_sectors(at[t], 256, put);
        memcpy(raw + at[t] * 512ULL, put, sizeof put);
    }
    for (uint32_t lba = 0; lba < sectors; lba += 256) {
        int n = sectors - lba < 256 ? sectors - lba : 256;
        read_sectors(lba, n, got);
        check(!memcmp(got, raw + lba * 512ULL, n * 512), "after writing, the drive differs");
    }
    printf("wrote and read back: the same\n");

    start(sectors - 1, 2, 0x20);
    check(h6_ide_read(REG(7), 1) & 1, "a read past the end worked");
    printf("passed\n");
    return 0;
}
