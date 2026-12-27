/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * A checkpoint of a hard drive as a differencing VHD (Microsoft's Virtual Hard Disk Image Format Specification, disk
 * type 4) in a side file of fixed length. Every field on the disk is big endian and is taken byte by byte, so the code
 * is the same on either kind of machine. Nothing here touches the H6.
 *
 * The side file, in sectors:
 *   0              a copy of the footer
 *   1-2            the dynamic disk header
 *   3              ours: what is under way (nothing, a revert, a merge). No VHD structure points here
 *   4..            the block table (BAT), one 32-bit sector number for each 2 MB of the drive
 *   then           the parent locator: ".\name", UTF-16 little endian
 *   then           blocks, each one sector of bitmap and 4096 of data, in the order they were first written
 *   the last       the footer
 *
 * What keeps the drive whole through a power cut, given sectors that are written in order and never half:
 *   write   data, then the bitmap, then (for a new block) the table. Until the last of these a new sector reads as
 *           before
 *   revert  note it, clear the table, clear the note. Found noted at open: carried through
 *   merge   note it, copy, clear the table, clear the note. The side file keeps every sector it had until all are in
 *           the parent, so reading stays right throughout, and starting again copies the same things
 */
#include <stdint.h>

#include "diffvhd_h6.h"

#define SECTOR      512u
#define UNUSED      0xffffffffu
#define WHOLE       (H6_DIFF_BLOCK + 1u)    /* a block and its bitmap */
#define MARK        3u
#define TABLE       4u

enum { CLEAN, REVERTING, MERGING };

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint64_t get64(const uint8_t *p)
{
    return (uint64_t)get32(p) << 32 | get32(p + 4);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}

static void put64(uint8_t *p, uint64_t v)
{
    put32(p, v >> 32);
    put32(p + 4, (uint32_t)v);
}

static void fill(uint8_t *p, uint8_t v, uint32_t n)
{
    while (n--)
        *p++ = v;
}

static void copy(uint8_t *to, const uint8_t *from, uint32_t n)
{
    while (n--)
        *to++ = *from++;
}

static int same(const uint8_t *a, const void *b, uint32_t n)
{
    const uint8_t *q = b;
    while (n--)
        if (*a++ != *q++)
            return 0;
    return 1;
}

static int zeros(const uint8_t *p, uint32_t n)
{
    while (n--)
        if (*p++)
            return 0;
    return 1;
}

static int io(const h6_diff_file_t *f, uint32_t lba, uint32_t count, void *data, int write)
{
    if (lba >= f->sectors || count > f->sectors - lba)
        return H6_DIFF_IO;
    return f->rw(f->context, lba, count, data, write) ? H6_DIFF_IO : 0;
}

/* the VHD checksum: all bytes but the checksum's own four, added up and inverted */
static uint32_t checksum(const uint8_t *p, uint32_t n, uint32_t at)
{
    uint32_t sum = 0;
    for (uint32_t i = 0; i < n; i++)
        if (i < at || i >= at + 4)
            sum += p[i];
    return ~sum;
}

static int footer_sound(const uint8_t *f)
{
    return same(f, "conectix", 8) && get32(f + 12) >> 16 == 1 && get32(f + 64) == checksum(f, SECTOR, 64);
}

/* the parent's footer into d->other, and the drive's size in sectors */
static int check_parent(h6_diff_t *d, const h6_diff_file_t *parent, uint32_t *disk)
{
    uint8_t *f = d->other;

    if (parent->sectors < 2)
        return H6_DIFF_PARENT;
    if (io(parent, parent->sectors - 1, 1, f, 0))
        return H6_DIFF_IO;
    if (!footer_sound(f) || get32(f + 60) != 2)
        return H6_DIFF_PARENT;
    if (get64(f + 48) != (uint64_t)(parent->sectors - 1) * SECTOR)
        return H6_DIFF_PARENT;
    if (parent->sectors - 1 > H6_DIFF_DISK_MOST)
        return H6_DIFF_BIG;
    *disk = parent->sectors - 1;
    return 0;
}

