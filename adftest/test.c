/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Test h6/adf_h6.c on a PC, and with it the chip core's disk writes. FAT32 and exFAT sticks are built here, in memory,
 * so no mkfs is needed. After each save the whole stick is compared with what it should be, so a write anywhere else is
 * seen. Run by run.sh.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "adf_h6.h"
#include "aga/chipset.h"

#define SECTORS     170000
#define CLUSTERS    20000
#define FAT_SIZE    160         /* sectors, room for 20480 clusters */
#define SPD         11

static uint8_t *image, *expect;
static uint32_t writes, write_limit;    /* write_limit: the write of this number fails, half done; 0: none */
static int checks, failures;

#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static int raw(uint32_t lba, uint32_t count, void *data, int write)
{
    if (!count || lba >= SECTORS || count > SECTORS - lba)
        return -1;
    if (!write) {
        memcpy(data, image + (size_t)lba * 512, (size_t)count * 512);
        return 0;
    }
    if (++writes == write_limit) {
        memset(image + (size_t)lba * 512, 0x5a, (size_t)count * 256);
        return -1;
    }
    memcpy(image + (size_t)lba * 512, data, (size_t)count * 512);
    return 0;
}

static int share_raw(uint32_t lba, uint32_t count, void *data)
{
    return raw(lba, count, data, 0);
}

static void put(uint8_t *p, uint64_t v, int n)
{
    while (n--) {
        *p++ = (uint8_t)v;
        v >>= 8;
    }
}

/* ---- building a volume ---- */

static struct {
    int exfat;
    uint32_t base, per, fat, heap, next;
} v;

static uint8_t *cluster(uint32_t c)
{
    return image + (size_t)(v.heap + (c - 2) * v.per) * 512;
}

static void link_fat(uint32_t c, uint32_t n)
{
    put(image + (size_t)v.fat * 512 + 4 * c, n, 4);
}

static uint32_t end_mark(void)
{
    return v.exfat ? 0xffffffffu : 0x0fffffffu;
}

static uint32_t take(uint32_t n, uint32_t step, int chain)
{
    uint32_t first = v.next;
    for (uint32_t i = 0; i < n; i++)
        if (chain)
            link_fat(first + i * step, i + 1 < n ? first + (i + 1) * step : end_mark());
    v.next += n * step + 1;
    return first;
}

static void format(int exfat, uint32_t base, uint32_t per)
{
    uint32_t reserved = 32, total = reserved + FAT_SIZE + CLUSTERS * per;
    uint8_t *b = image + (size_t)base * 512;
    int shift = 0;

    v.exfat = exfat;
    v.base = base;
    v.per = per;
    v.fat = base + reserved;
    v.heap = base + reserved + FAT_SIZE;
    v.next = 3;
    put(b + 510, 0xaa55, 2);
    if (exfat) {
        while (1u << shift < per)
            shift++;
        memcpy(b + 3, "EXFAT   ", 8);
        put(b + 72, total, 8);
        put(b + 80, reserved, 4);
        put(b + 84, FAT_SIZE, 4);
        put(b + 88, reserved + FAT_SIZE, 4);
        put(b + 92, CLUSTERS, 4);
        put(b + 96, 2, 4);
        b[108] = 9;
        b[109] = (uint8_t)shift;
        b[110] = 1;
    } else {
        memcpy(b + 82, "FAT32   ", 8);
        put(b + 11, 512, 2);
        b[13] = (uint8_t)per;
        put(b + 14, reserved, 2);
        b[16] = 1;
        put(b + 32, total, 4);
        put(b + 36, FAT_SIZE, 4);
        put(b + 44, 2, 4);
    }
    link_fat(2, end_mark());
}

/* a name of up to 13 characters into a directory cluster, at entry *used */
static int lock_next;       /* the next file gets the read-only attribute */

