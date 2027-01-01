/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Two drives on h6/ide_h6.c, on a PC, with nothing but memory: Device 0 and Device 1 answer for themselves, hold their
 * own contents and state, and one alone works too.   usage: two
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ide_h6.h"

#define REG(n)  (0xda2002u + 4 * (n))
#define DATA    0xda2000u
#define CTRL    0xda3018u

static const uint32_t size[2] = { 8192, 4096 };
static uint8_t store[2][8192 * 512];

static void check_at(int ok, int line)
{
    if (!ok) {
        printf("FAILED at line %d\n", line);
        exit(1);
    }
}
#define check(x) check_at(!!(x), __LINE__)

static int rw(int unit, uint32_t lba, uint32_t count, uint8_t *data, int write)
{
    check(unit == 0 || unit == 1);
    check(lba < size[unit] && count <= size[unit] - lba);
    if (write)
        memcpy(store[unit] + lba * 512, data, count * 512);
    else
        memcpy(data, store[unit] + lba * 512, count * 512);
    return 0;
}

static uint8_t status(void) { return h6_ide_read(REG(7), 1); }
static void select_unit(int u) { h6_ide_write(REG(6), 0xe0 | u << 4, 1); }

static void command(int u, uint32_t lba, int count, int c)
{
    h6_ide_write(REG(2), count, 1);
    h6_ide_write(REG(3), lba & 0xff, 1);
    h6_ide_write(REG(4), lba >> 8 & 0xff, 1);
    h6_ide_write(REG(5), lba >> 16 & 0xff, 1);
    h6_ide_write(REG(6), 0xe0 | u << 4, 1);
    h6_ide_write(REG(7), c, 1);
}

static void sector_in(uint16_t *w)
{
    for (int i = 0; i < 256; i++) {
        uint16_t v = h6_ide_read(DATA, 2);
        w[i] = (uint16_t)(v >> 8 | v << 8);     /* IDENTIFY's words are low byte first */
    }
}

static void ack(void)
{
    status();
    h6_ide_write(0xda9000, 0x7c, 1);
}

static uint32_t identify(int u)
{
    uint16_t w[256];
    command(u, 0, 1, 0xec);
    check(h6_ide_irq() && h6_ide_read(0xda8000, 1) == 0x80 && status() == 0x58);
    sector_in(w);
    ack();
    check(status() == 0x50);
    check((w[19] >> 8 | (w[19] & 0xff) << 8) && w[1] == size[u] / 1008);
    return w[60] | (uint32_t)w[61] << 16;
}

static void write_one(int u, uint32_t lba, int seed)
{
    command(u, lba, 1, 0x30);
    check(status() == 0x58);
    for (int i = 0; i < 256; i++)
        h6_ide_write(DATA, (uint16_t)(seed + i), 2);
    check(h6_ide_irq() && status() == 0x50);
    ack();
}

static void read_one(int u, uint32_t lba, int seed)
{
    command(u, lba, 1, 0x20);
    check(status() == 0x58);
    for (int i = 0; i < 256; i++)
        check(h6_ide_read(DATA, 2) == (uint16_t)(seed + i));
    ack();
}

/* the flags of the rigid disk block at lba as the Amiga reads them; its sum must be right */
/* the sector the registers name, as a driver reads them back: with LBA, or heads and sectors a track */
static uint32_t named(uint32_t heads, uint32_t spt)
{
    uint32_t low = h6_ide_read(REG(3), 1), cylinder = h6_ide_read(REG(4), 1) | h6_ide_read(REG(5), 1) << 8;
    uint32_t top = h6_ide_read(REG(6), 1) & 15;

    return heads ? (cylinder * heads + top) * spt + low - 1 : top << 24 | cylinder << 8 | low;
}

/* after a command the registers name its last sector, with none left: scsi.device goes on from there */
static void ends_at_last(int u, int chs)
{
    static const int counts[] = { 1, 2, 16, 255, 256 };
    uint32_t lba = 1000, heads = chs ? 16 : 0, spt = 63;

    h6_ide_write(REG(2), spt, 1);
    h6_ide_write(REG(6), 0xa0 | u << 4 | 15, 1);
    h6_ide_write(REG(7), 0x91, 1);              /* 16 heads, 63 sectors */
    ack();
    for (unsigned i = 0; i < 5; i++)
        for (int write = 0; write < 2; write++) {
            int n = counts[i];
            select_unit(u);
            h6_ide_write(REG(2), n & 255, 1);
            if (chs) {
                h6_ide_write(REG(3), lba % spt + 1, 1);
                h6_ide_write(REG(4), lba / (heads * spt) & 255, 1);
                h6_ide_write(REG(5), lba / (heads * spt) >> 8, 1);
                h6_ide_write(REG(6), 0xa0 | u << 4 | (lba / spt) % heads, 1);
            } else {
                h6_ide_write(REG(3), lba & 255, 1);
                h6_ide_write(REG(4), lba >> 8 & 255, 1);
                h6_ide_write(REG(5), lba >> 16 & 255, 1);
            }
            h6_ide_write(REG(7), write ? 0x30 : 0x20, 1);
            for (int w = 0; w < n * 256; w++)
                if (write)
                    h6_ide_write(DATA, w & 0xffff, 2);
                else
                    (void)h6_ide_read(DATA, 2);
            check(named(heads, spt) == lba + (uint32_t)n - 1);
            check(h6_ide_read(REG(2), 1) == 0);
            check((h6_ide_read(REG(6), 1) >> 4 & 1) == (uint32_t)u);
            check(!(status() & 1));
            ack();
        }
}

