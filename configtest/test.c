/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Test h6/config_h6.c on a PC, with h6/share_h6.c reading a FAT32 image built here in memory. What the parser accepts
 * is also compared with a model of U-Boot's "env import -t -r" (himport_r() in lib/hashtable.c). Run by run.sh.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config_h6.h"

static int checks, failures;
#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("%s:%d: %s   [%s]\n", __FILE__, __LINE__, #x, err); } } while (0)

static char err[H6_CONFIG_ERR_MAX];

/* ---- a FAT32 stick in memory: one sector a cluster, every chain in one piece ---- */

#define SECTORS     50000
#define RESERVED    32
#define FATSIZE     400
#define HEAP        (RESERVED + FATSIZE)

static uint8_t disk[SECTORS * 512];
static uint32_t next_free;
static long reads_until_failure = -1;

typedef struct { uint32_t first; int used; } folder_t;     /* used: entries; a folder has 8 clusters */

static void p16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void p32(uint8_t *p, uint32_t v) { p16(p, v); p16(p + 2, v >> 16); }

static int raw(uint32_t lba, uint32_t count, void *data)
{
    if (lba >= SECTORS || count > SECTORS - lba || !reads_until_failure)
        return -1;
    if (reads_until_failure > 0)
        reads_until_failure--;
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

static void rom(folder_t *in, const char *name, uint32_t size, uint8_t kind)
{
    uint8_t *at = file(in, name, size);

    at[0] = 0x11, at[1] = kind, at[2] = 0x4e, at[3] = 0xf9;
}

static void vhd_footer(uint8_t *at, uint8_t type)
{
    memcpy(at, "conectix", 8);
    at[63] = type;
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

/* what the parser took for paths must be what U-Boot takes; the boot loader reads kickstart to the letter */
static void compare(const char *text, size_t size, const h6_config_t *c)
{
    static const char *const keys[] = { "kickstart", "harddrive", "df0", "df1" };
    const char *ours[] = { c->kickstart, c->harddrive, c->df0, c->df1 };
    char value[H6_CONFIG_FILE_MAX + 1];

    for (int k = 0; k < 4; k++) {
        int set = uboot_get(text, size, keys[k], value, sizeof value);
        CHECK(set == (ours[k][0] != 0) || (k && set));          /* a value of blanks only: none to us */
        if (set && ours[k][0]) {
            if (k)                                              /* blanks at the end are ours to drop */
                for (size_t n = strlen(value); n && strchr(" \t\r", value[n - 1]); n--)
                    value[n - 1] = 0;
            if (value[0] == '/') {                              /* from the top of the stick: ours has one name for each */
                char full[2 * H6_CONFIG_FILE_MAX];
                CHECK(share_full(value, full, sizeof full) && share_short(full, value, sizeof value));
            }
            CHECK(!strcmp(value, ours[k]));
        }
    }
}

/* ---- the parser ---- */

static int parse(const char *text, h6_config_t *c)
{
    int r = h6_config_parse(c, text, (uint32_t)strlen(text), err, sizeof err);

    if (!r)
        compare(text, strlen(text), c);
    return r;
}

static void refused(const char *text, const char *why)
{
    h6_config_t c;

    CHECK(parse(text, &c) == -1);
    CHECK(strstr(err, why) != 0);
}

static void parser(void)
{
    h6_config_t c;

    CHECK(!parse("", &c) && !c.kickstart[0] && !c.harddrive[0] && !c.df0[0] && !c.df1[0]);
    CHECK(c.graphicscard == 1 && c.fastmem == 8 && c.stereo == 100);
    CHECK(c.port0 == H6_PORT_MOUSE && c.port1 == H6_PORT_JOYSTICK);
    CHECK(c.cpuspeed == H6_CPU_FULL);
    CHECK(c.network == 1);
    CHECK(!parse("network=off\n", &c) && !c.network);
    CHECK(!parse("network=on\n", &c) && c.network);
    refused("network=yes\n", "on or off");
    CHECK(!parse("cpuspeed=a1200\n", &c) && c.cpuspeed == H6_CPU_A1200);
    CHECK(!parse("cpuspeed=a500\n", &c) && c.cpuspeed == H6_CPU_A500);
    CHECK(!parse("cpuspeed=full\n", &c) && c.cpuspeed == H6_CPU_FULL);
    CHECK(!parse("cpuspeed=\n", &c) && c.cpuspeed == H6_CPU_FULL);
    /* Shared: is no more: what an old file says of it is passed over, whatever it is */
    CHECK(!parse("shared=/no/such/folder\nsharedreadonly=1\nsharedboot=high\nstereo=40\n", &c) && c.stereo == 40);
    CHECK(!parse("", &c) && !c.harddrivereadonly && !c.harddrive1readonly);
    CHECK(!parse("harddrivereadonly=on\n", &c) && c.harddrivereadonly == 1 && !c.harddrive1readonly);
    CHECK(!parse("harddrive1readonly=on\nharddrivereadonly=off\n", &c) && !c.harddrivereadonly && c.harddrive1readonly == 1);
    refused("harddrive1readonly=1\n", "on or off");
    CHECK(!parse("cd=/Amiga/cdroms/a.iso\n", &c) && !strcmp(c.cd, "/Amiga/cdroms/a.iso"));
    refused("cd=../a.iso\n", ". or ..");
    CHECK(!parse("", &c) && c.floppyspeed == 1 && !c.cd[0]);
    CHECK(!parse("floppyspeed=1\n", &c) && c.floppyspeed == 1);
    CHECK(!parse("floppyspeed=8\n", &c) && c.floppyspeed == 8);
    CHECK(!parse("floppyspeed=\n", &c) && c.floppyspeed == 1);
    refused("floppyspeed=0\n", "1, 2, 4 or 8");
    refused("floppyspeed=3\n", "1, 2, 4 or 8");
    refused("floppyspeed=16\n", "1, 2, 4 or 8");
    refused("floppyspeed=4x\n", "1, 2, 4 or 8");
    refused("cpuspeed=14\n", "full, a1200 or a500");
    refused("cpuspeed=A1200\n", "full, a1200 or a500");
    refused("cpuspeed=a500\ncpuspeed=a500\n", "given twice");

    CHECK(!parse("# demo\r\nkickstart=roms/Kick 3.1.rom\r\n\r\n  # more\r\nharddrive=a.vhd\r\ndf0=x.adf\r\ndf1=\r\n"
                 "graphicscard=off\r\nfastmem=0\r\nstereo=0\r\nport0=none\r\nport1=mouse\r\n", &c));
    CHECK(!strcmp(c.kickstart, "roms/Kick 3.1.rom") && !strcmp(c.harddrive, "a.vhd") && !strcmp(c.df0, "x.adf"));
    CHECK(!c.df1[0] && !c.graphicscard && !c.fastmem && !c.stereo);
    CHECK(c.port0 == H6_PORT_NONE && c.port1 == H6_PORT_MOUSE);
    CHECK(!parse("kickstart=k", &c) && !strcmp(c.kickstart, "k"));       /* no newline at the end */
    CHECK(!parse("\tkickstart=k\n", &c) && !strcmp(c.kickstart, "k"));
    CHECK(!parse("df0=a b.adf  \n", &c) && !strcmp(c.df0, "a b.adf"));
    CHECK(!parse("\xef\xbb\xbf# x\nkickstart=k\n", &c));
    CHECK(!parse("kickstart=a=b#c.rom\n", &c) && !strcmp(c.kickstart, "a=b#c.rom"));

    refused("\xef\xbb\xbfkickstart=k\n", "byte order mark");
    refused("kickstart = k\n", "no spaces");
    refused("kickstart= k\n", "no spaces");
    refused("kickstart =k\n", "no spaces");
    refused("=k\n", "no spaces");
    refused("\nkickstart\n", "line 2: expected key=value");
    refused("kickstart=roms\\k.rom\n", "use /");
    refused("kickstart=k.rom \n", "space at the end");
    refused("kickstart=k.rom\r", "space at the end");
    refused("kickstart=a\nkickstart=b\n", "given twice");
    refused("hardrive=a\n", "unknown key 'hardrive'");
    refused("Kickstart=a\n", "unknown key");
    refused("an_extremely_long_key_name_that_goes_on=1\n", "unknown key 'an_extremely_long_key_n'");
    CHECK(!parse("kickstart=/k\n", &c) && !strcmp(c.kickstart, "/k"));
    refused("kickstart=C:/k\n", "':'");
    refused("kickstart=../k\n", "..");
    refused("df0=a/./b\n", "..");
    refused("df0=a/..\n", "..");
    refused("df0=\xe2\x82\xac.adf\n", "Latin-1");
    refused("df0=\xe9.adf\n", "Latin-1");
    CHECK(!parse("df0=..a/b../...\n", &c));
    refused("graphicscard=yes\n", "on or off");
    CHECK(!parse("fastmem=1\n", &c) && c.fastmem == 1);
    CHECK(!parse("fastmem=2\n", &c) && c.fastmem == 2);
    CHECK(!parse("fastmem=4\n", &c) && c.fastmem == 4);
    CHECK(!parse("fastmem=8\n", &c) && c.fastmem == 8);
    CHECK(!parse("fastmem=\n", &c) && c.fastmem == 8);
    refused("fastmem=3\n", "0, 1, 2, 4 or 8");
    refused("fastmem=16\n", "0, 1, 2, 4 or 8");
    refused("fastmem=257\n", "0, 1, 2, 4 or 8");
    refused("fastmem=8MB\n", "0, 1, 2, 4 or 8");
    CHECK(!parse("", &c) && c.chipmem == 2048);
    CHECK(!parse("chipmem=512\n", &c) && c.chipmem == 512);
    CHECK(!parse("chipmem=1024\n", &c) && c.chipmem == 1024);
    CHECK(!parse("chipmem=\n", &c) && c.chipmem == 2048);
    refused("chipmem=0\n", "512, 1024 or 2048");
    refused("chipmem=2\n", "512, 1024 or 2048");
    refused("chipmem=1536\n", "512, 1024 or 2048");
    refused("chipmem=66048\n", "512, 1024 or 2048");
    CHECK(!parse("", &c) && c.z3mem == 0);
    CHECK(!parse("z3mem=0\n", &c) && c.z3mem == 0);
    CHECK(!parse("z3mem=1\n", &c) && c.z3mem == 1);
    CHECK(!parse("z3mem=128\n", &c) && c.z3mem == 128);
    CHECK(!parse("z3mem=\n", &c) && c.z3mem == 0);
    refused("z3mem=3\n", "0, 1, 2, 4");
    refused("z3mem=96\n", "0, 1, 2, 4");
    refused("z3mem=256\n", "0, 1, 2, 4");
    CHECK(!parse("", &c) && c.rtgmem == 8);
    CHECK(!parse("rtgmem=4\n", &c) && c.rtgmem == 4);
    CHECK(!parse("rtgmem=16\n", &c) && c.rtgmem == 16);
    CHECK(!parse("rtgmem=\n", &c) && c.rtgmem == 8);
    refused("rtgmem=0\n", "4, 8 or 16");
    refused("rtgmem=12\n", "4, 8 or 16");
    refused("rtgmem=32\n", "4, 8 or 16");
    refused("rtgmem=272\n", "4, 8 or 16");
    refused("stereo=101\n", "0 to 100");
    refused("stereo=-1\n", "0 to 100");
    refused("stereo=99999999999999999999\n", "0 to 100");
    refused("port0=gamepad\n", "port0 must be");
    CHECK(h6_config_parse(&c, "a\0b", 3, err, sizeof err) == -1 && strstr(err, "plain text"));
    CHECK(h6_config_parse(&c, "\xff\xfek\0", 4, err, sizeof err) == -1 && strstr(err, "plain text"));

    char big[H6_CONFIG_FILE_MAX + 2];
    memset(big, '#', sizeof big);
    CHECK(h6_config_parse(&c, big, H6_CONFIG_FILE_MAX + 1, err, sizeof err) == -1 && strstr(err, "too big"));
    CHECK(h6_config_parse(&c, big, H6_CONFIG_FILE_MAX, err, sizeof err) == 0);
    memcpy(big, "df0=", 4);
    memset(big + 4, 'a', 256);
    CHECK(h6_config_parse(&c, big, 4 + 255, err, sizeof err) == 0 && strlen(c.df0) == 255);
    CHECK(h6_config_parse(&c, big, 4 + 256, err, sizeof err) == -1 && strstr(err, "too long"));

    /* a short or missing message buffer */
    for (uint32_t n = 0; n < 30; n++) {
        char *small = malloc(n ? n : 1);
        CHECK(h6_config_parse(&c, "stereo=101", 10, small, n) == -1);
        CHECK(!n || strlen(small) < n);
        free(small);
    }
}

/* random lines of awkward pieces: no access out of bounds, and what is accepted U-Boot reads alike */
static void fuzz(long rounds)
{
    static const char *const pieces[] = {
        "kickstart", "harddrive", "df0", "df1", "stereo", "=", "=", "=", "\n", "\n", "\r", " ", "\t", "#", "\\", "a",
        "/", ".", "7", "on", "mouse", "\xef\xbb\xbf", "\xc3\xa9"
    };
    h6_config_t c;
    long accepted = 0;

    srand(1);
    for (long i = 0; i < rounds; i++) {
        char text[512];
        size_t n = 0;
        for (int k = rand() % 14; k >= 0; k--) {
            const char *piece = pieces[rand() % (int)(sizeof pieces / sizeof *pieces)];
            memcpy(text + n, piece, strlen(piece));
            n += strlen(piece);
        }
        char *exact = malloc(n);                /* so that ASan sees one byte too far */
        memcpy(exact, text, n);
        if (!h6_config_parse(&c, exact, (uint32_t)n, err, sizeof err)) {
            accepted++;
            compare(exact, n, &c);
        } else
            CHECK(err[0]);
        free(exact);
        if (failures > 20) {
            text[n] = 0;
            printf("round %ld: <%s>\n", i, text);
            return;
        }
    }
    printf("fuzz: %ld texts, %ld accepted and compared with U-Boot's reading\n", rounds, accepted);
}

/* ---- the stick ---- */

static void build(void)
{
    folder_t root = format();
    folder_t bm = mkdir_(&root, "baremetal");
    folder_t cfg = mkdir_(&bm, "configs");
    folder_t roms = mkdir_(&bm, "roms");
    folder_t d = mkdir_(&bm, "drives");
    folder_t stock = mkdir_(&root, "THEA1200");
    folder_t stock_roms = mkdir_(&stock, "Kickstarts");
    uint8_t *p;

    rom(&stock_roms, "a1200.rom", 0x80000, 0x14);

    rom(&roms, "Kick 3.1.rom", 0x80000, 0x14);
    rom(&roms, "kick13.rom", 0x40000, 0x11);
    p = file(&roms, "usual.rom", 0x100000);
    memcpy(p + 0x80000, "\x11\x14\x4e\xf9\0\xf8\0\xd2", 8);
    p = file(&roms, "turned.rom", 0x100000);             /* AROS's two, the wrong way round */
    memcpy(p, "\x11\x14\x4e\xf9\0\xf8\0\xd8", 8);
    memcpy(p + 0x80000, "\x11\x14\x4e\xf9\0\xf8\0\2", 8);
    file(&roms, "neither.rom", 0x100000);
    p = file(&roms, "ext.rom", 0x80000);
    memcpy(p, "\x11\x14\x4e\xf9\0\xf8\0\2", 8);
    file(&roms, "small-ext.rom", 0x40000);
    rom(&roms, "k\xe9.rom", 0x40000, 0x11);
    file(&roms, "crypt.rom", 0x80000);
    file(&roms, "short.rom", 0x20000);
    file(&bm, "a.adf", 901120);
    file(&bm, "hd.adf", 1802240);
    file(&bm, "bad.adf", 901121);
    file(&bm, "empty.adf", 0);

    p = file(&d, "plain.hdf", 16 * 512);
    memcpy(p + 2 * 512, "RDSK", 4);
    p = file(&d, "fixed.vhd", 17 * 512);
    memcpy(p, "RDSK", 4);
    vhd_footer(p + 16 * 512, 2);
    p = file(&d, "sparse.vhd", 17 * 512);
    memcpy(p + 512, "RDSK", 4);
    vhd_footer(p, 3);
    vhd_footer(p + 16 * 512, 3);
    p = file(&d, "nordb.hdf", 32 * 512);
    memcpy(p + 16 * 512, "RDSK", 4);                    /* too far in */
    p = file(&d, "tiny.vhd", 2 * 512);
    vhd_footer(p + 512, 2);
    file(&d, "odd.hdf", 1000);
    file(&d, "blank.hdf", 4096 * 512);
    p = file(&d, "late.hdf", 4096 * 512);
    p[2047 * 512 + 3] = 1;
    /* one formatted partition: its root block in the middle, and one with none */
    for (int i = 0; i < 3; i++) {
        p = file(&d, i == 0 ? "bare.hdf" : i == 1 ? "noroot.hdf" : "bare.vhd", (4096 + (i == 2)) * 512);
        memcpy(p, "DOS\3", 4);
        uint8_t *root = p + 2048 * 512;
        root[3] = 2, root[15] = 72, root[511] = 1;
        uint32_t sum = 0u - (2 + 72 + 1 + (i == 1));
        root[20] = sum >> 24, root[21] = sum >> 16, root[22] = sum >> 8, root[23] = sum;
        if (i == 2)
            vhd_footer(p + 4096 * 512, 2);
    }

    text_file(&cfg, "workbench.cfg", "kickstart=roms/Kick 3.1.rom\r\nharddrive=drives/fixed.vhd\r\n");
    text_file(&cfg, "Kickstart screen.cfg", "kickstart=roms/Kick 3.1.rom\n");
    text_file(&cfg, "a500.CFG", "kickstart=roms/kick13.rom\ndf0=a.adf\ndf1=hd.adf\n");
    text_file(&cfg, "Zo\xeb.cfg", "kickstart=roms/k\xc3\xa9.rom\n");
    text_file(&cfg, "broken.cfg", "stereo=200\n");
    text_file(&cfg, "._a500.cfg", "junk");
    text_file(&cfg, "notes.txt", "x");
    text_file(&cfg, ".cfg", "x");
    mkdir_(&cfg, "folder.cfg");
    text_file(&cfg, "default.txt", "# the one to start\r\nconfig=Kickstart screen\r\n");
}

/* a fresh stick with only this default.txt */
static void with_default(const char *text)
{
    folder_t root = format();
    folder_t bm = mkdir_(&root, "baremetal");
    folder_t cfg = mkdir_(&bm, "configs");

    text_file(&cfg, "default.txt", text);
    CHECK(!share_open(raw));
}

static void invalid(const char *text, const char *why)
{
    h6_config_t c;

    CHECK(!parse(text, &c));
    CHECK(h6_config_validate(&c, 1, err, sizeof err) == -1);
    CHECK(strstr(err, why) != 0);
}

static void valid(const char *text)
{
    h6_config_t c;

    CHECK(!parse(text, &c));
    CHECK(!h6_config_validate(&c, 1, err, sizeof err) && !err[0]);
}

#define KICK "kickstart=roms/Kick 3.1.rom\n"

static void stick(void)
{
    static char names[8][H6_CONFIG_NAME_MAX + 1], two[2][H6_CONFIG_NAME_MAX + 1];
    char name[H6_CONFIG_NAME_MAX + 1];
    h6_config_t c;

    build();
    CHECK(!share_open(raw));

    /* from the top of the stick, and what is in our folder has one name */
    valid("kickstart=/thea1200/kickstarts/A1200.ROM\nshared=/gone\n");
    CHECK(!parse("kickstart=/BareMetal//roms/kick13.rom\ncd=/THEA1200\n", &c));
    CHECK(!strcmp(c.kickstart, "roms/kick13.rom") && !strcmp(c.cd, "/THEA1200"));
    refused("harddrive=/baremetal/\n", "own folder");
    refused("kickstart=/THEA1200/../x\n", ". or ..");
    invalid("kickstart=/roms/kick13.rom\n", "kickstart: /roms/kick13.rom is not on");
    invalid("kickstart=/\n", "is a folder");
    invalid(KICK "harddrive=drives/plain.hdf\nharddrive1=/baremetal/drives/plain.hdf\n", "same file");
    /* started from an app's folder, "/baremetal" is only a folder of that name */
    share_set_home("THEA1200");
    valid("kickstart=Kickstarts/a1200.rom\ndf0=/baremetal/a.adf\n");
    CHECK(!parse("kickstart=/thea1200/Kickstarts/a1200.rom\ndf0=/baremetal/a.adf\n", &c));
    CHECK(!strcmp(c.kickstart, "Kickstarts/a1200.rom") && !strcmp(c.df0, "/baremetal/a.adf"));
    share_set_home("");

    CHECK(h6_config_list(names, 8, err, sizeof err) == 5);
    CHECK(!strcmp(names[0], "a500") && !strcmp(names[1], "broken") && !strcmp(names[2], "Kickstart screen"));
    CHECK(!strcmp(names[3], "workbench") && !strcmp(names[4], "Zo\xeb"));
    CHECK(h6_config_list(two, 2, err, sizeof err) == 2 && !strcmp(two[0], "a500") && !strcmp(two[1], "broken"));
    CHECK(h6_config_list(two, 0, err, sizeof err) == 0);

    for (int i = 0; i < 5; i++) {
        int r = h6_config_load(names[i], &c, err, sizeof err);
        if (i == 1)
            CHECK(r == -1 && strstr(err, "0 to 100"));
        else
            CHECK(!r && !h6_config_validate(&c, 1, err, sizeof err));
    }
    CHECK(h6_config_load("nothing", &c, err, sizeof err) == -1 && strstr(err, "no configuration 'nothing'"));
    CHECK(h6_config_load("../x", &c, err, sizeof err) == -1);
    CHECK(h6_config_load("", &c, err, sizeof err) == -1);

    CHECK(h6_config_default(name, err, sizeof err) == 1 && !strcmp(name, "Kickstart screen"));
    CHECK(!h6_config_load(name, &c, err, sizeof err) && !c.harddrive[0] && !c.df0[0] && !c.df1[0]);
    CHECK(!h6_config_validate(&c, 1, err, sizeof err));

    valid(KICK);                                                /* no drives at all */
    valid("kickstart=ROMS/kick13.ROM\n");
    valid(KICK "harddrive=drives/plain.hdf\n");
    valid(KICK "harddrive=drives//fixed.vhd\ndf0=a.adf\ndf1=hd.adf\n");
    invalid("", "required");
    invalid("kickstart=\n", "required");
    {
        /* saved without one yet, not about to run: no kickstart= line is fine until Start asks for it */
        h6_config_t c;

        CHECK(!parse("", &c));
        CHECK(!h6_config_validate(&c, 0, err, sizeof err) && !err[0]);
    }
    invalid("kickstart=roms/none.rom\n", "kickstart: baremetal/roms/none.rom is not on the stick");
    invalid("kickstart=roms\n", "is a folder");
    invalid("kickstart=roms/short.rom\n", "256 KB, 512 KB or 1 MB");
    invalid("kickstart=roms/neither.rom\n", "not a plain Kickstart");
    invalid("kickstart=roms/ext.rom\n", "that is an extended ROM");
    valid("kickstart=roms/usual.rom\n");
    valid("kickstart=roms/turned.rom\n");
    valid(KICK "extrom=roms/ext.rom\n");
    valid(KICK "extrom=roms/small-ext.rom\n");
    valid(KICK "extrom=\n");
    invalid(KICK "cd=none.iso\n", "cd: baremetal/none.iso is not on the stick");
    invalid(KICK "cd=a.adf\n", "cd: not a CD image");
    invalid(KICK "extrom=roms/none.rom\n", "extrom: baremetal/roms/none.rom is not on the stick");
    invalid(KICK "extrom=roms/short.rom\n", "extrom: the ROM must be 256 KB or 512 KB");
    invalid(KICK "extrom=roms/usual.rom\n", "extrom: the ROM must be 256 KB or 512 KB");
    invalid(KICK "extrom=roms/Kick 3.1.rom\n", "the same file");
    invalid("kickstart=roms/usual.rom\nextrom=roms/ext.rom\n", "has one already");
    {
        share_entry_t f;

        CHECK(h6_config_file("roms/usual.rom", &f) == 1 && h6_config_kick_at(&f) == 0x80000);
        CHECK(h6_config_file("roms/turned.rom", &f) == 1 && h6_config_kick_at(&f) == 0);
        CHECK(h6_config_file("roms/kick13.rom", &f) == 1 && h6_config_kick_at(&f) == 0);
        CHECK(h6_config_file("roms/neither.rom", &f) == 1 && h6_config_kick_at(&f) == -1);
        CHECK(h6_config_file("roms/ext.rom", &f) == 1 && h6_config_kick_at(&f) == -1);
        CHECK(h6_config_file("roms/short.rom", &f) == 1 && h6_config_kick_at(&f) == -1);
    }
    invalid("kickstart=roms/crypt.rom\n", "not a plain Kickstart");
    invalid("kickstart=roms/k\xc3\xa8.rom\n", "k\xe8.rom is not on the stick");   /* shown as Latin-1 */
    invalid(KICK "df0=bad.adf\n", "df0: not an .adf");
    invalid(KICK "df1=empty.adf\n", "df1: not an .adf");
    invalid(KICK "df1=gone.adf\n", "df1: baremetal/gone.adf is not");
    invalid(KICK "harddrive=drives/sparse.vhd\n", "growing VHD");
    invalid(KICK "harddrive=drives/nordb.hdf\n", "rigid disk block");
    invalid(KICK "harddrive=drives/tiny.vhd\n", "rigid disk block");
    invalid(KICK "harddrive=drives/odd.hdf\n", "whole 512 byte sectors");
    valid(KICK "harddrive=drives/blank.hdf\n");
    valid(KICK "harddrive=drives/plain.hdf\nharddrive1=drives/blank.hdf\n");
    invalid(KICK "harddrive1=drives/fixed.vhd\n", "needs a Device 0");
    invalid(KICK "harddrive=drives/late.hdf\n", "nor blank");
    valid(KICK "harddrive=drives/bare.hdf\n");
    invalid(KICK "harddrive=drives/noroot.hdf\n", "no partition table");
    invalid(KICK "harddrive=drives/bare.vhd\n", "no partition table");
    invalid(KICK "harddrive1=drives/nordb.hdf\n", "harddrive1: neither");
    invalid(KICK "harddrive=drives/plain.hdf\nharddrive1=Drives/PLAIN.hdf\n", "the same file");

    /* the stick failing after any number of reads: an error with a message, never a wrong success */
    for (long n = 0; n < 60; n++) {
        build();
        CHECK(!share_open(raw));
        reads_until_failure = n;
        if (h6_config_list(names, 8, err, sizeof err) != 5)
            CHECK(err[0]);
        if (h6_config_load("workbench", &c, err, sizeof err))
            CHECK(err[0]);
        else if (h6_config_validate(&c, 1, err, sizeof err))
            CHECK(err[0]);
        if (h6_config_default(name, err, sizeof err) != 1)
            CHECK(err[0]);
        reads_until_failure = -1;
    }

    static const char *const wrong[] = {
        "", "Kickstart screen\n", "config=a.cfg\n", "config=a\nconfig=b\n", "config=a \n", "config=\n", "name=a\n",
        "config = a\n"
    };
    for (size_t i = 0; i < sizeof wrong / sizeof *wrong; i++) {
        with_default(wrong[i]);
        CHECK(h6_config_default(name, err, sizeof err) == -1 && strstr(err, "default.txt") && !name[0]);
    }
    with_default("config=Zo\xc3\xab\n");
    CHECK(h6_config_default(name, err, sizeof err) == 1 && !strcmp(name, "Zo\xeb"));

    format();                                                   /* an empty stick */
    CHECK(!share_open(raw));
    CHECK(h6_config_list(names, 8, err, sizeof err) == 0 && !err[0]);
    CHECK(h6_config_default(name, err, sizeof err) == 0 && !err[0]);
    CHECK(h6_config_load("a500", &c, err, sizeof err) == -1 && err[0]);
}

int main(int argc, char **argv)
{
    parser();
    fuzz(argc > 1 ? atol(argv[1]) : 200000);
    stick();
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
