/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Test h6/share_h6.c on a PC. The FAT32 and exFAT images are built here, in memory, so no mkfs is needed; then they are
 * damaged on purpose and at random. Run by run.sh.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "share_h6.h"

#define SECTORS     16384       /* 8 MB of "stick" */
#define CLUSTERS    2000
#define FAT_SIZE    32          /* sectors, room for 4096 clusters */
#define EOC         0x0fffffffu
#define XEOC        0xffffffffu

static uint8_t *image, *pristine;
static uint32_t image_sectors = SECTORS, reads, fail_after;
static int checks, failures;

#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static int raw(uint32_t lba, uint32_t count, void *data)
{
    reads++;
    if (fail_after && reads >= fail_after)
        return -1;
    if (!count || lba >= image_sectors || count > image_sectors - lba)
        return -1;
    memcpy(data, image + (size_t)lba * 512, (size_t)count * 512);
    return 0;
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
    uint32_t base, per, fat, heap, next, clusters;
} v;

static uint8_t *cluster(uint32_t c)
{
    return image + (size_t)(v.heap + (c - 2) * v.per) * 512;
}

static void link_fat(uint32_t c, uint32_t n)
{
    put(image + (size_t)v.fat * 512 + 4 * c, n, 4);
}

/* n clusters; step 1: one after another, 2: with gaps (fragmented). chain: write the table */
static uint32_t take(uint32_t n, uint32_t step, int chain)
{
    uint32_t first = v.next;
    for (uint32_t i = 0; i < n; i++)
        if (chain)
            link_fat(first + i * step, i + 1 < n ? first + (i + 1) * step : v.exfat ? XEOC : EOC);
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
    v.clusters = CLUSTERS;
    v.next = 3;                 /* 2: the root */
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
    link_fat(2, exfat ? XEOC : EOC);
}

/* a directory being filled: grows by a cluster (not next to the last) when full */
typedef struct {
    uint32_t first, last, used;
} dir_t;

static uint8_t *slot(dir_t *d)
{
    if (d->used == v.per * 16) {
        uint32_t c = v.next;
        v.next += 2;
        link_fat(d->last, c);
        link_fat(c, v.exfat ? XEOC : EOC);
        d->last = c;
        d->used = 0;
    }
    return cluster(d->last) + 32 * d->used++;
}

#define STAMP(y, mo, d, h, mi, s) \
    ((uint32_t)((y) - 1980) << 25 | (mo) << 21 | (d) << 16 | (h) << 11 | (mi) << 5 | (s) / 2)

static const uint32_t stamp = STAMP(2024, 3, 1, 13, 45, 30);

static uint8_t *fat_short(dir_t *d, const char *name11, int attr, uint32_t first, uint32_t size, int flags)
{
    uint8_t *e = slot(d);
    memcpy(e, name11, 11);
    e[11] = (uint8_t)attr;
    e[12] = (uint8_t)flags;
    put(e + 20, first >> 16, 2);
    put(e + 22, stamp, 4);
    put(e + 26, first, 2);
    put(e + 28, size, 4);
    return e;
}

static int units(const char *latin1, const uint16_t *wide, uint16_t *out)
{
    int n = 0;
    if (wide)
        while (wide[n])
            out[n] = wide[n], n++;
    else
        while (latin1[n])
            out[n] = (uint8_t)latin1[n], n++;
    return n;
}