static void add(uint32_t dir, uint32_t *used, const char *name, int is_dir, uint32_t first, uint32_t size,
                uint32_t valid, int contiguous)
{
    uint8_t *e = cluster(dir) + 32 * *used;
    int n = (int)strlen(name);

    if (v.exfat) {
        e[0] = 0x85;
        e[1] = 2;
        e[4] = is_dir ? 0x10 : lock_next ? 0x21 : 0x20;
        e[32] = 0xc0;
        e[33] = contiguous ? 3 : 1;
        e[35] = (uint8_t)n;
        put(e + 40, valid, 8);
        put(e + 52, first, 4);
        put(e + 56, size, 8);
        e[64] = 0xc1;
        for (int k = 0; k < n; k++)
            put(e + 66 + 2 * k, (uint8_t)name[k], 2);
        uint16_t sum = 0;
        for (int i = 0; i < 96; i++)
            if (i != 2 && i != 3)
                sum = (uint16_t)((sum >> 1 | sum << 15) + e[i]);
        put(e + 2, sum, 2);
        *used += 3;
        return;
    }
    static const uint8_t place[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    static int serial;
    char s[12];
    uint8_t sum = 0;
    snprintf(s, sizeof s, "Z%07dBIN", ++serial);
    for (int k = 0; k < 11; k++)
        sum = (uint8_t)((sum >> 1 | sum << 7) + (uint8_t)s[k]);
    e[0] = 0x41;
    e[11] = 0x0f;
    e[13] = sum;
    for (int k = 0; k < 13; k++)
        put(e + place[k], k < n ? (uint8_t)name[k] : k == n ? 0 : 0xffff, 2);
    e += 32;
    memcpy(e, s, 11);
    e[11] = is_dir ? 0x10 : lock_next ? 0x21 : 0x20;
    put(e + 20, first >> 16, 2);
    put(e + 26, first, 2);
    put(e + 28, is_dir ? 0 : size, 4);
    *used += 2;
}

/* a stick with disks: split.adf in pieces, whole.adf in one (exFAT: without a chain), big.adf an HD one, locked.adf
 * read-only, and games/deep.adf a folder further down, also in pieces */
enum { SPLIT, WHOLE, BIG, LOCKED, DEEP, FILES };

static struct file {
    const char *name;
    uint32_t size, step, first;
} files[FILES] = { { "split.adf", ADF_H6_DD, 2, 0 }, { "whole.adf", ADF_H6_DD, 1, 0 }, { "big.adf", ADF_H6_HD, 1, 0 },
                   { "locked.adf", ADF_H6_DD, 1, 0 }, { "games/deep.adf", ADF_H6_DD, 3, 0 } };

/* where sector s of a file is, worked out from how the stick was built, not by the code under test */
static uint32_t where(int f, uint32_t s)
{
    return v.heap + (files[f].first + s / v.per * files[f].step - 2) * v.per + s % v.per;
}

static uint8_t pattern(int f, uint32_t i)
{
    return (uint8_t)(i * 7 + (i >> 9) * 13 + f * 31);
}

enum { PLAIN, MBR, GPT };

static void build(int exfat, int table, uint32_t per)
{
    uint32_t base = table ? 2048 : 0, used = 0;

    memset(image, 0, (size_t)SECTORS * 512);
    format(exfat, base, per);
    if (table) {
        put(image + 510, 0xaa55, 2);
        image[446 + 4] = table == GPT ? 0xee : 0x0c;
        put(image + 446 + 8, table == GPT ? 1 : base, 4);
    }
    if (table == GPT) {
        memcpy(image + 512, "EFI PART", 8);
        put(image + 512 + 72, 2, 8);
        put(image + 512 + 80, 128, 4);
        put(image + 512 + 84, 128, 4);
        put(image + 1024 + 32, base, 8);
    }
    uint32_t metal = take(1, 1, 1), disks = take(1, 1, 1);
    add(2, &used, "baremetal", 1, metal, per * 512, per * 512, 0);
    used = 0;
    add(metal, &used, "floppies", 1, disks, per * 512, per * 512, 0);
    used = 0;
    uint32_t games = take(1, 1, 1), deep = 0;
    add(disks, &used, "games", 1, games, per * 512, per * 512, 0);
    for (int f = 0; f < FILES; f++) {
        struct file *file = &files[f];
        uint32_t n = (file->size / 512 + per - 1) / per;
        int contiguous = exfat && file->step == 1;
        file->first = take(n, file->step, !contiguous);
        for (uint32_t s = 0; s < file->size / 512; s++)
            for (int i = 0; i < 512; i++)
                image[(size_t)where(f, s) * 512 + i] = pattern(f, s * 512 + i);
        lock_next = f == LOCKED;
        if (f == DEEP)
            add(games, &deep, "deep.adf", 0, file->first, file->size, file->size, contiguous);
        else
            add(disks, &used, file->name, 0, file->first, file->size, file->size, contiguous);
        lock_next = 0;
    }
    writes = write_limit = 0;
}

/* ---- the tests ---- */

static uint8_t disk[ADF_H6_HD], other[ADF_H6_HD];

static int find(int f, share_entry_t *entry)
{
    char path[64];
    snprintf(path, sizeof path, "baremetal/floppies/%s", files[f].name);
    return !share_open(share_raw) && share_lookup(0, path, entry) == 1;
}

/* read a file as floppy_h6.c does, and open it for saving */
static int insert(int drive, int f, uint8_t *to)
{
    share_entry_t entry;
    if (!find(f, &entry) || share_read(&entry, 0, to, files[f].size) != (int32_t)files[f].size)
        return -100;
    return h6_adf_open(drive, raw, &entry, to, files[f].size);
}

static void scribble(uint8_t *d, uint32_t s, uint8_t with)
{
    for (int i = 0; i < 512; i++)
        d[s * 512 + i] = (uint8_t)(with + i);
}

/* the stick is what it was before the save, but for the file's sectors, which hold the disk */
static int only_the_file(int f, const uint8_t *d)
{
    for (uint32_t s = 0; s < files[f].size / 512; s++)
        memcpy(expect + (size_t)where(f, s) * 512, d + s * 512, 512);
    return !memcmp(expect, image, (size_t)SECTORS * 512);
}

static void saving(void)
{
    for (int exfat = 0; exfat < 2; exfat++)
        for (int table = PLAIN; table <= GPT; table++)
            for (uint32_t per = 1; per <= 8; per *= 8) {
                build(exfat, table, per);
                for (int f = 0; f < FILES; f++) {
                    if (f == LOCKED)
                        continue;
                    uint32_t n = files[f].size / 512;
                    CHECK(insert(0, f, disk) == 0);
                    CHECK(h6_adf_writable(0));
                    writes = 0;
                    CHECK(h6_adf_save(0, disk) == 0);
                    CHECK(!writes);                         /* nothing changed, nothing written */
                    memcpy(expect, image, (size_t)SECTORS * 512);
                    scribble(disk, 0, 1);
                    scribble(disk, n - 1, 2);
                    for (uint32_t s = 100; s < 190; s++)
                        scribble(disk, s, (uint8_t)s);
                    CHECK(h6_adf_save(0, disk) == 0);
                    CHECK(only_the_file(f, disk));
                    share_entry_t entry;
                    CHECK(find(f, &entry) && share_read(&entry, 0, other, files[f].size) == (int32_t)files[f].size);
                    CHECK(!memcmp(other, disk, files[f].size));
                    writes = 0;
                    CHECK(h6_adf_save(0, disk) == 0 && !writes);
                    h6_adf_close(0);
                }
            }
}

static void refusing(void)
{
    share_entry_t entry, bad;

    for (int exfat = 0; exfat < 2; exfat++) {
        build(exfat, MBR, 1);
        CHECK(find(SPLIT, &entry));
        CHECK(share_read(&entry, 0, disk, ADF_H6_DD) == (int32_t)ADF_H6_DD);
        CHECK(h6_adf_open(0, raw, &entry, disk, 1000) == -1);
        bad = entry;
        bad.valid = 512;
        CHECK(h6_adf_open(0, raw, &bad, disk, ADF_H6_DD) == -1);
        bad = entry;
        bad.cluster = 1;
        CHECK(h6_adf_open(0, raw, &bad, disk, ADF_H6_DD) == -1);
        disk[5000] ^= 1;                                    /* the image is not what the sectors hold */
        CHECK(h6_adf_open(0, raw, &entry, disk, ADF_H6_DD) == -1);
        CHECK(!h6_adf_writable(0) && h6_adf_save(0, disk) == -2);
        disk[5000] ^= 1;

        link_fat(files[SPLIT].first + 1759 * 2, files[SPLIT].first);        /* a circle */
        CHECK(h6_adf_open(0, raw, &entry, disk, ADF_H6_DD) == -1);
        uint32_t first = files[SPLIT].first;                /* its chain: every second cluster */
        link_fat(first + 1759 * 2, end_mark());
        CHECK(h6_adf_open(0, raw, &entry, disk, ADF_H6_DD) == 0);
        link_fat(first + 100, end_mark());                  /* too short */
        CHECK(h6_adf_open(0, raw, &entry, disk, ADF_H6_DD) == -1);
        link_fat(first + 100, first + 102);
        CHECK(h6_adf_open(0, raw, &entry, disk, ADF_H6_DD) == 0);
        link_fat(first + 200, 0);                           /* a free cluster */
        CHECK(h6_adf_open(0, raw, &entry, disk, ADF_H6_DD) == -1);

        build(exfat, PLAIN, 8);                             /* one file in both drives */
        CHECK(insert(0, WHOLE, disk) == 0);
        CHECK(insert(1, WHOLE, other) == -1);
        CHECK(insert(1, SPLIT, other) == 0);
        CHECK(insert(0, WHOLE, disk) == 0);                 /* again into the same one */
        h6_adf_close(0);
        h6_adf_close(1);
        CHECK(writes == 0);
    }
}

static void changed_stick(void)
{
    for (int exfat = 0; exfat < 2; exfat++) {
        build(exfat, PLAIN, 8);
        CHECK(insert(0, SPLIT, disk) == 0);
        image[100] ^= 1;                                    /* another volume: its boot sector differs */
        scribble(disk, 3, 9);
        CHECK(h6_adf_save(0, disk) == -2 && !writes && !h6_adf_writable(0));

        build(exfat, PLAIN, 8);
        CHECK(insert(0, SPLIT, disk) == 0);
        image[(size_t)where(SPLIT, 1000) * 512] ^= 1;       /* something else is there now */
        scribble(disk, 3, 9);
        scribble(disk, 1000, 9);
        CHECK(h6_adf_save(0, disk) == -2 && !writes);       /* not even the sector that was fine */

        for (uint32_t fail = 1; fail <= 3; fail++) {        /* the stick fails part way, then answers again */
            build(exfat, PLAIN, 1);
            CHECK(insert(0, SPLIT, disk) == 0);
            memcpy(expect, image, (size_t)SECTORS * 512);
            scribble(disk, 10, 1);
            scribble(disk, 500, 2);
            scribble(disk, 900, 3);
            write_limit = fail;
            CHECK(h6_adf_save(0, disk) == -1);
            CHECK(h6_adf_writable(0));
            write_limit = 0;
            CHECK(h6_adf_save(0, disk) == 0);
            CHECK(only_the_file(SPLIT, disk));
            h6_adf_close(0);
        }
    }
}

/* ---- with the chip core: the Amiga writes a track, and it is saved ---- */

#define TRACK_WORDS 6815        /* a gap and eleven sectors, more than a turn */

static uint8_t chip[1 << 19];

static void word(uint32_t *at, uint16_t w)
{
    chip[*at] = w >> 8;
    chip[*at + 1] = w & 255;
    *at += 2;
}

/* odd bits of all longs, then even bits, as AmigaDOS lays them out; no clock bits, which no reader of data needs */
static void halves(uint32_t *at, const uint8_t *in, int longs, uint32_t *sum)
{
    for (int half = 1; half >= 0; half--)
        for (int i = 0; i < longs; i++) {
            uint32_t x = (uint32_t)in[4 * i] << 24 | (uint32_t)in[4 * i + 1] << 16 | in[4 * i + 2] << 8 | in[4 * i + 3];
            x = (x >> half) & 0x55555555;
            *sum ^= x;
            word(at, (uint16_t)(x >> 16));
            word(at, (uint16_t)x);
        }
}

static void mfm_track(uint32_t start, int track, const uint8_t *data)
{
    uint32_t at = start;

    while (at < start + 2 * (TRACK_WORDS - SPD * 544))
        word(&at, 0xaaaa);
    for (int s = 0; s < SPD; s++) {
        uint8_t info[4] = { 0xff, (uint8_t)track, (uint8_t)s, (uint8_t)(SPD - s) }, label[16] = { 0 }, b[4];
        uint32_t header = 0, sum = 0, none = 0;
        word(&at, 0xaaaa);
        word(&at, 0xaaaa);
        word(&at, 0x4489);
        word(&at, 0x4489);
        halves(&at, info, 1, &header);
        halves(&at, label, 4, &header);
        put(b, __builtin_bswap32(header), 4);
        halves(&at, b, 1, &none);
        uint32_t sum_at = at;
        at += 8;
        halves(&at, data + s * 512, 128, &sum);
        put(b, __builtin_bswap32(sum), 4);
        halves(&sum_at, b, 1, &none);
    }
}

static void run(aga_t *a, int lines)
{
    while (lines--)
        aga_run_line(a);
}

/* drive's select line low (bit 3 + drive), motor on, lower head: CIA-B PRB as trackdisk.device moves it */
static void motor_on(aga_t *a, int drive)
{
    aga_disk_cia_prb(a, 0x7f);
    aga_disk_cia_prb(a, (uint8_t)(0x79 & ~(8 << drive)));
}

static void step_in(aga_t *a, int drive, int times)
{
    uint8_t sel = (uint8_t)(0x79 & ~(8 << drive));
    while (times--) {
        aga_disk_cia_prb(a, sel & ~1);
        aga_disk_cia_prb(a, sel);
    }
}

static uint8_t data[SPD * 512];

static void fill_data(uint8_t with)
{
    for (int i = 0; i < SPD * 512; i++)
        data[i] = (uint8_t)(i * 11 + with);
}

static void start_write(aga_t *a, int track)
{
    mfm_track(0x1000, track, data);
    run(a, 10);
    aga_write(a, 0xdff096, 0x8210, 2);              /* DMACON: DMAEN, DSKEN */
    aga_write(a, 0xdff020, 0x1000, 4);              /* DSKPT */
    aga_write(a, 0xdff024, 0x4000, 2);
    aga_write(a, 0xdff024, 0xc000 | TRACK_WORDS, 2);
    aga_write(a, 0xdff024, 0xc000 | TRACK_WORDS, 2);
}

static void write_track(aga_t *a, int track)
{
    start_write(a, track);
    run(a, TRACK_WORDS / 2 + 20);
}

/* the track as it is on the stick now, read the way the boot would */
static int on_stick(int f, int track, const uint8_t *want)
{
    for (int s = 0; s < SPD; s++)
        if (memcmp(image + (size_t)where(f, track * SPD + s) * 512, want + s * 512, 512))
            return 0;
    return 1;
}

/* as floppy_h6.c does it: saved, then read, then put */
static int change(aga_t *a, int drive, int f, int at_once)
{
    share_entry_t entry;
    if (h6_disk_ready(a, drive))
        return -2;
    if (!find(f, &entry) || share_read(&entry, 0, other, files[f].size) != (int32_t)files[f].size)
        return -100;
    return h6_disk_put(a, drive, raw, &entry, other, files[f].size, at_once);
}

static int dirty_disk(aga_t *a, int drive)
{
    uint32_t size;
    int dirty = 0;
    return aga_disk_image(a, drive, &size, &dirty) && dirty;
}

static aga_t *machine(int exfat, uint32_t per)
{
    static aga_t *a;
    aga_config_t cfg = { 0 };

    if (a)
        aga_destroy(a);
    for (int d = 0; d < ADF_H6_DRIVES; d++)
        h6_adf_close(d);
    build(exfat, MBR, per);
    memset(chip, 0, sizeof chip);
    a = aga_create(chip, sizeof chip, &cfg);
    if (!a)
        exit(1);
    aga_disk_connect(a, 4);
    return a;
}

static void core(void)
{
    for (int exfat = 0; exfat < 2; exfat++) {
        /* each of the four drives, a subfolder among them */
        static const int in[4] = { SPLIT, WHOLE, DEEP, BIG };
        aga_t *a = machine(exfat, 8);
        for (int d = 0; d < 3; d++)
            CHECK(change(a, d, in[d], 1) == 0 && h6_adf_writable(d));
        CHECK(h6_disk_poll(a, 0) == 0 && !writes);
        for (int d = 0; d < 3; d++) {
            motor_on(a, d);
            step_in(a, d, 3);
            CHECK(aga_disk_motor(a, d));
            fill_data((uint8_t)(d + 1));
            memcpy(expect, image, (size_t)SECTORS * 512);
            start_write(a, 7);
            run(a, 100);
            CHECK(aga_disk_writing(a) && !dirty_disk(a, d) && h6_disk_busy(a, 0));
            run(a, TRACK_WORDS / 2 + 10);
            CHECK(!aga_disk_writing(a) && dirty_disk(a, d) && h6_disk_busy(a, 0));
            CHECK(h6_disk_poll(a, 1000 + d) == 1);
            CHECK(!dirty_disk(a, d) && on_stick(in[d], 7, data) && !h6_disk_busy(a, 0) && h6_disk_busy(a, 1));
            for (int s = 0; s < SPD; s++)
                memcpy(expect + (size_t)where(in[d], 7 * SPD + s) * 512, data + s * 512, 512);
            CHECK(!memcmp(expect, image, (size_t)SECTORS * 512));       /* and nothing else on the stick */
        }

        /* a read-only file is a protected disk */
        a = machine(exfat, 8);
        CHECK(change(a, 0, LOCKED, 1) == 0 && !h6_adf_writable(0));
        motor_on(a, 0);
        uint8_t bits = 0xff;
        CHECK(aga_disk_cia_pra(a, &bits) && !(bits & 0x08));
        fill_data(9);
        write_track(a, 1);
        CHECK(!dirty_disk(a, 0) && h6_disk_poll(a, 0) == 0 && !writes);

        /* one file in two drives: the second is protected; released, it can move and stay writable */
        a = machine(exfat, 8);
        CHECK(change(a, 0, WHOLE, 1) == 0 && change(a, 1, WHOLE, 1) == 0);
        CHECK(h6_adf_writable(0) && !h6_adf_writable(1));
        motor_on(a, 1);
        fill_data(3);
        write_track(a, 1);
        CHECK(!dirty_disk(a, 1) && h6_disk_poll(a, 0) == 0 && !writes);
        CHECK(change(a, 1, SPLIT, 1) == 0 && h6_adf_writable(1));
        CHECK(h6_disk_release(a, 0) == 0 && h6_disk_release(a, 1) == 0);    /* and now they change places */
        CHECK(change(a, 0, SPLIT, 0) == 0 && change(a, 1, WHOLE, 0) == 0);
        CHECK(h6_adf_writable(0) && h6_adf_writable(1));
        run(a, 9000);                                   /* the drives are empty for a moment */
        CHECK(aga_disk_inserted(a, 0) && aga_disk_inserted(a, 1));

        /* swapped and ejected before the machine has had a turn to save */
        for (int how = 0; how < 3; how++) {
            a = machine(exfat, 8);
            CHECK(change(a, 0, SPLIT, 1) == 0);
            motor_on(a, 0);
            fill_data((uint8_t)(20 + how));
            write_track(a, 1);
            CHECK(dirty_disk(a, 0));
            if (how == 0)
                CHECK(change(a, 0, WHOLE, 0) == 0);
            else if (how == 1)
                CHECK(h6_disk_take(a, 0) == 0);
            else
                CHECK(change(a, 0, SPLIT, 0) == 0);     /* the same file again: the new copy has the write */
            CHECK(on_stick(SPLIT, 1, data));
            if (how == 2) {
                uint32_t size;
                run(a, 9000);
                const uint8_t *now = aga_disk_image(a, 0, &size, 0);
                CHECK(now && !memcmp(now + SPD * 512, data, sizeof data));
            }
        }

        /* and in the middle of a write: it is finished first */
        for (int how = 0; how < 2; how++) {
            a = machine(exfat, 8);
            CHECK(change(a, 0, SPLIT, 1) == 0);
            motor_on(a, 0);
            fill_data((uint8_t)(30 + how));
            aga_write(a, 0xdff09a, 0xc002, 2);
            start_write(a, 1);
            run(a, 200);
            CHECK(aga_disk_writing(a));
            CHECK(how ? h6_disk_take(a, 0) == 0 : change(a, 0, WHOLE, 0) == 0);
            CHECK(!aga_disk_writing(a) && on_stick(SPLIT, 1, data));
        }

        /* the stick fails: the disk stays, is tried again later, and only asking twice to eject throws it away */
        a = machine(exfat, 8);
        CHECK(change(a, 0, SPLIT, 1) == 0);
        motor_on(a, 0);
        fill_data(40);
        write_track(a, 1);
        write_limit = 1;
        CHECK(h6_disk_poll(a, 100) == -1 && dirty_disk(a, 0));
        write_limit = 0;
        CHECK(h6_disk_poll(a, 101) == 0 && dirty_disk(a, 0));              /* not at once again */
        CHECK(h6_disk_poll(a, 5100) == 1 && !dirty_disk(a, 0) && on_stick(SPLIT, 1, data));
        fill_data(41);
        write_track(a, 1);
        write_limit = writes + 1;
        CHECK(change(a, 0, WHOLE, 0) == -2 && dirty_disk(a, 0) && h6_adf_writable(0));
        write_limit = writes + 1;
        CHECK(h6_disk_release(a, 0) == -1 && h6_adf_writable(0));
        write_limit = writes + 1;
        CHECK(h6_disk_take(a, 0) == -1 && aga_disk_inserted(a, 0) && dirty_disk(a, 0));
        write_limit = writes + 1;
        CHECK(h6_disk_take(a, 0) == 0 && !aga_disk_inserted(a, 0));
        write_limit = 0;

        /* the stick is not what it was: nothing written, and the disk is protected from then on */
        a = machine(exfat, 8);
        CHECK(change(a, 0, SPLIT, 1) == 0);
        motor_on(a, 0);
        image[(size_t)where(SPLIT, SPD) * 512] ^= 1;
        fill_data(50);
        write_track(a, 1);
        CHECK(h6_disk_poll(a, 0) == -2 && !writes && !dirty_disk(a, 0) && !h6_adf_writable(0));
        CHECK(aga_disk_cia_pra(a, &bits) && !(bits & 0x08));
        write_track(a, 1);
        CHECK(!dirty_disk(a, 0));

        /* with no drive selected the head writes nothing */
        a = machine(exfat, 8);
        CHECK(change(a, 0, SPLIT, 1) == 0);
        motor_on(a, 0);
        fill_data(60);
        start_write(a, 1);
        aga_disk_cia_prb(a, 0x7f);
        run(a, TRACK_WORDS / 2 + 20);
        memcpy(expect, image, (size_t)SECTORS * 512);
        h6_disk_poll(a, 0);
        CHECK(!aga_disk_writing(a) && !writes && !memcmp(expect, image, (size_t)SECTORS * 512));
    }
}

/*
 * The power goes at the n-th sector of a save: whatever n is, everything outside the file is as it was, each of the
 * file's sectors is the old one or the new one, and the stick still reads as before
 */
static uint32_t cut_after, sectors_written;

static int cut_raw(uint32_t lba, uint32_t count, void *to, int write)
{
    if (!write)
        return raw(lba, count, to, 0);
    for (uint32_t i = 0; i < count; i++, sectors_written++) {
        if (sectors_written >= cut_after)
            return -1;
        memcpy(image + (size_t)(lba + i) * 512, (uint8_t *)to + i * 512, 512);
    }
    return 0;
}

static void power_cut(void)
{
    static const uint32_t changed[] = { 0, 1, 2, 30, 31, 32, 33, 34, 700, 880, 881, 1759 };
    const uint32_t n = sizeof changed / sizeof *changed;
    static uint8_t before[ADF_H6_DD];

    for (int exfat = 0; exfat < 2; exfat++)
        for (cut_after = 0; cut_after <= n; cut_after++) {
            share_entry_t entry;
            build(exfat, GPT, 8);
            CHECK(find(SPLIT, &entry) && share_read(&entry, 0, disk, ADF_H6_DD) == (int32_t)ADF_H6_DD);
            CHECK(h6_adf_open(0, cut_raw, &entry, disk, ADF_H6_DD) == 0);
            memcpy(before, disk, ADF_H6_DD);
            memcpy(expect, image, (size_t)SECTORS * 512);
            for (uint32_t i = 0; i < n; i++)
                scribble(disk, changed[i], 0x77);
            sectors_written = 0;
            CHECK(h6_adf_save(0, disk) == (cut_after < n ? -1 : 0));
            h6_adf_close(0);                        /* the power is off */
            for (uint32_t i = 0; i < n; i++)
                memcpy(expect + (size_t)where(SPLIT, changed[i]) * 512,
                       (i < cut_after ? disk : before) + changed[i] * 512, 512);
            CHECK(!memcmp(expect, image, (size_t)SECTORS * 512));
            CHECK(find(SPLIT, &entry) && entry.size == ADF_H6_DD && share_read(&entry, 0, other, ADF_H6_DD) ==
                  (int32_t)ADF_H6_DD);
            CHECK(h6_adf_open(0, raw, &entry, other, ADF_H6_DD) == 0);  /* and after the restart it is writable */
            h6_adf_close(0);
        }
}

int main(void)
{
    image = malloc((size_t)SECTORS * 512);
    expect = malloc((size_t)SECTORS * 512);
    if (!image || !expect)
        return 1;
    saving();
    refusing();
    changed_stick();
    core();
    power_cut();
    free(image);
    free(expect);
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
