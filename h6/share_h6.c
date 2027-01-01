/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A folder on a USB stick, read for a read-only directory drive: FAT32 and exFAT, on a whole stick or in an MBR or GPT
 * partition. Nothing is ever written: the callback can only read. Every number taken from the stick is checked before it
 * is used, so a damaged stick gives an error, not an endless loop or an access outside a buffer. Nothing here touches
 * the H6, so the file also builds on a PC (sharetest/).
 */

#include <stdint.h>

#include "share_h6.h"

#define SECTOR      512
#define WINDOW      32          /* sectors read at a time */
#define DIR_MOST    (1u << 18)  /* 32-byte entries we follow in one directory: 8 MB */

static share_raw_t stick;

static struct {
    int ready, exfat;
    uint32_t fat, heap, clusters, root;
    unsigned shift;             /* a cluster is 1 << shift sectors */
} fs;

static uint8_t window[WINDOW * SECTOR];
static uint32_t window_first, window_count;
static uint8_t fat_sector[SECTOR];
static uint32_t fat_at;

/* where the last file read had got to, so that reading on does not start the chain again */
static share_chain_t cursor;
static uint32_t cursor_first;

static uint32_t le(const uint8_t *p, int n)
{
    uint32_t v = 0;
    while (n--)
        v = v << 8 | p[n];
    return v;
}

static uint64_t le64(const uint8_t *p)
{
    return le(p, 4) | (uint64_t)le(p + 4, 4) << 32;
}

static int same(const uint8_t *p, const char *text)
{
    while (*text)
        if (*p++ != (uint8_t)*text++)
            return 0;
    return 1;
}

static void copy(uint8_t *to, const uint8_t *from, uint32_t n)
{
    while (n--)
        *to++ = *from++;
}

static void clear(void *p, uint32_t n)
{
    uint8_t *b = p;
    while (n--)
        *b++ = 0;
}

/* a sector, reading up to run sectors from it at once; 0 on trouble. Good until the next call */
static const uint8_t *fetch(uint32_t lba, uint32_t run)
{
    if (lba - window_first < window_count)
        return window + (lba - window_first) * SECTOR;
    if (run > WINDOW)
        run = WINDOW;
    window_count = 0;
    if (stick(lba, run, window))
        return 0;
    window_first = lba;
    window_count = run;
    return window;
}

/* ---- the volume ---- */

/*
 * The numbers of a volume: fat and heap are counted from its start, length is its size in sectors, fat_size the size of
 * one table. Fills in the rest of fs
 */
static int sound(uint32_t base, uint64_t length, uint64_t fat, uint64_t fat_size, uint64_t heap, uint32_t clusters,
                 uint32_t root)
{
    if (length > 0xffffffffu || base + length > 0xffffffffu)
        return 0;
    if (!fat || !fat_size || fat >= length || fat_size > length - fat || heap >= length || heap < fat + fat_size)
        return 0;
    if (!clusters || clusters >= 0x0ffffff0 || (uint64_t)clusters << fs.shift > length - heap)
        return 0;
    /* a cluster the table has no place for cannot be followed */
    if (clusters + (uint64_t)2 > fat_size * (SECTOR / 4))
        return 0;
    if (root < 2 || root - 2 >= clusters)
        return 0;
    fs.fat = base + (uint32_t)fat;
    fs.heap = base + (uint32_t)heap;
    fs.clusters = clusters;
    fs.root = root;
    return 1;
}

/* is this the start of a file system we read? */
static int volume(uint32_t base)
{
    const uint8_t *b = fetch(base, 1);

    if (!b || le(b + 510, 2) != 0xaa55)
        return 0;
    if (same(b + 3, "EXFAT   ")) {
        uint32_t fat = le(b + 80, 4), size = le(b + 84, 4);
        if (b[108] != 9 || b[109] > 16 || b[110] < 1 || b[110] > 2)
            return 0;                       /* sectors of 512 bytes only */
        fs.exfat = 1;
        fs.shift = b[109];
        /* of two tables, the flags say which is in use */
        uint64_t used = fat + (uint64_t)(b[110] == 2 && (b[106] & 1) ? size : 0);
        return sound(base, le64(b + 72), used, size, le(b + 88, 4), le(b + 92, 4), le(b + 96, 4));
    }
    if (same(b + 82, "FAT32   ") && le(b + 11, 2) == SECTOR) {
        uint32_t per = b[13], reserved = le(b + 14, 2), fats = b[16];
        uint32_t size = le(b + 36, 4), total = le(b + 32, 4);
        if (!per || (per & (per - 1)) || !reserved || !fats || fats > 4 || !size)
            return 0;
        fs.exfat = 0;
        for (fs.shift = 0; 1u << fs.shift < per; fs.shift++)
            ;
        uint64_t heap = reserved + (uint64_t)fats * size;
        if (heap >= total)
            return 0;
        uint64_t fat = reserved;
        /* with the tables no longer kept alike, the one in use is named here */
        if (b[40] & 0x80) {
            if ((b[40] & 15u) >= fats)
                return 0;
            fat += (uint64_t)(b[40] & 15) * size;
        }
        return sound(base, total, fat, size, heap, (uint32_t)((total - heap) >> fs.shift), le(b + 44, 4));
    }
    return 0;
}