static uint32_t blocks_of(uint32_t disk)
{
    return (disk + H6_DIFF_BLOCK - 1) / H6_DIFF_BLOCK;
}

/* UTF-8 to UTF-16 units: how many, or -1 */
static int utf16(const char *text, uint16_t *to, uint32_t most)
{
    const uint8_t *p = (const uint8_t *)text;
    uint32_t n = 0;

    while (*p) {
        uint32_t c = *p++, more = 0, least = 0;
        if (c >= 0xf0 && c <= 0xf4)
            c &= 7, more = 3, least = 0x10000;
        else if (c >= 0xe0 && c < 0xf0)
            c &= 15, more = 2, least = 0x800;
        else if (c >= 0xc2 && c < 0xe0)
            c &= 31, more = 1, least = 0x80;
        else if (c >= 0x80)
            return -1;
        while (more--) {
            if ((*p & 0xc0) != 0x80)
                return -1;
            c = c << 6 | (*p++ & 63);
        }
        if (c < least || c > 0x10ffff || (c >= 0xd800 && c < 0xe000) || c == '/' || c == '\\')
            return -1;
        if (n + (c > 0xffff ? 2 : 1) > most)
            return -1;
        if (c > 0xffff) {
            c -= 0x10000;
            to[n++] = 0xd800 | c >> 10;
            to[n++] = 0xdc00 | (c & 0x3ff);
        } else {
            to[n++] = c;
        }
    }
    return n ? (int)n : -1;
}

static void make_mark(uint8_t *s, const uint8_t *id, uint32_t state)
{
    fill(s, 0, SECTOR);
    copy(s, (const uint8_t *)"bm12mark", 8);
    put32(s + 8, state);
    copy(s + 16, id, 16);
    put32(s + 12, checksum(s, SECTOR, 12));
}

int h6_diff_create(h6_diff_t *d, const h6_diff_file_t *side, const h6_diff_file_t *parent, const char *parent_name,
                   const uint8_t id[16], uint32_t seconds)
{
    uint16_t name[H6_DIFF_NAME_MOST];
    uint32_t disk;
    int err, units;

    d->open = 0;
    err = check_parent(d, parent, &disk);
    if (err)
        return err;
    units = utf16(parent_name, name, H6_DIFF_NAME_MOST);
    if (units < 0)
        return H6_DIFF_NAME;

    uint32_t entries = blocks_of(disk);
    uint32_t table = (entries + 127) / 128;
    uint32_t locator = TABLE + table, data = locator + 1;
    if (side->sectors < data + WHOLE + 1)
        return H6_DIFF_SMALL;

    /* first, neither end may look like a footer while the rest is half made */
    fill(d->sector, 0, SECTOR);
    if (io(side, 0, 1, d->sector, 1) || io(side, side->sectors - 1, 1, d->sector, 1))
        return H6_DIFF_IO;

    make_mark(d->sector, id, CLEAN);
    if (io(side, MARK, 1, d->sector, 1))
        return H6_DIFF_IO;

    fill(d->sector, 0xff, SECTOR);
    for (uint32_t i = 0; i < table; i++)
        if (io(side, TABLE + i, 1, d->sector, 1))
            return H6_DIFF_IO;

    /* the locator: ".\name" */
    fill(d->sector, 0, SECTOR);
    d->sector[0] = '.';
    d->sector[2] = '\\';
    for (int i = 0; i < units; i++) {
        d->sector[4 + 2 * i] = name[i];
        d->sector[5 + 2 * i] = name[i] >> 8;
    }
    if (io(side, locator, 1, d->sector, 1))
        return H6_DIFF_IO;

    /* the dynamic disk header, two sectors, built where the merge's copies go */
    uint8_t *h = d->copy;
    fill(h, 0, 2 * SECTOR);
    copy(h, (const uint8_t *)"cxsparse", 8);
    put64(h + 8, ~(uint64_t)0);
    put64(h + 16, TABLE * SECTOR);
    put32(h + 24, 0x00010000);
    put32(h + 28, entries);
    put32(h + 32, H6_DIFF_BLOCK * SECTOR);
    copy(h + 40, d->other + 68, 16);        /* the parent's unique ID */
    /* the parent's time stamp, at 56, is left 0, as Windows leaves it: the file's time is not known here */
    for (int i = 0; i < units; i++) {       /* its name, big endian */
        h[64 + 2 * i] = name[i] >> 8;
        h[65 + 2 * i] = name[i];
    }
    copy(h + 576, (const uint8_t *)"W2ru", 4);
    /* The room kept for it. The specification says this is counted in sectors; Windows reads and writes bytes, and
     * calls the file corrupt (error 1392) if it says 1 */
    put32(h + 580, SECTOR);
    put32(h + 584, 4 + 2 * units);          /* length, in bytes */
    put64(h + 592, (uint64_t)locator * SECTOR);
    put32(h + 36, checksum(h, 2 * SECTOR, 36));
    if (io(side, 1, 2, h, 1))
        return H6_DIFF_IO;

    /* the footer: the parent's size and shape */
    uint8_t *f = d->sector;
    fill(f, 0, SECTOR);
    copy(f, (const uint8_t *)"conectix", 8);
    put32(f + 8, 2);
    put32(f + 12, 0x00010000);
    put64(f + 16, SECTOR);
    put32(f + 24, seconds);
    copy(f + 28, (const uint8_t *)"bm12", 4);
    put32(f + 32, 0x00010000);
    copy(f + 36, (const uint8_t *)"Wi2k", 4);
    put64(f + 40, (uint64_t)disk * SECTOR);
    put64(f + 48, (uint64_t)disk * SECTOR);
    copy(f + 56, d->other + 56, 4);
    put32(f + 60, 4);
    copy(f + 68, id, 16);
    put32(f + 64, checksum(f, SECTOR, 64));
    if (io(side, 0, 1, f, 1) || io(side, side->sectors - 1, 1, f, 1))
        return H6_DIFF_IO;
    return 0;
}

