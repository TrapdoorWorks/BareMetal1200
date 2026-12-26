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

#define SECTORS     120000
#define CLUSTERS    12000
#define FAT_SIZE    96          /* sectors, room for 12288 clusters */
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
static void add(uint32_t dir, uint32_t *used, const char *name, int is_dir, uint32_t first, uint32_t size,
                uint32_t valid, int contiguous)
{
    uint8_t *e = cluster(dir) + 32 * *used;
    int n = (int)strlen(name);

    if (v.exfat) {
        e[0] = 0x85;
        e[1] = 2;
        e[4] = is_dir ? 0x10 : 0x20;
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
    e[11] = is_dir ? 0x10 : 0x20;
    put(e + 20, first >> 16, 2);
    put(e + 26, first, 2);
    put(e + 28, is_dir ? 0 : size, 4);
    *used += 2;
}

/* a stick with three disks: split.adf in pieces, whole.adf in one (exFAT: without a chain), big.adf an HD one */
enum { SPLIT, WHOLE, BIG, FILES };

static struct file {
    const char *name;
    uint32_t size, step, first;
} files[FILES] = { { "split.adf", ADF_H6_DD, 2, 0 }, { "whole.adf", ADF_H6_DD, 1, 0 }, { "big.adf", ADF_H6_HD, 1, 0 } };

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
    for (int f = 0; f < FILES; f++) {
        struct file *file = &files[f];
        uint32_t n = (file->size / 512 + per - 1) / per;
        int contiguous = exfat && file->step == 1;
        file->first = take(n, file->step, !contiguous);
        for (uint32_t s = 0; s < file->size / 512; s++)
            for (int i = 0; i < 512; i++)
                image[(size_t)where(f, s) * 512 + i] = pattern(f, s * 512 + i);
        add(disks, &used, file->name, 0, file->first, file->size, file->size, contiguous);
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

static void timing(void)
{
    adf_h6_state_t st = { 0, 0, 1, 0 };

    build(1, PLAIN, 8);
    CHECK(insert(0, WHOLE, disk) == 0);
    CHECK(h6_adf_poll(0, &st, disk, 0) == 0);
    scribble(disk, 1, 1);
    st.dirty = 1, st.writes = 1;
    CHECK(h6_adf_poll(0, &st, disk, 1000) == 0);
    CHECK(h6_adf_poll(0, &st, disk, 4999) == 0 && !writes);             /* the motor runs */
    CHECK(h6_adf_poll(0, &st, disk, 5000) == 1 && writes == 1);         /* but not for ever */
    st.writes = 2;
    scribble(disk, 1, 2);
    CHECK(h6_adf_poll(0, &st, disk, 6000) == 0);
    st.motor = 0;
    CHECK(h6_adf_poll(0, &st, disk, 6499) == 0);
    st.writing = 1;
    CHECK(h6_adf_poll(0, &st, disk, 7000) == 0);
    st.writing = 0;
    write_limit = writes + 1;
    CHECK(h6_adf_poll(0, &st, disk, 7001) == -1);
    write_limit = 0;
    CHECK(h6_adf_poll(0, &st, disk, 7002) == 0);                        /* not at once again */
    CHECK(h6_adf_poll(0, &st, disk, 12001) == 1);
    st.writes = 3;                                                      /* across the clock's wrap */
    scribble(disk, 1, 3);
    CHECK(h6_adf_poll(0, &st, disk, 0xffffff00u) == 0);
    CHECK(h6_adf_poll(0, &st, disk, 0x200) == 1);
    h6_adf_close(0);
}

/* ---- with the chip core: the Amiga writes a track ---- */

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

static void core(void)
{
    aga_config_t cfg = { 0 };
    int dirty = 0;
    uint32_t size = 0;

    build(0, MBR, 8);
    aga_t *a = aga_create(chip, sizeof chip, &cfg);
    CHECK(a != 0);
    if (!a)
        return;
    CHECK(insert(0, SPLIT, disk) == 0);
    CHECK(aga_disk_insert(a, 0, disk, ADF_H6_DD, !h6_adf_writable(0)) == 0);

    /* motor on and DF0 selected, three cylinders in, lower head: track 7 */
    aga_disk_cia_prb(a, 0x7f);
    aga_disk_cia_prb(a, 0x75);
    for (int i = 0; i < 3; i++) {
        aga_disk_cia_prb(a, 0x70);
        aga_disk_cia_prb(a, 0x71);
    }
    aga_disk_cia_prb(a, 0x71);
    CHECK(aga_disk_motor(a, 0) && !aga_disk_motor(a, 1));

    uint8_t data[SPD * 512];
    for (int i = 0; i < SPD * 512; i++)
        data[i] = (uint8_t)(i * 11 + 3);
    mfm_track(0x1000, 7, data);
    run(a, 10);
    aga_write(a, 0xdff096, 0x8210, 2);              /* DMACON: DMAEN, DSKEN */
    aga_write(a, 0xdff020, 0x1000, 4);              /* DSKPT */
    aga_write(a, 0xdff024, 0xc000 | TRACK_WORDS, 2);
    aga_write(a, 0xdff024, 0xc000 | TRACK_WORDS, 2);
    run(a, 100);
    CHECK(aga_disk_writing(a) && !aga_disk_writes(a, 0));
    run(a, TRACK_WORDS / 2 + 10);
    CHECK(!aga_disk_writing(a) && aga_disk_writes(a, 0) == 1);

    const uint8_t *now = aga_disk_image(a, 0, &size, &dirty);
    CHECK(now && dirty && size == ADF_H6_DD);
    CHECK(now && !memcmp(now + 7 * SPD * 512, data, sizeof data));
    CHECK(now && !memcmp(now, disk, 7 * SPD * 512));
    CHECK(now && !memcmp(now + 8 * SPD * 512, disk + 8 * SPD * 512, ADF_H6_DD - 8 * SPD * 512));
    CHECK(aga_disk_swap(a, 0, disk, ADF_H6_DD, 0) == -4);

    memcpy(expect, image, (size_t)SECTORS * 512);
    aga_disk_cia_prb(a, 0xf9);
    aga_disk_cia_prb(a, 0xf1);                      /* selected with the motor line high: off */
    CHECK(!aga_disk_motor(a, 0));
    adf_h6_state_t st = { dirty, aga_disk_writes(a, 0), aga_disk_motor(a, 0), aga_disk_writing(a) };
    CHECK(h6_adf_poll(0, &st, now, 0) == 0);
    CHECK(h6_adf_poll(0, &st, now, 600) == 1);
    CHECK(only_the_file(SPLIT, now));
    aga_disk_clean(a, 0);
    aga_disk_image(a, 0, &size, &dirty);
    CHECK(!dirty);

    /* protected: a write reaches nothing and leaves the disk clean */
    aga_disk_protect(a, 0);
    memset(data, 0x77, sizeof data);
    mfm_track(0x1000, 7, data);
    aga_disk_cia_prb(a, 0x7f);
    aga_disk_cia_prb(a, 0x71);
    aga_write(a, 0xdff020, 0x1000, 4);
    aga_write(a, 0xdff024, 0xc000 | TRACK_WORDS, 2);
    aga_write(a, 0xdff024, 0xc000 | TRACK_WORDS, 2);
    run(a, TRACK_WORDS / 2 + 10);
    now = aga_disk_image(a, 0, &size, &dirty);
    CHECK(now && !dirty && aga_disk_writes(a, 0) == 1);
    CHECK(aga_disk_swap(a, 0, disk, ADF_H6_DD, 0) == 0);
    aga_destroy(a);
    h6_adf_close(0);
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
    timing();
    core();
    free(image);
    free(expect);
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