static int gpt(void)
{
    const uint8_t *b = fetch(1, 1);
    uint8_t table[SECTOR];

    if (!b || !same(b, "EFI PART"))
        return 0;
    uint64_t at = le64(b + 72);
    uint32_t count = le(b + 80, 4), size = le(b + 84, 4);
    if (at < 2 || at > 0x7fffffff || size < 128 || size > SECTOR || (size & (size - 1)))
        return 0;
    if (count > 128)
        count = 128;
    uint32_t per = SECTOR / size;
    for (uint32_t i = 0; i < count; i++) {
        if (!(i % per)) {
            /* a copy: looking at a partition moves the window */
            b = fetch((uint32_t)at + i / per, 1);
            if (!b)
                return 0;
            copy(table, b, SECTOR);
        }
        const uint8_t *e = table + size * (i % per);
        if (le(e + 32, 4) && !le(e + 36, 4) && volume(le(e + 32, 4)))
            return 1;
    }
    return 0;
}

/* the whole stick, or one of its partitions */
static int find_volume(void)
{
    uint8_t table[64];

    if (volume(0))
        return 1;
    const uint8_t *b = fetch(0, 1);
    if (!b || le(b + 510, 2) != 0xaa55)
        return 0;
    copy(table, b + 446, 64);
    for (int i = 0; i < 4; i++) {
        const uint8_t *p = table + 16 * i;
        if (p[4] == 0xee)
            return gpt();
        if (p[4] && le(p + 8, 4) && volume(le(p + 8, 4)))
            return 1;
    }
    return 0;
}

int share_open(share_raw_t raw)
{
    stick = raw;
    window_count = 0;
    fat_at = 0;
    cursor_first = 0;
    fs.ready = 0;
    fs.ready = find_volume();
    return fs.ready ? 0 : -1;
}

/* ---- cluster chains ---- */

static int in_volume(uint32_t c)
{
    return c >= 2 && c - 2 < fs.clusters;
}

static uint32_t sector_of(uint32_t c)
{
    return fs.heap + ((c - 2) << fs.shift);
}

/* length bytes in one piece from first: does all of that lie in the volume? */
static int fits(uint32_t first, uint64_t length)
{
    unsigned bytes = fs.shift + 9;

    if (!in_volume(first) || length > (uint64_t)fs.clusters << bytes)
        return 0;
    return (length + ((uint64_t)1 << bytes) - 1) >> bytes <= fs.clusters - (first - 2);
}

/* left: the clusters of a chain in one piece; 0 of one that is followed by the table */
static int chain_start(share_chain_t *c, uint32_t first, uint32_t left)
{
    if (!in_volume(first))
        return 0;
    c->cluster = c->mark = first;
    c->index = c->run = 0;
    c->power = 1;
    c->left = left;
    c->contiguous = left != 0;
    return 1;
}

/* to the next cluster: 1, or 0 at the end, or -1 */
static int chain_step(share_chain_t *c)
{
    uint32_t next;

    if (c->contiguous) {
        if (c->index + 1 >= c->left)
            return 0;
        next = c->cluster + 1;
    } else {
        uint32_t at = fs.fat + c->cluster / (SECTOR / 4);
        if (at != fat_at) {
            fat_at = 0;
            if (stick(at, 1, fat_sector))
                return -1;
            fat_at = at;
        }
        next = le(fat_sector + 4 * (c->cluster % (SECTOR / 4)), 4);
        if (!fs.exfat)
            next &= 0x0fffffff;
        if (next >= (fs.exfat ? 0xfffffff8 : 0x0ffffff8))
            return 0;
    }
    if (!in_volume(next))
        return -1;                      /* free, bad or outside the volume */
    if (!c->contiguous) {
        /* a chain that runs in a circle comes back to the mark (Brent) */
        if (next == c->mark || c->index >= fs.clusters)
            return -1;
        if (++c->run == c->power) {
            c->mark = next;
            c->power *= 2;
            c->run = 0;
        }
    }
    c->cluster = next;
    c->index++;
    return 1;
}

