/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * An ISO 9660 image in a file on the stick, read as files and folders for dosdir_h6.c. Names are Rock Ridge's where the
 * disc has them, else Joliet's, else ISO 9660's own without the version. Of the rest of Rock Ridge there are the folders
 * moved for being too deep, and Amiga protection bits ("AS"). Links, files in several pieces (over 4 GB) and interleaved
 * ones are not shown.
 *
 * Nothing in the image is trusted: every record is checked against its sector, and a read past the image's end fails.
 * No C library, and bytes are taken one at a time: it builds into Emu68 and on a PC (isotest/).
 */

#include <stdint.h>

#include "iso_h6.h"

#define SECTOR      2048
#define KEPT        64                  /* sectors of folders remembered, each in the one place it can have */
#define DIR_MOST    (8u << 20)          /* no folder is longer */
#define CONTINUED   16                  /* most continuations of one record's names */

static struct {
    share_entry_t file;
    int ready;
    uint32_t block;                     /* bytes */
    uint32_t root, root_size;
    int joliet, rock;
    uint32_t skip;                      /* Rock Ridge: bytes before its entries in each record */
    char label[33];
    uint32_t days, mins, ticks;
} disc;

static uint8_t kept[KEPT][SECTOR];
static uint32_t kept_at[KEPT];          /* which sector, from 1; 0 none */

static void zero(void *p, uint32_t n)
{
    uint8_t *b = p;
    while (n--)
        *b++ = 0;
}

static void copy(void *to, const void *from, uint32_t n)
{
    uint8_t *t = to;
    const uint8_t *f = from;
    while (n--)
        *t++ = *f++;
}

static uint32_t le16(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8;
}

static uint32_t le32(const uint8_t *p)
{
    return le16(p) | le16(p + 2) << 16;
}

static const uint8_t *sector(uint64_t n)
{
    uint32_t i = (uint32_t)n % KEPT;

    if (n >= 0xffffffffu)
        return 0;
    if (kept_at[i] != (uint32_t)n + 1) {
        kept_at[i] = 0;
        if (share_read(&disc.file, n * SECTOR, kept[i], SECTOR) != SECTOR)
            return 0;
        kept_at[i] = (uint32_t)n + 1;
    }
    return kept[i];
}

/* ---- names ---- */

typedef struct {
    char *to;
    uint32_t n;
} name_t;

static void add(name_t *name, uint32_t c)
{
    if (c < 0x20 || (c >= 0x7f && c < 0xa0) || c > 0xff || c == ':' || c == '/')
        c = '?';
    if (name->n < SHARE_NAME_MAX)
        name->to[name->n++] = (char)c;
}

/* without ";1" and the '.' of a name that has no suffix */
static void trim(name_t *name)
{
    uint32_t n = name->n;

    while (n && name->to[n - 1] >= '0' && name->to[n - 1] <= '9')
        n--;
    if (n && name->to[n - 1] == ';')
        name->n = n - 1;
    if (name->n > 1 && name->to[name->n - 1] == '.')
        name->n--;
}

/* Rock Ridge's names are bytes: UTF-8 from most of today's programs, Latin-1 from the Amiga's. In place */
static void plain_name(name_t *name)
{
    const uint8_t *p = (const uint8_t *)name->to;
    uint32_t n = name->n, i = 0;
    int utf8 = 1;

    while (utf8 && i < n) {
        uint32_t more = p[i] < 0x80 ? 0 : p[i] >= 0xc2 && p[i] < 0xe0 ? 1 : (p[i] & 0xf0) == 0xe0 ? 2 :
                        p[i] >= 0xf0 && p[i] < 0xf5 ? 3 : 4;
        utf8 = more < 4 && i + more < n;
        for (uint32_t k = 1; utf8 && k <= more; k++)
            utf8 = (p[i + k] & 0xc0) == 0x80;
        i += more + 1;
    }
    name->n = 0;
    for (i = 0; i < n; i++) {           /* what is written never overtakes what is read */
        uint32_t c = p[i];
        if (utf8 && c >= 0x80) {
            uint32_t more = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
            c &= 0x3fu >> more;
            while (more--)
                c = c << 6 | (p[++i] & 0x3fu);
        }
        add(name, c);
    }
}