static uint32_t rdb_flags(int u, uint32_t lba)
{
    uint32_t sum = 0, flags = 0;

    command(u, lba, 1, 0x20);
    check(status() == 0x58);
    for (int i = 0; i < 128; i++) {
        uint32_t v = h6_ide_read(DATA, 2) << 16;
        v |= h6_ide_read(DATA, 2) & 0xffff;
        if (i < 64)
            sum += v;
        if (i == 5)
            flags = v;
    }
    ack();
    check(!sum);
    return flags;
}

/* one with every flag HDToolBox sets, "the last drive" too */
static void rdb_put(int u, uint32_t lba)
{
    static const uint8_t start[24] = { 'R', 'D', 'S', 'K', 0, 0, 0, 64, 0, 0, 0, 0, 0, 0, 0, 7, 0, 0, 2, 0, 0, 0, 0, 0x17 };
    uint8_t *to = store[u] + lba * 512;
    uint32_t sum = 0;

    memset(to, 0, 512);
    memcpy(to, start, sizeof start);
    for (int i = 0; i < 256; i += 4)
        sum -= (uint32_t)to[i] << 24 | to[i + 1] << 16 | to[i + 2] << 8 | to[i + 3];
    for (int i = 0; i < 4; i++)
        to[8 + i] = (uint8_t)(sum >> (24 - 8 * i));
}

int main(void)
{
    h6_ide_detach();
    check(!h6_ide_address(0xda201e) && !h6_ide_irq());
    h6_ide_attach_disk(0, size[0], rw);
    h6_ide_attach_disk(1, size[1], rw);
    h6_ide_write(0xdaa000, 0x80, 1);

    check(identify(0) == size[0] && identify(1) == size[1]);
    write_one(0, 100, 0x1000);
    write_one(1, 100, 0x2000);
    read_one(0, 100, 0x1000);
    read_one(1, 100, 0x2000);
    check(store[0][100 * 512] == 0x10 && store[1][100 * 512] == 0x20);

    /* the first drive does not call itself the last while there is a second; nothing else is touched */
    static uint8_t was[512];
    rdb_put(0, 0), rdb_put(0, 15), rdb_put(0, 16), rdb_put(1, 0);
    memcpy(was, store[0], 512);
    check(rdb_flags(0, 0) == 0x12 && rdb_flags(0, 15) == 0x12 && rdb_flags(0, 16) == 0x17 && rdb_flags(1, 0) == 0x17);
    check(!memcmp(was, store[0], 512));

    /* each drive's own limit */
    command(1, 5000, 1, 0x20);
    check((status() & 1) && h6_ide_read(REG(1), 1) == 0x10);
    select_unit(0);
    check(status() == 0x50);                    /* the other's error is not this one's */
    ack();
    read_one(0, 100, 0x1000);

    /* a pending interrupt is the drive's that raised it */
    command(1, 0, 1, 0xe7);
    select_unit(0);
    check(h6_ide_read(0xda8000, 1) == 0);
    select_unit(1);
    check(h6_ide_read(0xda8000, 1) == 0x80);
    ack();

    /* set multiple and the translation are each drive's own */
    command(0, 0, 4, 0xc6);
    ack();
    command(1, 0, 2, 0xc4);
    check(status() & 1);                        /* Device 1 was never told */
    command(1, 0, 4, 0x91);                     /* 1 head, 4 sectors */
    ack();
    command(0, 0, 4, 0xc4);
    check(status() == 0x58);
    for (int i = 0; i < 1024; i++)
        h6_ide_read(DATA, 2);
    ack();
    uint16_t w[256];
    command(0, 0, 1, 0xec);
    sector_in(w);
    ack();
    check(w[55] == 16 && w[56] == 63);
    command(1, 0, 1, 0xec);
    sector_in(w);
    ack();
    check(w[55] == 1 && w[56] == 4);

    /* soft reset and diagnostic reach both, and leave Device 0 selected */
    command(1, 9999, 1, 0x20);
    h6_ide_write(CTRL, 4, 1);
    h6_ide_write(CTRL, 0, 1);
    ack();
    check(h6_ide_read(REG(6), 1) == 0 && status() == 0x50 && h6_ide_read(REG(1), 1) == 1);
    select_unit(1);
    check(status() == 0x50 && h6_ide_read(REG(1), 1) == 1);
    command(1, 0, 1, 0x90);
    check(h6_ide_read(REG(6), 1) == 0 && h6_ide_irq() && h6_ide_read(0xda8000, 1) == 0x80);
    ack();

    /* where a command ended, for the next to go on from */
    for (int u = 0; u < 2; u++)
        ends_at_last(u, 0), ends_at_last(u, 1);

    /* Device 0 alone: Device 1 is silent */
    h6_ide_detach();
    h6_ide_attach_disk(0, size[0], rw);
    h6_ide_write(0xdaa000, 0x80, 1);
    select_unit(1);
    check(status() == 0 && h6_ide_read(CTRL, 1) == 0);
    command(1, 0, 1, 0xec);
    check(!h6_ide_irq() && status() == 0 && h6_ide_read(DATA, 2) == 0xffff);
    check(identify(0) == size[0]);
    check(rdb_flags(0, 0) == 0x17);             /* it is the last */

    /* Device 1 alone */
    h6_ide_detach();
    h6_ide_attach_disk(1, size[1], rw);
    h6_ide_write(0xdaa000, 0x80, 1);
    check(h6_ide_address(0xda201e));
    select_unit(0);
    check(status() == 0);
    check(identify(1) == size[1]);
    read_one(1, 100, 0x2000);

    printf("passed\n");
    return 0;
}