static uint32_t entry(const h6_diff_t *d, uint32_t block)
{
    return get32(d->bat + 4 * block);
}

/* where the next block goes and how many there are, from the table */
static void count_blocks(h6_diff_t *d)
{
    d->next = d->data;
    d->used = 0;
    for (uint32_t i = 0; i < d->entries; i++) {
        uint32_t at = entry(d, i);
        if (at == UNUSED)
            continue;
        d->used++;
        if (at + WHOLE > d->next)
            d->next = at + WHOLE;
    }
}

static void forget_bitmaps(h6_diff_t *d)
{
    for (uint32_t i = 0; i < H6_DIFF_CACHE; i++)
        d->cache[i].at = 0;
}

static int set_state(h6_diff_t *d, uint32_t state)
{
    make_mark(d->sector, d->id, state);
    if (io(&d->side, MARK, 1, d->sector, 1))
        return H6_DIFF_IO;
    d->state = state;
    return 0;
}

/* every table sector that names a block, cleared on the disk and then in memory */
static int clear_table(h6_diff_t *d)
{
    for (uint32_t i = 0; i < (d->entries + 127) / 128; i++) {
        uint8_t *s = d->bat + i * SECTOR;
        uint32_t n = 0;
        while (n < SECTOR && s[n] == 0xff)
            n++;
        if (n == SECTOR)
            continue;
        fill(d->other, 0xff, SECTOR);
        if (io(&d->side, d->table + i, 1, d->other, 1))
            return H6_DIFF_IO;
        fill(s, 0xff, SECTOR);
    }
    forget_bitmaps(d);
    count_blocks(d);
    return 0;
}

int h6_diff_revert(h6_diff_t *d)
{
    if (!d->open)
        return H6_DIFF_IO;
    if (d->state == MERGING)
        return H6_DIFF_MERGING;
    /* noted first: a drive with some of its blocks reverted and some not is no drive */
    if (set_state(d, REVERTING) || clear_table(d) || set_state(d, CLEAN)) {
        d->open = 0;                    /* open again, which carries it through */
        return H6_DIFF_IO;
    }
    return 0;
}