static uint32_t fold(uint8_t c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7))
        return c + 32u;
    return c;
}

/* ---- dates ---- */

static void date(share_entry_t *to, uint32_t year, uint32_t month, uint32_t day, uint32_t h, uint32_t m, uint32_t s)
{
    static const uint16_t before[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };

    to->days = to->mins = to->ticks = 0;
    if (year < 1978 || year > 2155 || month < 1 || month > 12 || day < 1 || day > 31 || h > 23 || m > 59 || s > 59)
        return;
    uint32_t y = year - (month < 3);    /* leap days up to this one */
    to->days = (year - 1978) * 365 + (y / 4 - y / 100 + y / 400) - (1977 / 4 - 1977 / 100 + 1977 / 400) +
               before[month - 1] + day - 1;
    to->mins = h * 60 + m;
    to->ticks = s * 50;
}

static uint32_t digits(const uint8_t *p, int n)
{
    uint32_t v = 0;

    for (; n--; p++) {
        if (*p < '0' || *p > '9')
            return 0;
        v = v * 10 + (*p - '0');
    }
    return v;
}

/* ---- records ---- */

typedef struct {
    name_t name;
    int link, moved, named;
    uint32_t child;                     /* the block of a folder that is elsewhere, or 0 */
    uint8_t protect;
} rock_t;

/* the Rock Ridge entries in n bytes, and those they go on with elsewhere */
static void rock(const uint8_t *p, uint32_t n, rock_t *r)
{
    static uint8_t more[SECTOR];
    uint32_t at, block, offset, length;

    for (int parts = 0; parts < CONTINUED; parts++) {
        block = offset = length = 0;
        for (at = 0; at + 4 <= n; at += p[at + 2]) {
            const uint8_t *e = p + at;
            uint32_t size = e[2];
            if (size < 4 || size > n - at)
                break;
            if (e[0] == 'N' && e[1] == 'M' && size > 5 && !(e[4] & 6)) {
                for (uint32_t i = 5; i < size; i++)
                    if (r->name.n < SHARE_NAME_MAX)
                        r->name.to[r->name.n++] = (char)e[i];
                r->named = 1;
            } else if (e[0] == 'A' && e[1] == 'S' && size >= 9 && (e[4] & 1)) {
                r->protect = e[8];
            } else if (e[0] == 'S' && e[1] == 'L') {
                r->link = 1;
            } else if (e[0] == 'R' && e[1] == 'E') {
                r->moved = 1;
            } else if (e[0] == 'C' && e[1] == 'L' && size >= 12) {
                r->child = le32(e + 4);
            } else if (e[0] == 'C' && e[1] == 'E' && size >= 28) {
                block = le32(e + 4);
                offset = le32(e + 12);
                length = le32(e + 20);
            } else if (e[0] == 'S' && e[1] == 'T') {
                break;
            }
        }
        if (!length)
            return;
        uint64_t from = (uint64_t)block * disc.block + offset;
        const uint8_t *s = sector(from / SECTOR);
        uint32_t in = (uint32_t)(from % SECTOR);
        if (!s)
            return;
        n = length < SECTOR - in ? length : SECTOR - in;
        copy(more, s + in, n);
        p = more;
    }
}

int h6_iso_dir_open(const share_entry_t *dir, share_dir_t *at)
{
    zero(at, sizeof *at);
    if (!disc.ready || !dir->directory || dir->length > DIR_MOST)
        return -1;
    at->chain.cluster = dir->cluster;
    at->chain.left = (uint32_t)dir->length;
    return 0;
}

