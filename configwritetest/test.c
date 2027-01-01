/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Test h6/config_write_h6.c on a PC: what it writes is read back with h6/config_h6.c, default.txt and NAME.cfg from a
 * FAT32 image built here in memory, and compared with a model of U-Boot's "env import -t -r" (as in configtest/). What
 * it refuses is written out plainly to see that it really would not read back. Run by run.sh.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config_write_h6.h"

static int checks, failures;
#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("%s:%d: %s   [%s]\n", __FILE__, __LINE__, #x, err); } } while (0)

static char err[H6_CONFIG_ERR_MAX];

/* ---- a FAT32 stick in memory: one sector a cluster, every chain in one piece ---- */

#define SECTORS     40000
#define RESERVED    32
#define FATSIZE     320
#define HEAP        (RESERVED + FATSIZE)

static uint8_t disk[SECTORS * 512];
static uint32_t next_free;

typedef struct { uint32_t first; int used; } folder_t;     /* used: entries; a folder has 8 clusters */

static void p16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void p32(uint8_t *p, uint32_t v) { p16(p, v); p16(p + 2, v >> 16); }

static int raw(uint32_t lba, uint32_t count, void *data)
{
    if (lba >= SECTORS || count > SECTORS - lba)
        return -1;
    memcpy(data, disk + (size_t)lba * 512, (size_t)count * 512);
    return 0;
}

static uint32_t allocate(uint32_t clusters)
{
    uint32_t first = next_free;

    for (uint32_t i = 0; i < clusters; i++)
        p32(disk + RESERVED * 512 + 4 * (first + i), i + 1 < clusters ? first + i + 1 : 0x0fffffff);
    next_free += clusters;
    if (HEAP + next_free - 2 > SECTORS) {
        puts("the test image is full");
        exit(1);
    }
    return first;
}

static uint8_t *cluster(uint32_t c) { return disk + (size_t)(HEAP + c - 2) * 512; }

static folder_t format(void)
{
    memset(disk, 0, sizeof disk);
    p16(disk + 11, 512);
    disk[13] = 1;
    p16(disk + 14, RESERVED);
    disk[16] = 1;
    p32(disk + 32, SECTORS);
    p32(disk + 36, FATSIZE);
    p32(disk + 44, 2);
    memcpy(disk + 82, "FAT32   ", 8);
    p16(disk + 510, 0xaa55);
    next_free = 2;
    return (folder_t){ allocate(8), 0 };
}