/* returns the file entry (FAT: the short entry; exFAT: the 0x85) so tests can damage it */
static uint8_t *add_wide(dir_t *d, const char *name, const uint16_t *wide, int is_dir, uint32_t first, uint64_t size,
                         uint64_t valid, int contiguous)
{
    static const uint8_t place[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    static int serial;
    uint16_t u[256];
    int n = units(name, wide, u);

    if (!v.exfat) {
        char s[12];
        uint8_t sum = 0;
        int pieces = (n + 12) / 13;
        snprintf(s, sizeof s, "Z%07dBIN", ++serial);
        for (int k = 0; k < 11; k++)
            sum = (uint8_t)((sum >> 1 | sum << 7) + (uint8_t)s[k]);
        for (int p = pieces; p; p--) {
            uint8_t *e = slot(d);
            e[0] = (uint8_t)(p | (p == pieces ? 0x40 : 0));
            e[11] = 0x0f;
            e[13] = sum;
            for (int k = 0; k < 13; k++) {
                int i = (p - 1) * 13 + k;
                put(e + place[k], i < n ? u[i] : i == n ? 0 : 0xffff, 2);
            }
        }
        return fat_short(d, s, is_dir ? 0x10 : 0x20, first, is_dir ? 0 : (uint32_t)size, 0);
    }

    int names = (n + 14) / 15;
    uint8_t *set[20], *file = set[0] = slot(d);
    for (int i = 1; i < 2 + names; i++)
        set[i] = slot(d);
    file[0] = 0x85;
    file[1] = (uint8_t)(1 + names);
    file[4] = is_dir ? 0x10 : 0x20;
    put(file + 12, stamp, 4);
    set[1][0] = 0xc0;
    set[1][1] = (uint8_t)(contiguous ? 3 : 1);
    set[1][3] = (uint8_t)n;
    put(set[1] + 8, valid, 8);
    put(set[1] + 20, first, 4);
    put(set[1] + 24, size, 8);
    for (int p = 0; p < names; p++) {
        set[2 + p][0] = 0xc1;
        for (int k = 0; k < 15 && p * 15 + k < n; k++)
            put(set[2 + p] + 2 + 2 * k, u[p * 15 + k], 2);
    }
    uint16_t sum = 0;
    for (int i = 0; i < 2 + names; i++)
        for (int k = 0; k < 32; k++)
            if (i || (k != 2 && k != 3))
                sum = (uint16_t)((sum >> 1 | sum << 15) + set[i][k]);
    put(file + 2, sum, 2);
    return file;
}

static uint8_t pattern(int k, uint32_t i)
{
    return (uint8_t)(i * 7 + (i >> 9) * 13 + k * 31);
}

/* a file's data, in clusters step apart */
static uint32_t content(int k, uint32_t size, uint32_t step, int chain)
{
    uint32_t bytes = v.per * 512, n = (size + bytes - 1) / bytes;
    if (!n)
        return 0;
    uint32_t first = take(n, step, chain);
    for (uint32_t i = 0; i < size; i++)
        cluster(first + i / bytes * step)[i % bytes] = pattern(k, i);
    return first;
}

static dir_t new_dir(void)
{
    dir_t d = { 0, 0, 0 };
    d.first = d.last = take(1, 1, 1);
    return d;
}

static const uint16_t wide_name[] = { 'G', 'r', 0xfc, 0x3a9, '.', 't', 'x', 't', 0 };

#define BIG     20000
#define SPLIT   33333
#define MANY    60

static struct {
    uint32_t big, split, part, shared, many;
    uint8_t *big_entry, *split_entry, *shared_entry;
    char longest[256];
} made;

static void add_file(dir_t *d, const char *name, uint32_t first, uint32_t size)
{
    add_wide(d, name, 0, 0, first, size, size, 0);
}

static void build(int exfat, uint32_t base, uint32_t per)
{
    dir_t root = { 2, 2, 0 }, metal, shared, sub, many;
    uint8_t *e;

    memset(image, 0, (size_t)SECTORS * 512);
    format(exfat, base, per);

    if (exfat) {
        e = slot(&root);
        e[0] = 0x83;                /* label */
        e = slot(&root);
        e[0] = 0x81;                /* bitmap */
    } else {
        fat_short(&root, "MY STICK   ", 0x08, 0, 0, 0);
    }
    metal = new_dir();
    add_wide(&root, "BareMetal", 0, 1, metal.first, per * 512, per * 512, 0);
    shared = new_dir();
    made.shared = shared.first;
    made.shared_entry = add_wide(&metal, "shared", 0, 1, shared.first, per * 512, per * 512, 0);

    made.big = content(1, BIG, 1, !exfat);
    made.big_entry = add_wide(&shared, "Big File.BIN", 0, 0, made.big, BIG, BIG, exfat);
    made.split = content(2, SPLIT, 2, 1);
    made.split_entry = add_wide(&shared, "split.dat", 0, 0, made.split, SPLIT, SPLIT, 0);
    add_file(&shared, "Empty", 0, 0);
    add_wide(&shared, 0, wide_name, 0, content(3, 100, 1, 1), 100, 100, 0);
    memset(made.longest, 'n', 255);
    made.longest[0] = 'L';
    add_file(&shared, made.longest, content(4, 10, 1, 1), 10);
    add_file(&shared, "a/b:c", content(5, 5, 1, 1), 5);
    add_file(&shared, "..", 0, 0);
    if (exfat) {
        made.part = content(6, 3000, 1, 1);
        add_wide(&shared, "partly", 0, 0, made.part, 3000, 700, 0);
    } else {
        made.part = 0;
        e = fat_short(&shared, "GONE    TXT", 0x20, 0, 0, 0);
        e[0] = 0xe5;
        fat_short(&shared, "README  TXT", 0x20, content(7, 4, 1, 1), 4, 0x08);
        fat_short(&shared, "\005BC        ", 0x22, 0, 0, 0);
        fat_short(&shared, ".          ", 0x10, shared.first, 0, 0);
    }

    sub = new_dir();
    add_wide(&shared, "Sub", 0, 1, sub.first, per * 512, per * 512, 0);
    add_file(&sub, "Inner", content(8, 1000, 1, 1), 1000);

    many = new_dir();
    made.many = many.first;
    uint8_t *many_entry = 0;
    for (int i = 0; i < MANY; i++) {
        char name[64];
        snprintf(name, sizeof name, "A rather long file name, number %d", i);
        add_file(&many, name, 0, 0);
    }
    /* its clusters are not next to each other, so it has a chain; its size is what they add up to */
    uint32_t n = 1, c = many.first;
    while (c != many.last) {
        const uint8_t *p = image + (size_t)v.fat * 512 + 4 * c;
        c = p[0] | p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        n++;
    }
    many_entry = add_wide(&shared, "Many", 0, 1, many.first, n * per * 512, n * per * 512, 0);
    (void)many_entry;
}

static void mbr(uint32_t base)
{
    image[446 + 4] = 0x0c;
    put(image + 446 + 8, base, 4);
    put(image + 510, 0xaa55, 2);
}

static void gpt(uint32_t base)
{
    image[446 + 4] = 0xee;
    put(image + 446 + 8, 1, 4);
    put(image + 510, 0xaa55, 2);
    memcpy(image + 512, "EFI PART", 8);
    put(image + 512 + 72, 2, 8);
    put(image + 512 + 80, 128, 4);
    put(image + 512 + 84, 128, 4);
    put(image + 2 * 512 + 128 * 9 + 32, base, 8);      /* the tenth entry, in the third sector */
}

/* ---- the tests ---- */

static int read_all(const share_entry_t *f, int k, uint32_t chunk, uint64_t pattern_upto)
{
    static uint8_t buffer[70000];
    uint64_t at = 0;
    while (at < f->size) {
        int32_t n = share_read(f, at, buffer, chunk);
        if (n <= 0)
            return 0;
        for (int32_t i = 0; i < n; i++)
            if (buffer[i] != (at + i < pattern_upto ? pattern(k, (uint32_t)(at + i)) : 0))
                return 0;
        at += n;
    }
    return share_read(f, at, buffer, chunk) == 0;
}

static int find(const char *path, share_entry_t *e)
{
    return share_lookup(0, path, e);
}

static int count_names(const share_entry_t *dir)
{
    share_dir_t at;
    share_entry_t e;
    int n = 0, r;
    if (share_dir_open(dir, &at))
        return -1;
    while ((r = share_dir_next(&at, &e)) == 1 && n < 1000000)
        n++;
    return r ? -1 : n;
}

static void good(int exfat, uint32_t base, uint32_t per, int layout)
{
    share_entry_t shared, e, sub;
    static uint8_t some[5000];

    build(exfat, base, per);
    if (layout == 1)
        mbr(base);
    if (layout == 2)
        gpt(base);
    memcpy(pristine, image, (size_t)SECTORS * 512);

    CHECK(share_open(raw) == 0);
    CHECK(find("baremetal/SHARED", &shared) == 1 && shared.directory);
    CHECK(!strcmp(shared.name, "shared"));
    CHECK(find("/BAREMETAL//shared/", &e) == 1);
    CHECK(find("", &e) == 1 && e.directory);
    CHECK(count_names(&shared) == (exfat ? 9 : 10));

    CHECK(find("baremetal/shared/big file.bin", &e) == 1);
    CHECK(!strcmp(e.name, "Big File.BIN") && e.size == BIG && !e.directory && !e.hidden);
    /* 2024-03-01: 46 years of 365 days, 11 leap days before 2024, then 31 + 29 */
    CHECK(e.days == 46 * 365 + 11 + 60 && e.mins == 13 * 60 + 45 && e.ticks == 30 * 50);
    CHECK(read_all(&e, 1, 1, BIG));
    CHECK(read_all(&e, 1, 777, BIG));
    CHECK(read_all(&e, 1, 65536, BIG));
    CHECK(share_read(&e, BIG, some, 1) == 0 && share_read(&e, (uint64_t)-1, some, 100) == 0);
    CHECK(share_read(&e, BIG - 3, some, 100) == 3 && some[2] == pattern(1, BIG - 1));

    CHECK(share_lookup(&shared, "SPLIT.DAT", &e) == 1 && e.size == SPLIT);
    CHECK(read_all(&e, 2, 513, SPLIT));
    CHECK(read_all(&e, 2, 40000, SPLIT));
    /* jumping about, backwards too */
    for (uint32_t i = 0, at = 12345; i < 300; i++, at = (at * 1103515245u + 12345u) % SPLIT) {
        int32_t n = share_read(&e, at, some, 1 + at % 3000);
        CHECK(n > 0 && some[0] == pattern(2, at) && some[n - 1] == pattern(2, at + n - 1));
    }

    CHECK(share_lookup(&shared, "empty", &e) == 1 && e.size == 0 && share_read(&e, 0, some, 10) == 0);
    CHECK(share_lookup(&shared, "GR\xdc?.TXT", &e) == 1 && !strcmp(e.name, "Gr\xfc?.txt"));
    CHECK(read_all(&e, 3, 64, 100));
    CHECK(share_lookup(&shared, made.longest, &e) == 1 && strlen(e.name) == 255 && read_all(&e, 4, 64, 10));
    CHECK(share_lookup(&shared, "a?b?c", &e) == 1 && read_all(&e, 5, 64, 5));
    CHECK(share_lookup(&shared, "a/b:c", &e) == 0);
    CHECK(share_lookup(&shared, "..", &e) == 0 && share_lookup(&shared, ".", &e) == 0);
    CHECK(share_lookup(&shared, "nothing", &e) == 0);
    CHECK(share_lookup(&shared, "Big File.BI", &e) == 0 && share_lookup(&shared, "Big File.BINx", &e) == 0);
    CHECK(share_lookup(&shared, "Empty/below", &e) == 0);
    if (exfat) {
        CHECK(share_lookup(&shared, "partly", &e) == 1 && e.size == 3000);
        CHECK(read_all(&e, 6, 4096, 700) && read_all(&e, 6, 100, 700));
    } else {
        CHECK(share_lookup(&shared, "readme.TXT", &e) == 1 && !strcmp(e.name, "readme.TXT") && read_all(&e, 7, 3, 4));
        CHECK(share_lookup(&shared, "gone.txt", &e) == 0);
        CHECK(share_lookup(&shared, "?bc", &e) == 1 && e.hidden);
    }
    CHECK(share_lookup(&shared, "sub/inner", &e) == 1 && read_all(&e, 8, 100, 1000));
    CHECK(share_lookup(&shared, "Sub", &sub) == 1 && sub.directory && sub.size == 0 && count_names(&sub) == 1);
    CHECK(share_read(&sub, 0, some, 1) == -1);
    share_dir_t at;
    CHECK(share_lookup(&shared, "Empty", &e) == 1 && share_dir_open(&e, &at) == -1 && share_dir_next(&at, &e) == -1);

    CHECK(share_lookup(&shared, "many", &sub) == 1 && count_names(&sub) == MANY);
    CHECK(share_lookup(&sub, "a rather LONG file name, number 59", &e) == 1);
    /* a listing goes on unharmed while other things are read in between */
    CHECK(share_dir_open(&sub, &at) == 0);
    int n = 0;
    while (share_dir_next(&at, &e) == 1) {
        char name[64];
        share_entry_t other;
        snprintf(name, sizeof name, "A rather long file name, number %d", n++);
        CHECK(!strcmp(e.name, name));
        CHECK(share_lookup(&shared, "split.dat", &other) == 1 && share_read(&other, n * 100, some, 600) == 600);
    }
    CHECK(n == MANY && share_dir_next(&at, &e) == 0);

    CHECK(!memcmp(pristine, image, (size_t)SECTORS * 512));
}

/* every name and every byte there is, whatever state the volume is in: this only has to come back */
static void walk(const share_entry_t *dir, int depth, int *budget)
{
    static uint8_t buffer[4096];
    share_dir_t at;
    share_entry_t e;

    if (depth > 4 || share_dir_open(dir, &at))
        return;
    while (*budget > 0 && share_dir_next(&at, &e) == 1) {
        (*budget)--;
        if (strlen(e.name) > SHARE_NAME_MAX)
            failures++;
        if (e.directory) {
            walk(&e, depth + 1, budget);
        } else {
            for (uint64_t o = 0; o < e.size && o < 100000; o += sizeof buffer)
                if (share_read(&e, o, buffer, sizeof buffer) <= 0)
                    break;
            if (e.size > 100)
                share_read(&e, e.size - 100, buffer, sizeof buffer);
        }
    }
}

static void walk_all(void)
{
    share_entry_t root, e;
    int budget = 500;

    if (share_open(raw))
        return;
    share_root(&root);
    walk(&root, 0, &budget);
    share_lookup(0, "baremetal/shared/split.dat", &e);
}

static void damaged(int exfat)
{
    share_entry_t e, shared;
    share_dir_t at;
    static uint8_t some[70000];
    uint32_t per = 2;

#define FRESH() do { build(exfat, 0, per); CHECK(share_open(raw) == 0); } while (0)
#define SPLIT_ENTRY() CHECK(find("baremetal/shared/split.dat", &e) == 1)

    FRESH();
    link_fat(made.split + 4, made.split);                   /* a circle in a file's chain */
    SPLIT_ENTRY();
    CHECK(share_read(&e, 0, some, sizeof some) == -1);
    CHECK(share_read(&e, 0, some, 100) == 100);             /* what comes before it can still be read */

    FRESH();
    link_fat(made.split + 4, CLUSTERS + 2);                 /* out of the volume */
    SPLIT_ENTRY();
    CHECK(share_read(&e, 0, some, sizeof some) == -1);
    link_fat(made.split + 4, 0);                            /* free */
    CHECK(share_open(raw) == 0);
    SPLIT_ENTRY();
    CHECK(share_read(&e, SPLIT - 1, some, 1) == -1);
    link_fat(made.split + 4, exfat ? XEOC : EOC);           /* ends early */
    CHECK(share_open(raw) == 0);
    SPLIT_ENTRY();
    CHECK(share_read(&e, SPLIT - 1, some, 1) == -1);

    FRESH();
    SPLIT_ENTRY();
    e.size = e.length = e.valid = (uint64_t)1 << 62;        /* a size no volume holds */
    CHECK(share_read(&e, 0, some, 10) == -1);
    e.size = 100;
    e.cluster = 0;
    CHECK(share_read(&e, 0, some, 10) == -1);
    e.cluster = 0xffffffff;
    CHECK(share_read(&e, 0, some, 10) == -1);
    e.contiguous = 1;
    e.cluster = CLUSTERS + 1;
    e.size = e.valid = 100000;
    CHECK(share_read(&e, 0, some, 10) == -1);
    e.directory = 1;
    e.length = (uint64_t)-1;
    CHECK(share_dir_open(&e, &at) == -1);

    /* circles in a directory: of one cluster, and longer */
    FRESH();
    link_fat(made.many, made.many);
    CHECK(find("baremetal/shared/many", &shared) == 1);
    CHECK(count_names(&shared) == -1);
    CHECK(share_lookup(&shared, "not there", &e) <= 0);
    FRESH();
    link_fat(made.many + 0, made.many);
    link_fat(2, 2);
    CHECK(share_open(raw) == 0);
    walk_all();

    FRESH();
    CHECK(find("baremetal/shared", &shared) == 1);
    shared.cluster = 0;
    CHECK(share_dir_open(&shared, &at) == -1);

    if (exfat) {
        FRESH();
        made.big_entry[64 + 2] ^= 1;                        /* the set's checksum no longer holds */
        CHECK(find("baremetal/shared/big file.bin", &e) == 0);
        CHECK(find("baremetal/shared/split.dat", &e) == 1); /* the rest is still there */
        FRESH();
        made.big_entry[1] = 255;                            /* a set of impossible length */
        CHECK(find("baremetal/shared/big file.bin", &e) == 0);
        CHECK(find("baremetal/shared/split.dat", &e) == 1);
        FRESH();
        made.big_entry[1] = 18;                             /* claims the next file's entries */
        CHECK(find("baremetal/shared/big file.bin", &e) == 0);
        CHECK(find("baremetal/shared/split.dat", &e) == 1);
        FRESH();
        made.big_entry[32 + 3] = 255;                       /* a name longer than its entries */
        CHECK(find("baremetal/shared/big file.bin", &e) == 0);
    } else {
        FRESH();
        made.split_entry[-32 + 13] ^= 1;                    /* long name of another: only the short name is left */
        CHECK(find("baremetal/shared/split.dat", &e) == 0);
        CHECK(count_names((find("baremetal/shared", &shared), &shared)) == 10);
        FRESH();
        made.split_entry[-32] = 0x7f;                       /* a piece number that cannot be */
        CHECK(count_names((find("baremetal/shared", &shared), &shared)) == 10);
    }

    /* boot sectors that lie */
    static const struct { int at, n; uint32_t fat_value, ex_value; } lies[] = {
        { 510, 2, 0, 0 },                   /* signature */
        { 11, 2, 1024, 0 },                 /* sector size (exFAT: inside the name, harmless there) */
        { 13, 1, 3, 0 },
        { 14, 2, 0, 0 },
        { 16, 1, 0, 0 },
        { 32, 4, 0, 0 },
        { 32, 4, 0xffffffff, 0 },
        { 36, 4, 0xffffffff, 0 },
        { 36, 4, 1, 0 },                    /* a table too small for the clusters */
        { 44, 4, 0, 0 },
        { 44, 4, 0x0fffffff, 0 },
    }, exlies[] = {
        { 510, 2, 0, 0 }, { 108, 1, 0, 12 }, { 109, 1, 0, 200 }, { 110, 1, 0, 0 }, { 72, 4, 0, 10 },
        { 76, 4, 0, 1 }, { 80, 4, 0, 0 }, { 80, 4, 0, 0xffffffff }, { 84, 4, 0, 1 }, { 88, 4, 0, 0xfffffff0 },
        { 92, 4, 0, 0xffffffff }, { 92, 4, 0, 0 }, { 96, 4, 0, 0 }, { 96, 4, 0, CLUSTERS + 2 },
    };
    int total = exfat ? (int)(sizeof exlies / sizeof *exlies) : (int)(sizeof lies / sizeof *lies);
    for (int i = 0; i < total; i++) {
        build(exfat, 0, per);
        put(image + (exfat ? exlies[i].at : lies[i].at), exfat ? exlies[i].ex_value : lies[i].fat_value,
            exfat ? exlies[i].n : lies[i].n);
        int r = share_open(raw);
        if (r != -1)
            printf("  boot sector lie %d was believed\n", i);
        CHECK(r == -1);
        CHECK(share_lookup(0, "baremetal", &e) == -1);
    }

    /* the stick fails part way */
    build(exfat, 0, per);
    for (uint32_t i = 1; i < 60; i++) {
        reads = 0;
        fail_after = i;
        walk_all();
    }
    fail_after = 0;
    CHECK(share_open(raw) == 0);
    SPLIT_ENTRY();
    reads = 0;
    fail_after = 1;
    CHECK(share_read(&e, 0, some, sizeof some) == -1);
    fail_after = 0;
    CHECK(read_all(&e, 2, 1000, SPLIT));                    /* and works again afterwards */

    /* a stick shorter than its volume says */
    image_sectors = 100;
    walk_all();
    image_sectors = SECTORS;
}

static uint32_t seed = 1;

static uint32_t rnd(uint32_t n)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}