int h6_iso_dir_next(share_dir_t *at, share_entry_t *out)
{
    uint8_t e[256];

    while (disc.ready && !at->done && at->entry < at->chain.left) {
        uint64_t from = (uint64_t)at->chain.cluster * disc.block + at->entry;
        uint32_t in = (uint32_t)(from % SECTOR);
        const uint8_t *s = sector(from / SECTOR);
        if (!s)
            break;
        uint32_t size = s[in];
        if (!size) {                            /* no more in this sector */
            at->entry += SECTOR - in;
            continue;
        }
        if (size < 34 || size > SECTOR - in || 33u + s[in + 32] > size)
            break;
        copy(e, s + in, size);                  /* reading what goes with it may take the sector's place */
        at->entry += size;

        uint32_t named = e[32], flags = e[25];
        if (named == 1 && e[33] < 2)            /* the folder itself and the one it is in */
            continue;
        int piece = at->chain.run;
        at->chain.run = flags >> 7;
        if (piece || (flags & 0x84) || e[26] || e[27] || !named)
            continue;

        zero(out, sizeof *out);
        out->directory = flags >> 1 & 1;
        out->cluster = le32(e + 2) + e[1];
        out->length = le32(e + 10);
        date(out, 1900u + e[18], e[19], e[20], e[21], e[22], e[23]);

        rock_t r = { .name = { out->name, 0 } };
        uint32_t use = 33 + named + !(named & 1) + disc.skip;
        if (disc.rock && use < size)
            rock(e + use, size - use, &r);
        if (r.link || r.moved)
            continue;
        if (r.child) {
            uint64_t there = (uint64_t)r.child * disc.block;
            s = sector(there / SECTOR);
            in = (uint32_t)(there % SECTOR);
            if (!s || in > SECTOR - 34 || s[in] < 34)
                continue;
            out->directory = 1;
            out->cluster = r.child;
            out->length = le32(s + in + 10);
        }
        if (r.named) {
            plain_name(&r.name);
        } else {
            r.name.n = 0;
            for (uint32_t i = 0; i + (uint32_t)disc.joliet < named; i += 1u + (uint32_t)disc.joliet)
                add(&r.name, disc.joliet ? (uint32_t)e[33 + i] << 8 | e[34 + i] : e[33 + i]);
            trim(&r.name);
        }
        if (!r.name.n)
            continue;
        out->name[r.name.n] = 0;
        out->attr = r.protect;
        out->size = out->directory ? 0 : out->length;
        out->valid = out->length;
        at->seen++;
        return 1;
    }
    if (!disc.ready || at->done > 1 || (!at->done && at->entry < at->chain.left)) {
        at->done = 2;
        return -1;
    }
    at->done = 1;
    return 0;
}

int h6_iso_lookup(const share_entry_t *from, const char *path, share_entry_t *out)
{
    static share_entry_t e;
    share_entry_t here;
    share_dir_t at;

    if (!disc.ready)
        return -1;
    copy(&here, from, sizeof here);
    for (;;) {
        while (*path == '/')
            path++;
        if (!*path)
            break;
        if (!here.directory)
            return 0;
        if (h6_iso_dir_open(&here, &at))
            return -1;
        int r;
        uint32_t n = 0;
        while ((r = h6_iso_dir_next(&at, &e)) == 1) {
            for (n = 0; e.name[n] && fold((uint8_t)e.name[n]) == fold((uint8_t)path[n]); n++)
                ;
            if (!e.name[n] && (!path[n] || path[n] == '/'))
                break;
        }
        if (r != 1)
            return r;
        copy(&here, &e, sizeof here);
        path += n;
    }
    copy(out, &here, sizeof here);
    return 1;
}

int32_t h6_iso_read(const share_entry_t *file, uint64_t offset, void *data, uint32_t count)
{
    if (!disc.ready || file->directory)
        return -1;
    if (offset >= file->size)
        return 0;
    if (count > file->size - offset)
        count = (uint32_t)(file->size - offset);
    if (count > 0x7fffffff)
        count = 0x7fffffff;
    /* short only where the image itself ends too soon */
    return share_read(&disc.file, (uint64_t)file->cluster * disc.block + offset, data, count) == (int32_t)count ?
           (int32_t)count : -1;
}