/* a name (Latin-1) with its long name entries */
static void entry(folder_t *f, const char *name, uint8_t attr, uint32_t first, uint32_t size)
{
    static const uint8_t place[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    char shortname[12];
    int n = (int)strlen(name), pieces = (n + 12) / 13;
    uint8_t sum = 0;

    snprintf(shortname, sizeof shortname, "X%07u   ", (unsigned)(next_free + f->used));
    for (int i = 0; i < 11; i++)
        sum = (uint8_t)((sum >> 1 | sum << 7) + (uint8_t)shortname[i]);
    for (int order = pieces; order >= 1; order--) {
        uint8_t *e = cluster(f->first) + 32 * f->used++;
        e[0] = (uint8_t)(order | (order == pieces ? 0x40 : 0));
        e[11] = 0x0f;
        e[13] = sum;
        for (int k = 0; k < 13; k++) {
            int i = (order - 1) * 13 + k;
            p16(e + place[k], i < n ? (uint8_t)name[i] : i == n ? 0 : 0xffff);
        }
    }
    uint8_t *e = cluster(f->first) + 32 * f->used++;
    memcpy(e, shortname, 11);
    e[11] = attr;
    p16(e + 20, first >> 16);
    p16(e + 26, first & 0xffff);
    p32(e + 28, size);
}

static folder_t mkdir_(folder_t *in, const char *name)
{
    folder_t f = { allocate(8), 0 };

    entry(in, name, 0x10, f.first, 0);
    return f;
}

/* a file of size bytes, zeros: its content to fill in */
static uint8_t *file(folder_t *in, const char *name, uint32_t size)
{
    uint32_t first = size ? allocate((size + 511) / 512) : 0;

    entry(in, name, 0x20, first, size);
    return size ? cluster(first) : 0;
}

static void text_file(folder_t *in, const char *name, const char *text)
{
    uint8_t *at = file(in, name, (uint32_t)strlen(text));

    if (at)
        memcpy(at, text, strlen(text));
}

/* ---- U-Boot's reading of a text environment: the value of one variable, 0 if it is not set ---- */

static int uboot_get(const void *text, size_t size, const char *want, char *out, size_t room)
{
    char *data = malloc(size + 1), *dp = data, *end;
    int found = 0;

    memcpy(data, text, size);
    data[size] = 0;
    /* -r: drop each CR before a LF */
    size_t kept = 0, i;
    for (i = 0; i < size && data[i]; i++)
        if (!(data[i] == '\r' && i + 1 < size && data[i + 1] == '\n'))
            data[kept++] = data[i];
    if (kept < size)
        data[kept] = 0;
    end = data + kept;

    while (dp < end && *dp) {
        while (*dp == ' ' || *dp == '\t')
            dp++;
        if (*dp == '#') {
            while (*dp && *dp != '\n')
                dp++;
            if (*dp)
                dp++;
            continue;
        }
        char *name = dp;
        while (*dp && *dp != '=' && *dp != '\n')
            dp++;
        if (!*dp || *dp == '\n' || !dp[1] || dp[1] == '\n') {   /* "name" or "name=": deleted */
            int was = *dp == '=';
            char c = *dp;
            *dp = 0;
            if (!strcmp(name, want))
                found = 0;
            if (!c)
                break;
            dp++;
            if (was && *dp)
                dp++;
            continue;
        }
        *dp++ = 0;
        char *value = dp, *sp = dp;
        for (; *dp && *dp != '\n'; dp++) {
            if (*dp == '\\' && dp[1])
                dp++;
            *sp++ = *dp;
        }
        int more = *dp != 0;
        *sp = 0;
        if (more)
            dp++;
        if (!strcmp(name, want)) {
            snprintf(out, room, "%s", value);
            found = 1;
        }
        if (!more)
            break;
    }
    free(data);
    return found;
}

/* ---- a configuration ---- */

static int identical(const h6_config_t *a, const h6_config_t *b)
{
    return !strcmp(a->kickstart, b->kickstart) && !strcmp(a->extrom, b->extrom) && !strcmp(a->cd, b->cd) && !strcmp(a->harddrive, b->harddrive) && !strcmp(a->df0, b->df0) &&
           !strcmp(a->df1, b->df1) && !strcmp(a->df2, b->df2) && !strcmp(a->harddrive1, b->harddrive1) && !strcmp(a->df3, b->df3) && a->floppydrives == b->floppydrives && a->ntsc == b->ntsc && a->graphicscard == b->graphicscard &&
           a->chipmem == b->chipmem && a->fastmem == b->fastmem && a->z3mem == b->z3mem && a->rtgmem == b->rtgmem && a->stereo == b->stereo && a->floppyclick == b->floppyclick && a->hardsound == b->hardsound && a->port0 == b->port0 && a->port1 == b->port1 &&
           a->cpuspeed == b->cpuspeed && a->floppyspeed == b->floppyspeed && a->harddrivereadonly == b->harddrivereadonly && a->harddrive1readonly == b->harddrive1readonly && a->network == b->network;
}

/* every key as U-Boot reads it */
static void uboot_agrees(const char *text, size_t size, const h6_config_t *c)
{
    static const char *const keys[] = { "kickstart", "harddrive", "harddrive1", "df0", "df1", "extrom", "cd" };
    const char *paths[] = { c->kickstart, c->harddrive, c->harddrive1, c->df0, c->df1, c->extrom, c->cd };
    static const char *const ports[] = { "none", "mouse", "joystick" };
    char value[H6_CONFIG_FILE_MAX + 1], want[16];

    for (int k = 0; k < 7; k++) {
        int set = uboot_get(text, size, keys[k], value, sizeof value);
        CHECK(set == (paths[k][0] != 0));
        if (set)
            CHECK(!strcmp(value, paths[k]));
    }
    CHECK(uboot_get(text, size, "graphicscard", value, sizeof value) && !strcmp(value, c->graphicscard ? "on" : "off"));
    CHECK(uboot_get(text, size, "network", value, sizeof value) && !strcmp(value, c->network ? "on" : "off"));
    snprintf(want, sizeof want, "%u", c->fastmem);
    CHECK(uboot_get(text, size, "fastmem", value, sizeof value) && !strcmp(value, want));
    snprintf(want, sizeof want, "%u", c->stereo);
    CHECK(uboot_get(text, size, "stereo", value, sizeof value) && !strcmp(value, want));
    CHECK(uboot_get(text, size, "port0", value, sizeof value) && !strcmp(value, ports[c->port0]));
    CHECK(uboot_get(text, size, "port1", value, sizeof value) && !strcmp(value, ports[c->port1]));
    static const char *const speeds[] = { "full", "a1200", "a500" };
    int slowed = uboot_get(text, size, "cpuspeed", value, sizeof value);
    CHECK(slowed == (c->cpuspeed != 0));
    if (slowed)
        CHECK(!strcmp(value, speeds[c->cpuspeed]));
    snprintf(want, sizeof want, "%u", c->floppyspeed);
    int locked = uboot_get(text, size, "harddrivereadonly", value, sizeof value);
    CHECK(locked == (c->harddrivereadonly != 0) && (!locked || !strcmp(value, "on")));
    locked = uboot_get(text, size, "harddrive1readonly", value, sizeof value);
    CHECK(locked == (c->harddrive1readonly != 0) && (!locked || !strcmp(value, "on")));
    int faster = uboot_get(text, size, "floppyspeed", value, sizeof value);
    CHECK(faster == (c->floppyspeed != 1));
    if (faster)
        CHECK(!strcmp(value, want));
    snprintf(want, sizeof want, "%u", c->rtgmem);
    int other = uboot_get(text, size, "rtgmem", value, sizeof value);
    CHECK(other == (c->rtgmem != 8) && (!other || !strcmp(value, want)));
    snprintf(want, sizeof want, "%u", c->chipmem);
    int less = uboot_get(text, size, "chipmem", value, sizeof value);
    CHECK(less == (c->chipmem != 2048) && (!less || !strcmp(value, want)));
    snprintf(want, sizeof want, "%u", c->z3mem);
    int more = uboot_get(text, size, "z3mem", value, sizeof value);
    CHECK(more == (c->z3mem != 0) && (!more || !strcmp(value, want)));
}

/* 1 written and read back, 0 refused */
static int round_trip(const h6_config_t *c)
{
    char *text = malloc(H6_CONFIG_FILE_MAX + 1);        /* so that ASan sees one byte too far */
    h6_config_t back;
    int n = h6_config_format(c, text, H6_CONFIG_FILE_MAX + 1);

    if (n >= 0) {
        CHECK(n <= H6_CONFIG_FILE_MAX && (size_t)n == strlen(text));
        CHECK(!h6_config_parse(&back, text, (uint32_t)n, err, sizeof err) && identical(c, &back));
        uboot_agrees(text, (size_t)n, c);
    } else
        CHECK(n == -1 && !text[0]);
    free(text);
    return n >= 0;
}

/* without any checking: does this come back from the parser? */
static int plain_comes_back(const h6_config_t *c)
{
    static const char *const ports[] = { "none", "mouse", "joystick" };
    char text[4096];
    h6_config_t back;

    if (c->ntsc > 1 || c->floppydrives < 1 || c->floppydrives > 4 || c->graphicscard > 1 || c->network > 1 || c->port0 > 2 || c->port1 > 2 || c->cpuspeed > 2)
        return 0;
    int n = snprintf(text, sizeof text,
                     "kickstart=%s\nharddrive=%s\nharddrive1=%s\ndf0=%s\ndf1=%s\ndf2=%s\ndf3=%s\nfloppydrives=%u\nvideo=%s\ngraphicscard=%s\nfastmem=%u\nstereo=%u\n"
                     "port0=%s\nport1=%s\ncpuspeed=%s\nnetwork=%s\nextrom=%s\nfloppyspeed=%u\ncd=%s\nrtgmem=%u\nchipmem=%u\nz3mem=%u\nharddrivereadonly=%s\nharddrive1readonly=%s\n", c->kickstart, c->harddrive, c->harddrive1, c->df0, c->df1, c->df2,
                     c->df3, c->floppydrives, c->ntsc ? "ntsc" : "pal",
                     c->graphicscard ? "on" : "off", c->fastmem, c->stereo, ports[c->port0], ports[c->port1],
                     c->cpuspeed == 2 ? "a500" : c->cpuspeed == 1 ? "a1200" : "full", c->network ? "on" : "off", c->extrom, c->floppyspeed, c->cd, c->rtgmem, c->chipmem, c->z3mem,
                     c->harddrivereadonly ? "on" : "off", c->harddrive1readonly ? "on" : "off");
    return !h6_config_parse(&back, text, (uint32_t)n, err, sizeof err) && identical(c, &back);
}

static void configurations(void)
{
    static const char *const good[] = {
        "", "k", "roms/Kick 3.1.rom", "a=b#c", "#a", "=", "a\tb", "a  b", "\xc3\xa9/\xc3\xbf.adf", "..a/b../...",
        "a//b", "a/", "/a", "/", "/Amiga/roms/Kick 3.1.rom", "$x;\"'", "a\rb"
    };
    static const char *const bad[] = {
        " a", "a ", "\ta", "a\t", "a\r", "a\nb", "a\nstereo=0", "a\\b", "/./a", "C:a", "..", "a/./b", "\xe9",
        "\xe2\x82\xac", "a\x7f", "a\x01", "\n"
    };
    h6_config_t c;

    h6_config_defaults(&c);
    CHECK(round_trip(&c));
    for (int field = 0; field < 6; field++) {
        char *fields[] = { c.kickstart, c.harddrive, c.df0, c.df1, c.extrom, c.cd };
        for (size_t i = 0; i < sizeof good / sizeof *good; i++) {
            h6_config_defaults(&c);
            strcpy(fields[field], good[i]);
            CHECK(round_trip(&c));
        }
        for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
            h6_config_defaults(&c);
            strcpy(fields[field], bad[i]);
            CHECK(!round_trip(&c));
        }
        h6_config_defaults(&c);
        memset(fields[field], 'a', H6_CONFIG_PATH_MAX + 1);             /* no 0 */
        CHECK(!round_trip(&c));
    }

    /* the longest there can be */
    h6_config_defaults(&c);
    char *fields[] = { c.kickstart, c.harddrive, c.df0, c.df1, c.extrom, c.cd };
    for (int field = 0; field < 6; field++) {
        memset(fields[field], 'a', H6_CONFIG_PATH_MAX);
        fields[field][H6_CONFIG_PATH_MAX] = 0;
    }
    c.graphicscard = 0, c.fastmem = 0, c.port0 = c.port1 = H6_PORT_JOYSTICK;
    CHECK(round_trip(&c));

    for (int v = 0; v < 256; v++) {
        h6_config_defaults(&c);
        c.z3mem = (uint8_t)v;
        CHECK(round_trip(&c) == (!v || v == 1 || v == 2 || v == 4 || v == 8 || v == 16 || v == 32 || v == 64 || v == 128));
    }
    for (int v = 0; v < 65536; v++) {
        h6_config_defaults(&c);
        c.chipmem = (uint16_t)v;
        CHECK(round_trip(&c) == (v == 512 || v == 1024 || v == 2048));
    }
    for (int v = 0; v < 256; v++) {
        h6_config_defaults(&c);
        c.stereo = (uint8_t)v;
        CHECK(round_trip(&c) == (v <= 100));
        h6_config_defaults(&c);
        c.fastmem = (uint8_t)v;
        CHECK(round_trip(&c) == (v == 0 || v == 1 || v == 2 || v == 4 || v == 8));
        h6_config_defaults(&c);
        c.rtgmem = (uint8_t)v;
        CHECK(round_trip(&c) == (v == 4 || v == 8 || v == 16));
        h6_config_defaults(&c);
        c.graphicscard = (uint8_t)v;
        CHECK(round_trip(&c) == (v <= 1));
        h6_config_defaults(&c);
        c.network = (uint8_t)v;
        CHECK(round_trip(&c) == (v <= 1));
        h6_config_defaults(&c);
        c.port0 = (uint8_t)v;
        CHECK(round_trip(&c) == (v <= 2));
        h6_config_defaults(&c);
        c.port1 = (uint8_t)v;
        CHECK(round_trip(&c) == (v <= 2));
        h6_config_defaults(&c);
        c.harddrivereadonly = (uint8_t)v;
        CHECK(round_trip(&c) == (v <= 1));
        h6_config_defaults(&c);
        c.harddrive1readonly = (uint8_t)v;
        CHECK(round_trip(&c) == (v <= 1));
        h6_config_defaults(&c);
        c.cpuspeed = (uint8_t)v;
        CHECK(round_trip(&c) == (v <= 2));
        h6_config_defaults(&c);
        c.floppyspeed = (uint8_t)v;
        CHECK(round_trip(&c) == (v == 1 || v == 2 || v == 4 || v == 8));
    }

    /* every room up to what is needed */
    h6_config_defaults(&c);
    strcpy(c.kickstart, "roms/k.rom");
    char whole[H6_CONFIG_FILE_MAX + 1];
    int length = h6_config_format(&c, whole, sizeof whole);
    CHECK(length > 0);
    for (int room = 0; room <= length + 2; room++) {
        char *small = malloc(room ? room : 1);
        small[0] = 'x';
        int n = h6_config_format(&c, small, (uint32_t)room);
        CHECK(n == (room > length ? length : -1));
        CHECK(!room || (n < 0 ? !small[0] : !strcmp(small, whole)));
        free(small);
    }
}