static int load(h6_diff_t *d, const h6_diff_file_t *side, const h6_diff_file_t *parent)
{
    uint32_t disk;
    int err;

    err = check_parent(d, parent, &disk);
    if (err)
        return err;
    if (side->sectors < TABLE + 2 + WHOLE + 1)
        return H6_DIFF_SMALL;
    d->side = *side;
    d->parent = *parent;
    d->disk = disk;

    /* the footer at the end, or the copy at the start */
    uint8_t *f = d->sector;
    if (io(side, side->sectors - 1, 1, f, 0))
        return H6_DIFF_IO;
    if (!footer_sound(f)) {
        int blank = zeros(f, SECTOR);
        if (io(side, 0, 1, f, 0))
            return H6_DIFF_IO;
        if (!footer_sound(f))
            return blank && zeros(f, SECTOR) ? H6_DIFF_BLANK : H6_DIFF_BAD;
    }
    if (get32(f + 60) != 4)
        return H6_DIFF_BAD;
    if (!same(f + 28, "bm12", 4))
        return H6_DIFF_FOREIGN;
    if (get64(f + 16) != SECTOR)
        return H6_DIFF_BAD;
    if (get64(f + 48) != (uint64_t)disk * SECTOR)
        return H6_DIFF_PARENT_SIZE;
    copy(d->id, f + 68, 16);

    uint8_t *h = d->copy;
    if (io(side, 1, 2, h, 0))
        return H6_DIFF_IO;
    if (!same(h, "cxsparse", 8) || get32(h + 36) != checksum(h, 2 * SECTOR, 36) || get32(h + 24) != 0x00010000 ||
        get32(h + 32) != H6_DIFF_BLOCK * SECTOR)
        return H6_DIFF_BAD;
    if (!same(h + 40, d->other + 68, 16))   /* check_parent left the parent's footer there */
        return H6_DIFF_PARENT_ID;

    uint32_t entries = get32(h + 28);
    uint64_t at = get64(h + 16);
    if (entries < blocks_of(disk) || entries > H6_DIFF_BAT_SECTORS * 128 || at % SECTOR ||
        at / SECTOR < TABLE || at / SECTOR >= side->sectors)
        return H6_DIFF_BAD;
    uint32_t table = at / SECTOR, sectors = (entries + 127) / 128;
    if (sectors > side->sectors - 1 - table)
        return H6_DIFF_BAD;
    d->table = table;
    d->entries = entries;

    /* blocks begin after the table and whatever the locators hold */
    d->data = table + sectors;
    for (int i = 0; i < 8; i++) {
        const uint8_t *p = h + 576 + 24 * i;
        if (!get32(p))
            continue;
        uint64_t from = get64(p + 16);
        uint32_t length = get32(p + 8);
        if (from >= (uint64_t)side->sectors * SECTOR || length > 1u << 20)
            return H6_DIFF_BAD;
        uint32_t end = (uint32_t)((from + length + SECTOR - 1) / SECTOR);
        /* a locator past the first block (Windows may move one) is not to stop us using the blocks before it */
        if (from / SECTOR <= d->data && end > d->data)
            d->data = end;
    }

    if (io(side, MARK, 1, d->sector, 0))
        return H6_DIFF_IO;
    uint8_t *m = d->sector;
    if (!same(m, "bm12mark", 8) || get32(m + 12) != checksum(m, SECTOR, 12) || !same(m + 16, d->id, 16) ||
        get32(m + 8) > MERGING)
        return H6_DIFF_BAD;
    d->state = get32(m + 8);

    if (io(side, table, sectors, d->bat, 0))
        return H6_DIFF_IO;
    /* every block inside the file, clear of the rest, and of each other: a write must land nowhere else */
    for (uint32_t i = 0; i < entries; i++) {
        uint32_t a = entry(d, i);
        if (a == UNUSED)
            continue;
        if (i >= blocks_of(disk) || a < d->data || a > side->sectors - 1 || side->sectors - 1 - a < WHOLE)
            return H6_DIFF_BAD;
        for (uint32_t j = 0; j < i; j++) {
            uint32_t b = entry(d, j);
            if (b != UNUSED && a < b + WHOLE && b < a + WHOLE)
                return H6_DIFF_BAD;
        }
    }
    count_blocks(d);
    forget_bitmaps(d);
    d->merge_block = d->merge_sector = 0;
    return 0;
}