/* ---- the disc ---- */

/* does the root's own record begin Rock Ridge? */
static void find_rock(void)
{
    uint64_t from = (uint64_t)disc.root * disc.block;
    uint32_t in = (uint32_t)(from % SECTOR);
    const uint8_t *s = sector(from / SECTOR);

    if (!s || s[in] < 34 || s[in] > SECTOR - in)
        return;
    /* a CD-ROM XA disc has 14 bytes of its own first */
    for (uint32_t at = 34; at <= 48; at += 14) {
        const uint8_t *e = s + in + at;
        if (at + 7 <= s[in] && e[0] == 'S' && e[1] == 'P' && e[2] == 7 && e[4] == 0xbe && e[5] == 0xef) {
            disc.rock = 1;
            disc.skip = e[6];
            return;
        }
    }
}

void h6_iso_close(void)
{
    disc.ready = 0;
    disc.label[0] = 0;
    zero(kept_at, sizeof kept_at);
}

int h6_iso_open(const share_entry_t *file)
{
    uint32_t joliet = 0, joliet_size = 0, joliet_block = 0;
    int found = 0;

    h6_iso_close();
    zero(&disc, sizeof disc);
    copy(&disc.file, file, sizeof disc.file);
    if (file->directory)
        return -1;
    share_settle(&disc.file);

    for (uint32_t n = 16; n < 64; n++) {
        const uint8_t *s = sector(n);
        if (!s || s[1] != 'C' || s[2] != 'D' || s[3] != '0' || s[4] != '0' || s[5] != '1' || s[0] == 255)
            break;
        const uint8_t *root = s + 156;
        uint32_t block = le16(s + 128);
        if ((s[0] != 1 && s[0] != 2) || (block != 512 && block != 1024 && block != 2048))
            continue;
        if (s[0] == 1 && !found) {
            found = 1;
            disc.block = block;
            disc.root = le32(root + 2) + root[1];
            disc.root_size = le32(root + 10);
            name_t name = { disc.label, 0 };
            uint32_t length = 32;
            while (length && (s[39 + length] == ' ' || !s[39 + length]))
                length--;
            for (uint32_t i = 0; i < length; i++)
                add(&name, s[40 + i]);
            disc.label[name.n] = 0;
            share_entry_t made;
            date(&made, digits(s + 813, 4), digits(s + 817, 2), digits(s + 819, 2), digits(s + 821, 2),
                 digits(s + 823, 2), digits(s + 825, 2));
            disc.days = made.days, disc.mins = made.mins, disc.ticks = made.ticks;
        } else if (s[0] == 2 && s[88] == '%' && s[89] == '/' && (s[90] == '@' || s[90] == 'C' || s[90] == 'E')) {
            joliet = le32(root + 2) + root[1];
            joliet_size = le32(root + 10);
            joliet_block = block;
        }
    }
    if (!found)
        return -1;
    find_rock();
    if (!disc.rock && joliet && joliet_block == disc.block) {
        disc.joliet = 1;
        disc.root = joliet;
        disc.root_size = joliet_size;
    }

    share_entry_t top;
    share_dir_t at;
    disc.ready = 1;
    h6_iso_root(&top);
    if (h6_iso_dir_open(&top, &at) || !sector((uint64_t)disc.root * disc.block / SECTOR)) {
        h6_iso_close();
        return -1;
    }
    return 0;
}

const char *h6_iso_label(void)
{
    return disc.label;
}

void h6_iso_root(share_entry_t *out)
{
    zero(out, sizeof *out);
    out->directory = 1;
    out->cluster = disc.root;
    out->length = out->valid = disc.root_size;
    out->days = disc.days, out->mins = disc.mins, out->ticks = disc.ticks;
}