static void awkward(char *to, size_t max)
{
    static const char *const pieces[] = {
        " ", "\t", "\r", "\n", "#", "=", "\\", "a", "a", "a", "b", "/", ".", ":", "7", "\x7f", "\x01", "\xc3\xa9",
        "\xc2\x80", "\xc3", "\xa9", "\xc4\x80", "\xef\xbb\xbf", ".cfg", "\xe9"
    };
    size_t n = 0;

    for (int k = rand() % 8; k > 0; k--) {
        const char *piece = pieces[rand() % (int)(sizeof pieces / sizeof *pieces)];
        if (n + strlen(piece) <= max) {
            memcpy(to + n, piece, strlen(piece));
            n += strlen(piece);
        }
    }
    to[n] = 0;
}

static void fuzz_configurations(long rounds)
{
    h6_config_t c;
    long written = 0;

    for (long i = 0; i < rounds && failures < 20; i++) {
        h6_config_defaults(&c);
        char *fields[] = { c.kickstart, c.harddrive, c.df0, c.df1, c.extrom, c.cd };
        awkward(fields[rand() % 5], H6_CONFIG_PATH_MAX);
        if (rand() & 1)
            awkward(fields[rand() % 5], H6_CONFIG_PATH_MAX);
        c.stereo = (uint8_t)(rand() % 103);
        c.fastmem = (uint8_t)((1 << rand() % 5) >> 1);
        c.rtgmem = (uint8_t)(4 << rand() % 3);
        c.chipmem = (uint16_t)(512 << rand() % 3);
        c.z3mem = (uint8_t)((1 << rand() % 9) >> 1);
        c.graphicscard = (uint8_t)(rand() & 1);
        c.network = (uint8_t)(rand() & 1);
        c.port0 = (uint8_t)(rand() % 3);
        c.port1 = (uint8_t)(rand() % 3);
        c.cpuspeed = (uint8_t)(rand() % 3);
        c.floppyspeed = (uint8_t)(1 << rand() % 4);
        c.harddrivereadonly = (uint8_t)(rand() & 1);
        c.harddrive1readonly = (uint8_t)(rand() & 1);
        if (round_trip(&c))
            written++;
        else
            CHECK(!plain_comes_back(&c));
    }
    printf("fuzz: %ld configurations, %ld written and read back\n", rounds, written);
}