/* ---- names and dates ---- */

static uint8_t fold(uint8_t c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7))
        return c + 32;
    return c;
}

/* a UTF-16 unit as a character of an Amiga name */
static char latin(uint32_t c)
{
    if (c < 32 || c > 255 || (c >= 127 && c < 160) || c == '/' || c == ':')
        return '?';
    return (char)c;
}

/* names that would lead somewhere else */
static int usable(const char *name)
{
    return name[0] && !(name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2])));
}

/* stamp: the DOS date in the high half, the time in the low; extra: hundredths of a second on top, 0..199 */
static void stamp_date(share_entry_t *out, uint32_t stamp, uint32_t extra)
{
    static const uint16_t before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    uint32_t year = 1980 + (stamp >> 25), month = stamp >> 21 & 15, day = stamp >> 16 & 31;
    uint32_t hour = stamp >> 11 & 31, min = stamp >> 5 & 63, sec = (stamp & 31) * 2;

    out->days = out->mins = out->ticks = 0;
    if (month < 1 || month > 12 || !day || hour > 23 || min > 59 || sec > 59 || extra > 199)
        return;
    /* 1978 and 1979, then whole years from 1980; 2100 is no leap year */
    uint32_t days = 730 + (year - 1980) * 365 + (year - 1980 + 3) / 4 - (year > 2100);
    days += before[month - 1] + (month > 2 && !(year % 4) && year != 2100) + day - 1;
    out->days = days;
    out->mins = hour * 60 + min;
    out->ticks = sec * 50 + extra / 2;
}

/* ---- directories ---- */

void share_root(share_entry_t *out)
{
    clear(out, sizeof *out);
    out->directory = 1;
    out->cluster = fs.root;
}

int share_dir_open(const share_entry_t *dir, share_dir_t *at)
{
    uint32_t left = 0;

    clear(at, sizeof *at);
    at->done = 2;                       /* 0 listing, 1 at the end, 2 trouble */
    if (!fs.ready || !dir->directory)
        return -1;
    if (dir->contiguous) {
        unsigned bytes = fs.shift + 9;
        if (!dir->length || !fits(dir->cluster, dir->length))
            return -1;
        left = (uint32_t)((dir->length + ((uint64_t)1 << bytes) - 1) >> bytes);
    }
    if (!chain_start(&at->chain, dir->cluster, left))
        return -1;
    at->done = 0;
    return 0;
}

/* the next 32 bytes of the directory: 1, or 0 at its end, or -1 */
static int raw_entry(share_dir_t *at, uint8_t *e)
{
    uint32_t per = (SECTOR / 32) << fs.shift;

    if (at->entry == per) {
        int r = chain_step(&at->chain);
        if (r <= 0)
            return r;
        at->entry = 0;
    }
    if (at->seen == DIR_MOST)
        return -1;
    uint32_t s = at->entry / (SECTOR / 32);
    const uint8_t *b = fetch(sector_of(at->chain.cluster) + s, (1u << fs.shift) - s);
    if (!b)
        return -1;
    copy(e, b + 32 * (at->entry % (SECTOR / 32)), 32);
    at->entry++;
    at->seen++;
    return 1;
}

/* step back over the entry just read, which belongs to what comes next */
static void unread(share_dir_t *at)
{
    at->entry--;
    at->seen--;
}