static void fuzz(int exfat, int layout, int rounds)
{
    uint32_t base = layout ? 64 : 0;

    build(exfat, base, 1);
    if (layout == 1)
        mbr(base);
    if (layout == 2)
        gpt(base);
    uint32_t used = v.heap + v.next * v.per;
    memcpy(pristine, image, (size_t)used * 512);

    for (int i = 0; i < rounds; i++) {
        int hits = 1 + rnd(20);
        for (int h = 0; h < hits; h++) {
            uint32_t where = rnd(10), s;
            if (where == 0)
                s = base;                               /* boot sector */
            else if (where == 1)
                s = rnd(base + 1);                      /* partition tables */
            else if (where < 5)
                s = v.fat + rnd(v.next / 128 + 1);
            else
                s = v.heap + rnd(used - v.heap);
            uint32_t o = s * 512 + rnd(512);
            if (rnd(2))
                image[o] = (uint8_t)rnd(256);
            else
                put(image + (o & ~3u), rnd(4) == 0 ? 0xffffffff : rnd(v.next + 3), 4);
        }
        walk_all();
        memcpy(image, pristine, (size_t)used * 512);
    }
}

/* the names of share_canonical(), share_full(), share_short() and share_protected() */
static int is(const char *path, const char *full, const char *named)
{
    char out[300], back[300];
    return share_canonical(path, out, sizeof out) && !strcmp(out, full) &&
           share_short(out, back, sizeof back) && !strcmp(back, named);
}