int h6_diff_open(h6_diff_t *d, const h6_diff_file_t *side, const h6_diff_file_t *parent)
{
    d->open = 0;
    int err = load(d, side, parent);
    if (err)
        return err;
    d->open = 1;
    if (d->state == REVERTING)
        return h6_diff_revert(d);
    return 0;
}

int h6_diff_peek(h6_diff_t *d, const h6_diff_file_t *side, const h6_diff_file_t *parent)
{
    d->open = 0;
    int err = load(d, side, parent);
    if (!err)
        d->open = 1;
    return err;
}

int h6_diff_reverting(const h6_diff_t *d)
{
    return d->open && d->state == REVERTING;
}

uint32_t h6_diff_sectors(const h6_diff_t *d)
{
    return d->open ? d->disk : 0;
}

/* the bitmap of the block at that sector of the side file, or 0 */
static uint8_t *bitmap(h6_diff_t *d, uint32_t at)
{
    uint32_t slot = at / WHOLE % H6_DIFF_CACHE;

    if (d->cache[slot].at != at) {
        d->cache[slot].at = 0;
        if (io(&d->side, at, 1, d->cache[slot].bits, 0))
            return 0;
        d->cache[slot].at = at;
    }
    return d->cache[slot].bits;
}

/* a sector's bit, the first sector in the top bit of the first byte */
static int bit(const uint8_t *bits, uint32_t n)
{
    return bits[n / 8] >> (7 - n % 8) & 1;
}

int h6_diff_read(h6_diff_t *d, uint32_t lba, uint32_t count, uint8_t *data)
{
    if (!d->open)
        return H6_DIFF_IO;
    if (lba >= d->disk || count > d->disk - lba)
        return count ? H6_DIFF_RANGE : 0;

    while (count) {
        uint32_t block = lba / H6_DIFF_BLOCK, in = lba % H6_DIFF_BLOCK;
        uint32_t n = H6_DIFF_BLOCK - in < count ? H6_DIFF_BLOCK - in : count;
        uint32_t at = entry(d, block);

        if (at == UNUSED) {
            if (io(&d->parent, lba, n, data, 0))
                return H6_DIFF_IO;
        } else {
            const uint8_t *bits = bitmap(d, at);
            if (!bits)
                return H6_DIFF_IO;
            /* as many as come from the same file */
            int ours = bit(bits, in);
            uint32_t run = 1;
            while (run < n && bit(bits, in + run) == ours)
                run++;
            n = run;
            if (ours ? io(&d->side, at + 1 + in, n, data, 0) : io(&d->parent, lba, n, data, 0))
                return H6_DIFF_IO;
        }
        lba += n;
        count -= n;
        data += (uint64_t)n * SECTOR;
    }
    return 0;
}

static uint32_t free_blocks(const h6_diff_t *d)
{
    uint32_t end = d->side.sectors - 1;
    return d->next < end ? (end - d->next) / WHOLE : 0;
}

/* a table sector could not be written: what is there now? */
static void reread_table(h6_diff_t *d, uint32_t sector)
{
    if (io(&d->side, d->table + sector, 1, d->bat + sector * SECTOR, 0))
        d->open = 0;
    else
        count_blocks(d);
}