static int next_fat(share_dir_t *at, share_entry_t *out)
{
    static const uint8_t place[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    uint8_t e[32], checksum = 0;
    int expect = -1;        /* the long name piece that must come next; 0: all seen; -1: no long name */

    for (;;) {
        int r = raw_entry(at, e);
        if (r <= 0)
            return r;
        if (!e[0])
            return 0;                           /* nothing after this */
        if (e[0] == 0xe5) {
            expect = -1;
            continue;
        }
        if ((e[11] & 0x3f) == 0x0f) {           /* a piece of a long name, last piece first */
            int order = e[0] & 0x1f;
            if ((e[0] & 0x40) && order >= 1 && order <= 20) {
                clear(out->name, sizeof out->name);
                expect = order;
                checksum = e[13];
            }
            if (order != expect || !order || e[13] != checksum) {
                expect = -1;
                continue;
            }
            for (int k = 0; k < 13; k++) {
                uint32_t ch = le(e + place[k], 2);
                int i = (order - 1) * 13 + k;
                if (ch && ch != 0xffff && i < SHARE_NAME_MAX)
                    out->name[i] = latin(ch);
            }
            expect = order - 1;
            continue;
        }
        if (e[11] & 0x08) {                     /* the volume's label */
            expect = -1;
            continue;
        }
        if (!expect) {                          /* does the long name belong to this entry? */
            uint8_t sum = 0;
            for (int k = 0; k < 11; k++)
                sum = (uint8_t)((sum >> 1 | sum << 7) + e[k]);
            if (sum != checksum || !out->name[0])
                expect = -1;
        }
        if (expect) {                           /* only a short name: NAME    EXT, and whether each is small */
            int m = 0, base = 8, ext = 3;
            while (base && e[base - 1] == ' ')
                base--;
            while (ext && e[8 + ext - 1] == ' ')
                ext--;
            for (int k = 0; k < base; k++) {
                uint8_t c = !k && e[0] == 0x05 ? 0xe5 : e[k];
                c = c < 128 ? (uint8_t)latin(c) : '?';
                out->name[m++] = (char)(e[12] & 0x08 ? fold(c) : c);
            }
            if (ext)
                out->name[m++] = '.';
            for (int k = 8; k < 8 + ext; k++) {
                uint8_t c = e[k] < 128 ? (uint8_t)latin(e[k]) : '?';
                out->name[m++] = (char)(e[12] & 0x10 ? fold(c) : c);
            }
            out->name[m] = 0;
        }
        expect = -1;
        if (!usable(out->name))
            continue;
        out->directory = (e[11] & 0x10) != 0;
        out->hidden = (e[11] & 0x06) != 0;
        out->readonly = (e[11] & 0x01) != 0;
        out->attr = e[11];
        out->contiguous = 0;
        out->cluster = le(e + 20, 2) << 16 | le(e + 26, 2);
        out->size = out->length = out->valid = out->directory ? 0 : le(e + 28, 4);
        stamp_date(out, le(e + 22, 4), 0);
        return 1;
    }
}

static uint16_t set_sum(uint16_t sum, const uint8_t *e, int first)
{
    for (int i = 0; i < 32; i++)
        if (!first || (i != 2 && i != 3))
            sum = (uint16_t)((sum >> 1 | sum << 15) + e[i]);
    return sum;
}

/*
 * The set of entries that begins with the file entry e: 1 and out filled, 0 if the set is broken, -1 on trouble
 */
static int exfat_set(share_dir_t *at, const uint8_t *file, share_entry_t *out)
{
    uint8_t e[32];
    int secondaries = file[1], length = 0, n = 0;
    uint16_t sum = set_sum(0, file, 1);

    if (secondaries < 2 || secondaries > 18)
        return 0;
    for (int i = 0; i < secondaries; i++) {
        int r = raw_entry(at, e);
        if (r <= 0)
            return r;
        /* only secondary entries in use belong here; anything else is looked at again by the caller */
        if ((e[0] & 0xc0) != 0xc0) {
            unread(at);
            return 0;
        }
        sum = set_sum(sum, e, 0);
        if (i == 0) {
            if (e[0] != 0xc0)
                return 0;
            out->contiguous = (e[1] & 2) != 0;
            length = e[3];
            out->valid = le64(e + 8);
            out->cluster = le(e + 20, 4);
            out->length = le64(e + 24);
        } else if (n < length) {
            if (e[0] != 0xc1)
                return 0;
            for (int k = 0; k < 15 && n < length; k++)
                out->name[n++] = latin(le(e + 2 + 2 * k, 2));
        }
    }
    if (!length || n != length || sum != le(file + 2, 2) || out->valid > out->length)
        return 0;
    out->name[n] = 0;
    return usable(out->name);
}

static int next_exfat(share_dir_t *at, share_entry_t *out)
{
    uint8_t e[32];

    for (;;) {
        int r = raw_entry(at, e);
        if (r <= 0)
            return r;
        if (!e[0])
            return 0;
        if (e[0] != 0x85)
            continue;
        r = exfat_set(at, e, out);
        if (r < 0)
            return r;
        if (!r)
            continue;
        out->directory = (e[4] & 0x10) != 0;
        out->hidden = (e[4] & 0x06) != 0;
        out->readonly = (e[4] & 0x01) != 0;
        out->attr = e[4];
        out->size = out->directory ? 0 : out->length;
        stamp_date(out, le(e + 12, 4), e[21]);
        return 1;
    }
}

int share_dir_next(share_dir_t *at, share_entry_t *out)
{
    if (at->done || !fs.ready)
        return at->done == 1 ? 0 : -1;
    clear(out, sizeof *out);
    int r = fs.exfat ? next_exfat(at, out) : next_fat(at, out);
    if (r <= 0)
        at->done = r ? 2 : 1;
    return r;
}

static int name_is(const char *have, const char *want, uint32_t length)
{
    while (length && *have && fold((uint8_t)*have) == fold((uint8_t)*want))
        have++, want++, length--;
    return !length && !*have;
}

/* down from here by the parts of path: 1 found, 0 not there, -1 trouble */
static int walk(share_entry_t *here, const char *path)
{
    share_dir_t at;

    while (*path) {
        uint32_t n = 0;
        int r;
        if (*path == '/') {
            path++;
            continue;
        }
        while (path[n] && path[n] != '/')
            n++;
        if (!here->directory)
            return 0;
        if (share_dir_open(here, &at))
            return -1;
        do
            r = share_dir_next(&at, here);
        while (r == 1 && !name_is(here->name, path, n));
        if (r != 1)
            return r;
        path += n;
    }
    return 1;
}

static const char *home = "";

void share_set_home(const char *folder)
{
    home = folder;
}

/* path less the folder at its start (no '/' at either end): what follows, or 0 if path is not in it */
static const char *below(const char *path, const char *folder)
{
    while (*path == '/')
        path++;
    while (*folder && fold((uint8_t)*path) == fold((uint8_t)*folder)) {
        path++, folder++;
        while (path[-1] == '/' && *path == '/')
            path++;
    }
    return !*folder && (!*path || *path == '/') ? path : 0;
}

int share_canonical(const char *path, char *out, uint32_t room)
{
    static const char own[] = "baremetal";
    const char *rest = *path == '/' ? below(path, home[0] ? home : own) : below(path, own);
    uint32_t n = 0;

    if (!rest && *path != '/')
        rest = home[0] ? below(path, home) : 0;
    if (room < sizeof own)
        return 0;
    if (rest) {
        copy((uint8_t *)out, (const uint8_t *)own, sizeof own - 1);
        n = sizeof own - 1;
    } else
        rest = path;
    for (;;) {
        while (*rest == '/')
            rest++;
        if (!*rest)
            break;
        if (n + 1 >= room)
            return 0;
        out[n++] = '/';
        while (*rest && *rest != '/') {
            if (n + 1 >= room)
                return 0;
            out[n++] = *rest++;
        }
    }
    if (!n)
        out[n++] = '/';
    out[n] = 0;
    return 1;
}

int share_full(const char *path, char *out, uint32_t room)
{
    char full[2 * SHARE_NAME_MAX];
    uint32_t n = 0;

    if (*path != '/') {
        copy((uint8_t *)full, (const uint8_t *)"baremetal/", 10);
        n = 10;
    }
    for (const uint8_t *p = (const uint8_t *)path; *p;) {
        uint32_t c = *p++;
        if (c >= 0x80) {
            if ((c != 0xc2 && c != 0xc3) || (*p & 0xc0) != 0x80)
                return 0;
            c = (c & 3) << 6 | (*p++ & 0x3f);
        }
        if (n + 1 >= sizeof full)
            return 0;
        full[n++] = (char)c;
    }
    full[n] = 0;
    return share_canonical(full, out, room);
}

int share_short(const char *full, char *out, uint32_t room)
{
    uint32_t n = 0;

    if (*full != '/') {
        full = below(full, "baremetal");
        if (!full)
            return 0;
        full += *full == '/';
    }
    for (const uint8_t *p = (const uint8_t *)full; *p; p++) {
        if (n + 2 >= room && (*p >= 0x80 || n + 1 >= room))
            return 0;
        if (*p < 0x80) {
            out[n++] = (char)*p;
        } else {
            out[n++] = (char)(0xc0 | *p >> 6);
            out[n++] = (char)(0x80 | (*p & 0x3f));
        }
    }
    if (n >= room)
        return 0;
    out[n] = 0;
    return 1;
}

int share_protected(const char *full)
{
    static const char *const kept[] = { "THEA1200", "trapdoor/boot", 0 };

    while (*full == '/' && full[1] == '/')
        full++;
    if (*full != '/') {
        const char *in = below(full, "baremetal");      /* the app's folder is not to be moved, what is in it may */
        return in && !*in;
    }
    for (int i = 0; i < 3; i++) {
        const char *path = kept[i] ? kept[i] : home[0] ? home : "baremetal";
        if (!full[1] || below(path, full + 1) || (kept[i] && below(full, path)))
            return 1;
    }
    return 0;
}

int share_lookup(const share_entry_t *from, const char *path, share_entry_t *out)
{
    static const char own[] = "baremetal";
    share_entry_t here;
    uint32_t n = 0;

    if (!fs.ready)
        return -1;
    if (from)
        copy((uint8_t *)&here, (const uint8_t *)from, sizeof here);
    else
        share_root(&here);

    /* started from an app's folder: what we call "baremetal" at the top of the stick is that folder */
    while (own[n] && path[n] == own[n])
        n++;
    if (home[0] && here.cluster == fs.root && !own[n] && (!path[n] || path[n] == '/')) {
        int r = walk(&here, home);
        if (r != 1)
            return r;
        path += n;
    }
    int r = walk(&here, path);
    if (r == 1)
        copy((uint8_t *)out, (const uint8_t *)&here, sizeof here);
    return r;
}

/* ---- files ---- */

/* the cluster that holds the file's cluster number index; 0 on trouble */
static uint32_t file_cluster(const share_entry_t *file, uint32_t index)
{
    if (file->contiguous)
        return file->cluster + index;
    if (cursor_first != file->cluster || cursor.index > index) {
        cursor_first = 0;
        if (!chain_start(&cursor, file->cluster, 0))
            return 0;
        cursor_first = file->cluster;
    }
    while (cursor.index < index)
        if (chain_step(&cursor) != 1) {
            cursor_first = 0;
            return 0;
        }
    return cursor.cluster;
}

void share_settle(share_entry_t *file)
{
    unsigned bytes = fs.shift + 9;

    if (!fs.ready || file->directory || file->contiguous || !file->size || file->size > (uint64_t)fs.clusters << bytes)
        return;
    uint32_t count = (uint32_t)((file->size - 1) >> bytes) + 1;
    for (uint32_t i = 0; i < count; i++)
        if (file_cluster(file, i) != file->cluster + i)
            return;
    file->contiguous = 1;
}

int32_t share_read(const share_entry_t *file, uint64_t offset, void *data, uint32_t count)
{
    uint8_t *to = data;
    unsigned bytes = fs.shift + 9;
    uint32_t done = 0;

    if (!fs.ready || file->directory)
        return -1;
    if (offset >= file->size)
        return 0;
    if (count > 0x7fffffff)
        count = 0x7fffffff;
    if (count > file->size - offset)
        count = (uint32_t)(file->size - offset);
    if (file->valid > file->size || file->size > (uint64_t)fs.clusters << bytes)
        return -1;
    if (file->contiguous && !fits(file->cluster, file->size))
        return -1;

    while (done < count) {
        uint64_t at = offset + done;
        uint32_t n = count - done;

        if (at >= file->valid) {                /* never written: zeros */
            clear(to + done, n);
            break;
        }
        if (n > file->valid - at)
            n = (uint32_t)(file->valid - at);

        uint32_t c = file_cluster(file, (uint32_t)(at >> bytes));
        if (!c || !in_volume(c))
            return -1;
        uint32_t in = (uint32_t)at & ((1u << bytes) - 1);
        uint32_t s = in / SECTOR, skip = in % SECTOR;
        const uint8_t *b = fetch(sector_of(c) + s, (1u << fs.shift) - s);
        if (!b)
            return -1;
        /* as much as the window holds, and not beyond this cluster */
        uint32_t held = (window_count - (uint32_t)(b - window) / SECTOR) * SECTOR - skip;
        if (held > (1u << bytes) - in)
            held = (1u << bytes) - in;
        if (n > held)
            n = held;
        copy(to + done, b + skip, n);
        done += n;
    }
    return (int32_t)count;
}