static int config_is(const char *path, const char *full)
{
    char out[300];
    return share_full(path, out, sizeof out) && !strcmp(out, full);
}

static void names(void)
{
    char out[300], small[14];

    share_set_home("");
    CHECK(is("baremetal/a", "baremetal/a", "a") && is("/BareMetal//a/", "baremetal/a", "a"));
    CHECK(is("/", "/", "/") && is("", "/", "/") && is("//Amiga//b", "/Amiga/b", "/Amiga/b"));
    CHECK(is("/baremetal", "baremetal", "") && is("/baremetal2/a", "/baremetal2/a", "/baremetal2/a"));
    CHECK(share_protected("baremetal") && !share_protected("baremetal/bin") && !share_protected("/baremetals"));

    share_set_home("trapdoor/apps/BareMetal1200");
    CHECK(is("/Trapdoor/apps//baremetal1200/harddrives/x.vhd", "baremetal/harddrives/x.vhd", "harddrives/x.vhd"));
    CHECK(is("trapdoor/apps/BAREMETAL1200", "baremetal", ""));
    CHECK(is("/trapdoor/apps/baremetal12001/x", "/trapdoor/apps/baremetal12001/x", "/trapdoor/apps/baremetal12001/x"));
    CHECK(is("/trapdoor/apps", "/trapdoor/apps", "/trapdoor/apps"));
    CHECK(is("/baremetal/x", "/baremetal/x", "/baremetal/x") && is("baremetal/x", "baremetal/x", "x"));
    CHECK(is("/caf\xe9", "/caf\xe9", "/caf\xc3\xa9"));
    CHECK(config_is("roms/k\xc3\xa9.rom", "baremetal/roms/k\xe9.rom") && config_is("/Amiga/k.rom", "/Amiga/k.rom"));
    CHECK(config_is("/TRAPDOOR/apps/baremetal1200/roms/k", "baremetal/roms/k") && config_is("/", "/"));
    CHECK(config_is("baremetal/x", "baremetal/baremetal/x") && config_is("trapdoor/apps/BareMetal1200", "baremetal/trapdoor/apps/BareMetal1200"));
    CHECK(!share_full("/\xe9", out, sizeof out) && !share_full("/\xe2\x82\xac", out, sizeof out));
    CHECK(share_canonical("baremetal/abc", small, sizeof small) && !share_canonical("baremetal/abcd", small, sizeof small));
    CHECK(share_short("/\xe9\xe9", small, 6) && !share_short("/\xe9\xe9", small, 5));

    CHECK(share_protected("/") && share_protected("/thea1200") && share_protected("/THEA1200/Kickstarts/k.rom"));
    CHECK(share_protected("/trapdoor") && share_protected("/trapdoor/BOOT") && share_protected("/trapdoor/boot/boot.txt"));
    CHECK(share_protected("/trapdoor/apps") && share_protected("baremetal"));
    CHECK(!share_protected("/trapdoor/prefs.txt") && !share_protected("/trapdoor/apps/linux") && !share_protected("/trapdoor/boots"));
    CHECK(!share_protected("/thea1200_work.vhd") && !share_protected("/Amiga") && !share_protected("baremetal/configs"));
    share_set_home("");
}

int main(int argc, char **argv)
{
    int rounds = argc > 1 ? atoi(argv[1]) : 3000;

    image = calloc(SECTORS, 512);
    pristine = calloc(SECTORS, 512);
    if (!image || !pristine)
        return 2;

    names();
    for (int exfat = 0; exfat < 2; exfat++) {
        for (uint32_t per = 1; per <= 4; per *= 4)
            for (int layout = 0; layout < 3; layout++)
                good(exfat, layout ? 64 : 0, per, layout);
        damaged(exfat);
        for (int layout = 0; layout < 3; layout++)
            fuzz(exfat, layout, rounds);
    }
    printf("%d checks, %d failed; %d damaged volumes walked\n", checks, failures, rounds * 6);
    free(image);
    free(pristine);
    return failures != 0;
}