/* ---- default.txt and NAME.cfg from a stick ---- */

static uint8_t *default_data, *default_size;

static void build(void)
{
    folder_t root = format();
    folder_t bm = mkdir_(&root, "baremetal");
    folder_t cfg = mkdir_(&bm, "configs");

    default_data = file(&cfg, "default.txt", 512);
    default_size = cluster(cfg.first) + 32 * (cfg.used - 1) + 28;
    CHECK(!share_open(raw));
}

static int reads_as(const char *text, size_t n, const char *name)
{
    char got[H6_CONFIG_NAME_MAX + 1];

    memset(default_data, 0, 512);
    memcpy(default_data, text, n);
    p32(default_size, (uint32_t)n);
    return h6_config_default(got, err, sizeof err) == 1 && !strcmp(got, name);
}

static int default_trip(const char *name)
{
    char *text = malloc(H6_CONFIG_FILE_MAX + 1), value[512];
    int n = h6_config_format_default(name, text, H6_CONFIG_FILE_MAX + 1);

    if (n >= 0) {
        CHECK((size_t)n == strlen(text) && n <= 512);
        CHECK(reads_as(text, (size_t)n, name));
        CHECK(uboot_get(text, (size_t)n, "config", value, sizeof value) && !memcmp(text + 7, value, strlen(value))
              && strlen(value) == (size_t)n - 8);
    } else
        CHECK(n == -1 && !text[0]);
    free(text);
    return n >= 0;
}