int h6_diff_write(h6_diff_t *d, uint32_t lba, uint32_t count, const uint8_t *data)
{
    if (!d->open)
        return H6_DIFF_IO;
    if (d->state != CLEAN)
        return H6_DIFF_MERGING;
    if (lba >= d->disk || count > d->disk - lba)
        return count ? H6_DIFF_RANGE : 0;
    if (!count)
        return 0;

    /* room for all of it, or nothing is done */
    uint32_t need = 0;
    for (uint32_t b = lba / H6_DIFF_BLOCK; b <= (lba + count - 1) / H6_DIFF_BLOCK; b++)
        need += entry(d, b) == UNUSED;
    if (need > free_blocks(d))
        return H6_DIFF_FULL;

    while (count) {
        uint32_t block = lba / H6_DIFF_BLOCK, in = lba % H6_DIFF_BLOCK;
        uint32_t n = H6_DIFF_BLOCK - in < count ? H6_DIFF_BLOCK - in : count;
        uint32_t at = entry(d, block);
        int fresh = at == UNUSED;
        if (fresh)
            at = d->next;

        /* 1: the data */
        if (io(&d->side, at + 1 + in, n, (void *)data, 1))
            return H6_DIFF_IO;

        /* 2: the bitmap */
        uint8_t *bits;
        if (fresh) {
            uint32_t slot = at / WHOLE % H6_DIFF_CACHE;
            d->cache[slot].at = 0;
            bits = d->cache[slot].bits;
            fill(bits, 0, SECTOR);
        } else if (!(bits = bitmap(d, at))) {
            return H6_DIFF_IO;
        }
        int changed = fresh;
        for (uint32_t i = in; i < in + n; i++)
            if (!bit(bits, i)) {
                bits[i / 8] |= 0x80 >> i % 8;
                changed = 1;
            }
        if (changed) {
            uint32_t slot = at / WHOLE % H6_DIFF_CACHE;
            d->cache[slot].at = 0;
            if (io(&d->side, at, 1, bits, 1))
                return H6_DIFF_IO;
            d->cache[slot].at = at;
        }

        /* 3: the table */
        if (fresh) {
            uint32_t sector = block / 128;
            put32(d->bat + 4 * block, at);
            if (io(&d->side, d->table + sector, 1, d->bat + sector * SECTOR, 1)) {
                reread_table(d, sector);
                return H6_DIFF_IO;
            }
            d->next = at + WHOLE;
            d->used++;
        }
        lba += n;
        count -= n;
        data += (uint64_t)n * SECTOR;
    }
    return 0;
}

void h6_diff_usage(const h6_diff_t *d, uint32_t *used, uint32_t *total)
{
    *used = d->open ? d->used : 0;
    *total = d->open ? d->used + free_blocks(d) : 0;
}

uint32_t h6_diff_percent(const h6_diff_t *d)
{
    uint32_t used, total;
    h6_diff_usage(d, &used, &total);
    return total ? (uint32_t)((uint64_t)used * 100 / total) : 0;
}

int h6_diff_merging(const h6_diff_t *d)
{
    return d->open && d->state == MERGING;
}

void h6_diff_merge_progress(const h6_diff_t *d, uint32_t *done, uint32_t *total)
{
    *total = d->open ? d->entries : 0;
    *done = d->open && d->state == MERGING ? d->merge_block : 0;
}

int h6_diff_merge_step(h6_diff_t *d)
{
    if (!d->open)
        return H6_DIFF_IO;
    if (d->state != MERGING) {
        d->merge_block = d->merge_sector = 0;
        if (d->state != CLEAN || set_state(d, MERGING))
            return H6_DIFF_IO;
        return 1;
    }

    for (; d->merge_block < d->entries; d->merge_block++, d->merge_sector = 0) {
        uint32_t at = entry(d, d->merge_block);
        if (at == UNUSED)
            continue;
        const uint8_t *bits = bitmap(d, at);
        if (!bits)
            return H6_DIFF_IO;
        /* never past the drive's end: what follows in the parent is its footer */
        uint32_t first = d->merge_block * H6_DIFF_BLOCK;
        uint32_t most = d->disk - first < H6_DIFF_BLOCK ? d->disk - first : H6_DIFF_BLOCK;
        uint32_t from = d->merge_sector;
        while (from < most && !bit(bits, from))
            from++;
        if (from >= most)
            continue;
        uint32_t n = 1;
        while (n < H6_DIFF_STEP && from + n < most && bit(bits, from + n))
            n++;
        if (io(&d->side, at + 1 + from, n, d->copy, 0) || io(&d->parent, first + from, n, d->copy, 1))
            return H6_DIFF_IO;
        d->merge_sector = from + n;
        return 1;
    }

    /* all of it is in the parent: the checkpoint is emptied, and only then is the merge over */
    if (clear_table(d) || set_state(d, CLEAN))
        return H6_DIFF_IO;
    d->merge_block = d->merge_sector = 0;
    return 0;
}