/* without any checking: would h6_config_default() give this name, and h6_config_load() take it? */
static int plain_default_comes_back(const char *name)
{
    char text[512] = "config=";
    size_t n = 7;

    if (strlen(name) > H6_CONFIG_NAME_MAX || strchr(name, '/'))
        return 0;
    for (const uint8_t *p = (const uint8_t *)name; *p; p++)
        if (*p < 0x80)
            text[n++] = (char)*p;
        else
            text[n++] = (char)(0xc0 | *p >> 6), text[n++] = (char)(0x80 | (*p & 0x3f));
    text[n++] = '\n';
    return reads_as(text, n, name);
}

static void defaults(long rounds)
{
    static const char *const good[] = { "a", "Kickstart screen", "Zo\xeb", "a=b#c", "a\tb", ".cfg", "cfg", "a.cfg2", "x:y" };
    static const char *const bad[] = { "", " a", "a ", "a\t", "a\r", "a\nb", "a\\b", "a/b", "a.cfg", "a.CfG", "a\x7f" };
    char name[H6_CONFIG_NAME_MAX + 2], text[64];
    long written = 0;

    build();
    for (size_t i = 0; i < sizeof good / sizeof *good; i++)
        CHECK(default_trip(good[i]));
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++)
        CHECK(!default_trip(bad[i]));
    for (int c = 1; c < 256; c++) {
        char one[4] = { 'a', (char)c, 'b', 0 };
        if (!default_trip(one))
            CHECK(!plain_default_comes_back(one));
    }
    memset(name, '\xff', sizeof name);
    name[H6_CONFIG_NAME_MAX] = 0;
    CHECK(default_trip(name));
    name[H6_CONFIG_NAME_MAX] = '\xff';
    name[H6_CONFIG_NAME_MAX + 1] = 0;
    CHECK(!default_trip(name));

    CHECK(h6_config_format_default("ab", text, 11) == 10 && !strcmp(text, "config=ab\n"));
    for (uint32_t room = 0; room <= 10; room++) {
        char *small = malloc(room ? room : 1);
        CHECK(h6_config_format_default("ab", small, room) == -1 && (!room || !small[0]));
        free(small);
    }

    for (long i = 0; i < rounds && failures < 20; i++) {
        char random[64];
        awkward(random, sizeof random - 1);
        if (default_trip(random))
            written++;
        else
            CHECK(!plain_default_comes_back(random));
    }
    printf("fuzz: %ld names, %ld written and read back\n", rounds, written);

    /* a saved configuration read from the stick under the name default.txt gives */
    h6_config_t c, back;
    char file_text[H6_CONFIG_FILE_MAX + 1], got[H6_CONFIG_NAME_MAX + 1];
    folder_t root = format();
    folder_t bm = mkdir_(&root, "baremetal");
    folder_t cfg = mkdir_(&bm, "configs");

    h6_config_defaults(&c);
    strcpy(c.kickstart, "roms/k\xc3\xa9.rom");
    c.stereo = 40;
    CHECK(h6_config_format(&c, file_text, sizeof file_text) > 0);
    text_file(&cfg, "Zo\xeb.cfg", file_text);
    CHECK(h6_config_format_default("Zo\xeb", file_text, sizeof file_text) > 0);
    text_file(&cfg, "default.txt", file_text);
    CHECK(!share_open(raw));
    CHECK(h6_config_default(got, err, sizeof err) == 1);
    CHECK(!h6_config_load(got, &back, err, sizeof err) && identical(&c, &back));
}

int main(int argc, char **argv)
{
    long rounds = argc > 1 ? atol(argv[1]) : 200000;

    srand(1);
    configurations();
    fuzz_configurations(rounds);
    defaults(rounds);
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
