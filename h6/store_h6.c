/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The writer behind store_h6.h: files and folders on a USB stick, FAT32 and exFAT, on a whole stick or in an MBR or GPT
 * partition (chosen as share_h6.c chooses it). It works as write_h6.c does, and much of it is that file's: the stick
 * holds the owner's own data, so what a change depends on is read and checked before the first write, and anything that
 * looks wrong stops it with nothing written. Nothing here touches the H6, so the file also builds on a PC.
 *
 * ORDER OF WRITES (with a stick that writes whole sectors, in the order they were sent)
 *   - FAT32: FSInfo's count of free clusters is marked unknown first, and put back last
 *   - a file that grows: the data goes into free clusters; they are marked taken, chained among themselves; the file's
 *     old last cluster is linked to them; the folder entry gets the new size. Lost clusters at worst, or a chain longer
 *     than the size (a PC cuts it; so does the next write here)
 *   - bytes inside the old size are written where they are
 *   - a file that shrinks: the entry first, then the chain is ended, then the clusters are freed
 *   - removed: the entry is struck, then the clusters freed
 *   - a folder that grows: the new cluster is zeroed, then marked, then linked, then (exFAT) the folder's length
 *   - a rename within one folder is one sector write when the sector has the room. Otherwise, and between folders, the
 *     old name is struck and then the new one written, with the volume marked dirty between the two: a cut there leaves
 *     neither name, the clusters intact for a PC to recover
 *   - exFAT: a file whose first two entries lie in two sectors (never so for one made here unless a folder had no other
 *     room) takes two writes to change size, marked dirty between. A folder whose entries lie so is not made longer
 *     (H6_STORE_FULL), so that no folder is ever at that risk
 *
 * A file's clusters are only freed as far as its size reaches: what a chain has beyond that is cut off and left lost,
 * never freed, so that a chain which wrongly runs on into another file does that file no harm.
 *
 * As for write_h6.c, a volume whose files share clusters, or whose free marks are wrong for other files, cannot be told
 * apart from a sound one without reading all of it, and is not.
 */

#include <stdint.h>

#include "store_h6.h"

#define SECTOR      512
#define WINDOW      32          /* sectors read at a time */
#define LIST_MOST   8192        /* clusters of the folders on the way, the bitmap and the up-case table */
#define DIR_MOST    (1u << 18)  /* 32-byte entries we follow in one folder: 8 MB */
#define SET_MOST    21          /* entries of one file */
#define ALIASES     4096        /* numbers tried in a short name, NAME~1234 */
#define NONE        0xffffffffu
#define BULK        128         /* sectors in one large transfer: 64 KB */
#define TABLE       32          /* sectors of a table or bitmap changed at a time */
#define BATCH       1024        /* clusters handled at a time */
#define NAME_MOST   106
#define WRITE_MOST  0x8000

static h6_store_raw_t disk;
static int (*flusher)(void);
static uint32_t (*clock_now)(void);
static int held;
static int why;                 /* the H6_STORE_ error of the call under way */

struct volume {
    int exfat;
    uint32_t base, length;      /* the volume, in sectors of the stick */
    uint32_t fat, fat_size, copies;
    uint32_t heap, clusters, root;
    uint32_t fsinfo;            /* FAT32: its sector, or 0 */
    unsigned shift;             /* a cluster is 1 << shift sectors */
};
static struct volume v;
static uint32_t volume_id;      /* a sum over the boot sector */

static uint8_t window[WINDOW * SECTOR] __attribute__((aligned(64)));
static uint32_t window_first, window_count;
static uint8_t edit[2 * SECTOR] __attribute__((aligned(64)));
/* a sector of a second table, kept apart: looking for free clusters goes from one table to the other and back */
static uint8_t mirror[SECTOR] __attribute__((aligned(64)));
static uint32_t mirror_lba = NONE;
static uint8_t bulk[BULK * SECTOR] __attribute__((aligned(64)));
static struct {                 /* the piece of a table in bulk[], and which of its sectors have changed */
    uint32_t first, count;
    uint8_t changed[TABLE];
} table;

static uint32_t list[LIST_MOST], listed;    /* clusters that are in use and must stay as they are */
static uint32_t bit_first, bit_count;       /* exFAT: the bitmap: a piece of list */
static uint32_t batch[BATCH];
static uint16_t capitals[256];              /* exFAT: the volume's up-case table, as far as Latin-1 */

struct folder {
    uint32_t first, count;      /* its clusters: a piece of list */
    uint32_t cluster;           /* the first of them */
    int root, contiguous;
    uint32_t parent_first, parent_count, at, more;  /* not the root: where its own entry is */
};
static struct folder dir;       /* the folder looked at now */

struct found {
    int found;
    uint32_t at, count;         /* FAT: the short entry and the long name's before it; exFAT: the file entry and how
                                   many follow it */
    uint32_t room;              /* where `need` free entries begin, or NONE */
    uint32_t end;               /* the first entry never used */
    uint32_t cluster;
    uint64_t length, valid;
    int contiguous;
    uint8_t attr;
};
static struct found hit;

static struct {                 /* the file last written, its chain already checked */
    int ok, contiguous, surplus;
    uint32_t id, first, have, tail, at_index, at_cluster;
} file;

static struct {                 /* kept for h6_store_t.space */
    int known;
    uint32_t free, clusters;
    unsigned shift;
} room_left;
static uint32_t hint;           /* where to look for a free cluster */
/*
 * FAT32's count of free clusters in FSInfo is marked unknown before clusters are taken or freed. Writing it back after
 * each file costs two writes a file, so it waits for the flush. due: that count, or NONE. It is only worth anything if
 * nobody else has written the stick since, which writes_now() (a count of all write commands to it) tells
 */
static uint32_t due = NONE;
static uint32_t (*writes_now)(void);
static uint32_t writes_seen;

static void others(void)
{
    if (writes_now && writes_now() != writes_seen) {
        due = NONE;
        writes_seen = writes_now();
    }
}

static uint8_t set[SET_MOST * 32], renamed[SET_MOST * 32], was[SET_MOST * 32];
static uint16_t longname[20 * 13];

static struct {                 /* the short name of a new file on FAT32 */
    char base[8], ext[3];
    int length;
    uint8_t taken[ALIASES / 8];
} alias;

static uint32_t le(const uint8_t *p, int n)
{
    uint32_t x = 0;
    while (n--)
        x = x << 8 | p[n];
    return x;
}

static uint64_t le64(const uint8_t *p)
{
    return le(p, 4) | (uint64_t)le(p + 4, 4) << 32;
}

static void put_le(uint8_t *p, uint64_t x, int n)
{
    while (n--) {
        *p++ = (uint8_t)x;
        x >>= 8;
    }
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

static int same(const uint8_t *p, const char *text)
{
    while (*text)
        if (*p++ != (uint8_t)*text++)
            return 0;
    return 1;
}

static int equal(const uint8_t *a, const uint8_t *b, uint32_t n)
{
    while (n--)
        if (*a++ != *b++)
            return 0;
    return 1;
}

/* the first reason is the one that is told */
static int fail(int error)
{
    if (!why)
        why = error;
    return -1;
}

static int damaged(void)
{
    return fail(H6_STORE_FAILED);
}

/* ---- sectors ---- */

/* a sector, reading up to run sectors from it at once; 0 on trouble. Good until the next call */
static const uint8_t *peek(uint32_t lba, uint32_t run)
{
    if (lba - window_first < window_count)
        return window + (lba - window_first) * SECTOR;
    if (run > WINDOW)
        run = WINDOW;
    if (!run)
        run = 1;
    window_count = 0;
    if (disk(lba, run, window, 0)) {
        run = 1;
        if (disk(lba, 1, window, 0)) {
            damaged();
            return 0;
        }
    }
    window_first = lba;
    window_count = run;
    return window;
}

static int take(uint32_t lba, uint32_t at)
{
    const uint8_t *b = peek(lba, 1);
    if (!b)
        return -1;
    copy(edit + at * SECTOR, b, SECTOR);
    return 0;
}

/* the only way to the stick's contents: nothing outside the volume, whatever has gone wrong */
static int put(uint32_t lba, uint32_t count, void *data)
{
    window_count = 0;
    mirror_lba = NONE;
    if (lba < v.base || lba - v.base >= v.length || count > v.length - (lba - v.base))
        return damaged();
    others();
    int failed = disk(lba, count, data, 1);
    if (writes_now)
        writes_seen = writes_now();
    if (failed) {
        due = NONE;
        return damaged();
    }
    return 0;
}

/* ---- the volume (as write_h6.c) ---- */

static int volume(uint32_t base)
{
    const uint8_t *b = peek(base, 1);
    uint64_t length, fat, size, heap;
    uint32_t clusters, root;

    if (!b || le(b + 510, 2) != 0xaa55)
        return 0;
    if (same(b + 3, "EXFAT   ")) {
        if (b[108] != 9 || b[109] > 16 || b[110] < 1 || b[110] > 2)
            return 0;
        v.exfat = 1;
        v.shift = b[109];
        length = le64(b + 72);
        size = le(b + 84, 4);
        fat = le(b + 80, 4) + (uint64_t)(b[110] == 2 && (b[106] & 1) ? size : 0);
        heap = le(b + 88, 4);
        clusters = le(b + 92, 4);
        root = le(b + 96, 4);
        v.copies = 1;
        v.fsinfo = 0;
    } else if (same(b + 82, "FAT32   ") && le(b + 11, 2) == SECTOR) {
        uint32_t per = b[13], reserved = le(b + 14, 2), fats = b[16], total = le(b + 32, 4);
        size = le(b + 36, 4);
        if (!per || (per & (per - 1)) || !reserved || !fats || fats > 4 || !size)
            return 0;
        v.exfat = 0;
        for (v.shift = 0; 1u << v.shift < per; v.shift++)
            ;
        heap = reserved + (uint64_t)fats * size;
        if (heap >= total)
            return 0;
        length = total;
        fat = reserved;
        v.copies = fats;
        if (b[40] & 0x80) {             /* one table only is in use */
            if ((b[40] & 15u) >= fats)
                return 0;
            fat += (uint64_t)(b[40] & 15) * size;
            v.copies = 1;
        }
        clusters = (uint32_t)((total - heap) >> v.shift);
        root = le(b + 44, 4);
        v.fsinfo = le(b + 48, 2);
        if (v.fsinfo >= reserved)
            v.fsinfo = 0;
    } else {
        return 0;
    }

    if (length > 0xffffffffu || base + length > 0xffffffffu)
        return 0;
    if (!fat || !size || fat >= length || size > length - fat || heap >= length || heap < fat + size)
        return 0;
    if (!clusters || clusters >= 0x0ffffff0 || (uint64_t)clusters << v.shift > length - heap)
        return 0;
    if (clusters + (uint64_t)2 > size * (SECTOR / 4))
        return 0;
    if (root < 2 || root - 2 >= clusters)
        return 0;
    v.base = base;
    v.length = (uint32_t)length;
    v.fat = base + (uint32_t)fat;
    v.fat_size = (uint32_t)size;
    v.heap = base + (uint32_t)heap;
    v.clusters = clusters;
    v.root = root;
    return 1;
}

static int within(uint64_t sectors)
{
    return v.length <= sectors ? 1 : damaged();
}

static int gpt(void)
{
    static uint8_t entries[SECTOR];
    const uint8_t *b = peek(1, 1);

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
            b = peek((uint32_t)at + i / per, 1);
            if (!b)
                return 0;
            copy(entries, b, SECTOR);
        }
        const uint8_t *e = entries + size * (i % per);
        uint32_t first = le(e + 32, 4);
        if (first && !le(e + 36, 4) && volume(first)) {
            uint64_t last = le64(e + 40);
            return within(last >= first ? last - first + 1 : 0);
        }
    }
    return 0;
}

static int find_volume(void)
{
    static uint8_t partitions[64];

    if (volume(0))
        return 1;
    const uint8_t *b = peek(0, 1);
    if (!b || le(b + 510, 2) != 0xaa55)
        return 0;
    copy(partitions, b + 446, 64);
    for (int i = 0; i < 4; i++) {
        const uint8_t *p = partitions + 16 * i;
        if (p[4] == 0xee)
            return gpt();
        if (p[4] && le(p + 8, 4) && volume(le(p + 8, 4)))
            return within(le(p + 12, 4));
    }
    return 0;
}

static int safe_to_write(void)
{
    const uint8_t *b = peek(v.base, 1);

    if (!b)
        return -1;
    if (!v.exfat) {
        if (le(b + 17, 2) || le(b + 19, 2) || le(b + 22, 2) || le(b + 42, 2))
            return damaged();
        if (b[65] & 3)
            return damaged();
        for (uint32_t k = 0; k < v.copies; k++) {
            b = peek(v.fat + k * v.fat_size, 1);
            if (!b)
                return -1;
            if ((le(b + 4, 4) & 0x0c000000) != 0x0c000000)
                return damaged();
        }
        return 0;
    }

    if (b[110] != 1 || b[105] != 1 || (b[106] & 6))
        return damaged();
    uint32_t sum = 0;
    for (uint32_t s = 0; s < 11; s++) {
        b = peek(v.base + s, 12 - s);
        if (!b)
            return -1;
        for (int i = 0; i < SECTOR; i++)
            if (s || (i != 106 && i != 107 && i != 112))
                sum = (sum >> 1 | sum << 31) + b[i];
    }
    b = peek(v.base + 11, 1);
    if (!b)
        return -1;
    for (int i = 0; i < SECTOR; i += 4)
        if (le(b + i, 4) != sum)
            return damaged();
    return 0;
}

/* ---- clusters ---- */

static int in_volume(uint32_t c)
{
    return c >= 2 && c - 2 < v.clusters;
}

static uint32_t sector_of(uint32_t c)
{
    return v.heap + ((c - 2) << v.shift);
}

static unsigned cluster_bits(void)
{
    return v.shift + 9;
}

static uint64_t clusters_for(uint64_t size)
{
    return (size + ((uint64_t)1 << cluster_bits()) - 1) >> cluster_bits();
}

static int fat_get(uint32_t k, uint32_t c, uint32_t *value)
{
    uint32_t s = c / (SECTOR / 4), lba = v.fat + k * v.fat_size + s;
    const uint8_t *b;
    if (!k) {
        b = peek(lba, v.fat_size - s);
        if (!b)
            return -1;
    } else {
        if (lba != mirror_lba) {
            mirror_lba = NONE;
            if (disk(lba, 1, mirror, 0))
                return damaged();
            mirror_lba = lba;
        }
        b = mirror;
    }
    *value = le(b + 4 * (c % (SECTOR / 4)), 4);
    if (!v.exfat)
        *value &= 0x0fffffff;
    return 0;
}

static uint32_t chain_end(void)
{
    return v.exfat ? 0xfffffff8 : 0x0ffffff8;
}

static uint32_t end_mark(void)
{
    return v.exfat ? 0xffffffff : 0x0fffffff;
}

static uint32_t bit_sector(uint32_t c)
{
    uint32_t s = (c - 2) / (SECTOR * 8);
    return sector_of(list[bit_first + (s >> v.shift)]) + (s & ((1u << v.shift) - 1));
}

static int bit_get(uint32_t c)
{
    uint32_t s = (c - 2) / (SECTOR * 8);
    const uint8_t *b = peek(bit_sector(c), (1u << v.shift) - (s & ((1u << v.shift) - 1)));
    if (!b)
        return -1;
    return b[(c - 2) / 8 % SECTOR] >> ((c - 2) % 8) & 1;
}

/* 1 if cluster c is marked free (in every table), 0 if not, -1 on trouble */
static int is_free(uint32_t c)
{
    if (v.exfat) {
        int taken = bit_get(c);
        return taken < 0 ? -1 : !taken;
    }
    for (uint32_t k = 0; k < v.copies; k++) {
        uint32_t value;
        if (fat_get(k, c, &value))
            return -1;
        if (value)
            return 0;
    }
    return 1;
}

static int in_list(uint32_t c)
{
    for (uint32_t i = 0; i < listed; i++)
        if (list[i] == c)
            return 1;
    return 0;
}

static int gather(uint32_t first, uint32_t count)
{
    uint32_t c = first;

    for (uint32_t i = 0;; i++) {
        if (!in_volume(c))
            return damaged();
        if (listed == LIST_MOST)        /* a circle ends up here too */
            return damaged();
        list[listed++] = c;
        if (count) {
            if (i + 1 == count)
                return 0;
            c++;
        } else {
            if (fat_get(0, c, &c))
                return -1;
            if (c >= chain_end())
                return 0;
        }
    }
}

/*
 * Choose n free clusters, from `from` on, into batch[]; nothing is marked. H6_STORE_FULL when there are not so many
 */
static int choose(uint32_t n, uint32_t from)
{
    uint32_t got = 0;

    if (!in_volume(from))
        from = 2;
    for (uint32_t i = 0, c = from; got < n && i < v.clusters; i++, c = c - 1 < v.clusters ? c + 1 : 2) {
        int free = is_free(c);
        if (free < 0)
            return -1;
        if (!free)
            continue;
        /* free, yet in use: the marks are not to be trusted */
        if (in_list(c))
            return damaged();
        batch[got++] = c;
    }
    return got == n ? 0 : fail(H6_STORE_FULL);
}

static int count_free(uint32_t *out)
{
    uint32_t n = 0;

    for (uint32_t c = 2; c < v.clusters + 2; c++) {
        uint32_t value;
        if (v.exfat) {
            int taken = bit_get(c);
            if (taken < 0)
                return -1;
            value = (uint32_t)taken;
        } else if (fat_get(0, c, &value)) {
            return -1;
        }
        n += !value;
    }
    *out = n;
    return 0;
}

static int table_flush(void)
{
    for (uint32_t i = 0; i < table.count;) {
        if (!table.changed[i]) {
            i++;
            continue;
        }
        uint32_t n = 1;
        while (i + n < table.count && table.changed[i + n])
            n++;
        if (put(table.first + i, n, bulk + i * SECTOR))
            return -1;
        i += n;
    }
    table.count = 0;
    return 0;
}

static uint8_t *table_sector(uint32_t lba, uint32_t left)
{
    if (lba - table.first >= table.count) {
        if (table_flush())
            return 0;
        uint32_t n = left < TABLE ? left : TABLE;
        if (disk(lba, n, bulk, 0)) {
            damaged();
            return 0;
        }
        table.first = lba;
        table.count = n;
        clear(table.changed, sizeof table.changed);
    }
    table.changed[lba - table.first] = 1;
    return bulk + (lba - table.first) * SECTOR;
}

static int table_set(uint32_t k, uint32_t c, uint32_t value)
{
    uint32_t s = c / (SECTOR / 4);
    uint8_t *e = table_sector(v.fat + k * v.fat_size + s, v.fat_size - s);
    if (!e)
        return -1;
    e += 4 * (c % (SECTOR / 4));
    if (!v.exfat)
        value |= le(e, 4) & 0xf0000000;
    put_le(e, value, 4);
    return 0;
}

/* in every table, chain these clusters together, or free them */
static int table_write(const uint32_t *c, uint32_t n, int chain)
{
    table.count = 0;
    for (uint32_t k = 0; k < v.copies; k++) {
        for (uint32_t i = 0; i < n; i++)
            if (table_set(k, c[i], !chain ? 0 : i + 1 < n ? c[i + 1] : end_mark()))
                return -1;
        if (table_flush())
            return -1;
    }
    return 0;
}

/* in every table, cluster from is followed by to */
static int table_link(uint32_t from, uint32_t to)
{
    table.count = 0;
    for (uint32_t k = 0; k < v.copies; k++)
        if (table_set(k, from, to) || table_flush())
            return -1;
    return 0;
}

/* count clusters in one piece from first get their chain in the table, the last one followed by next */
static int table_run(uint32_t first, uint32_t count, uint32_t next)
{
    table.count = 0;
    for (uint32_t k = 0; k < v.copies; k++) {
        for (uint32_t i = 0; i < count; i++)
            if (table_set(k, first + i, i + 1 < count ? first + i + 1 : next))
                return -1;
        if (table_flush())
            return -1;
    }
    return 0;
}

static int bitmap_write(const uint32_t *c, uint32_t n, int taken)
{
    table.count = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t s = (c[i] - 2) / (SECTOR * 8);
        uint8_t *b = table_sector(bit_sector(c[i]), (1u << v.shift) - (s & ((1u << v.shift) - 1)));
        if (!b)
            return -1;
        b += (c[i] - 2) / 8 % SECTOR;
        uint8_t mask = (uint8_t)(1 << (c[i] - 2) % 8);
        *b = taken ? *b | mask : *b & (uint8_t)~mask;
    }
    return table_flush();
}

/* mark count clusters from first free: in one piece, or by the table. 0, or -1: the rest stays taken */
static int free_chain(uint32_t first, uint32_t count, int contiguous)
{
    uint32_t c = first;

    for (uint32_t done = 0; done < count;) {
        uint32_t n = count - done < BATCH ? count - done : BATCH;
        for (uint32_t i = 0; i < n; i++) {
            if (!in_volume(c))
                return damaged();
            batch[i] = c;
            if (contiguous || done + i + 1 == count)
                c++;
            else if (fat_get(0, c, &c))
                return -1;
        }
        /* an exFAT file in one piece has nothing in the table */
        if (!(v.exfat && contiguous) && table_write(batch, n, 0))
            return -1;
        if (v.exfat && bitmap_write(batch, n, 0))
            return -1;
        done += n;
    }
    return 0;
}

/* ---- FSInfo and the count of free clusters ---- */

static int fsinfo_read(void)
{
    if (v.exfat || !v.fsinfo || take(v.base + v.fsinfo, 0))
        return 0;
    return le(edit, 4) == 0x41615252 && le(edit + 484, 4) == 0x61417272 && le(edit + 508, 4) == 0xaa550000;
}

static int fsinfo_write(uint32_t free, uint32_t next)
{
    if (!fsinfo_read())
        return damaged();
    put_le(edit + 488, free, 4);
    put_le(edit + 492, next, 4);
    return put(v.base + v.fsinfo, 1, edit);
}

static struct {
    int known;
    uint32_t free, next;
} info;

/* before clusters are taken or freed */
static int info_begin(void)
{
    info.known = 0;
    if (!fsinfo_read())
        return 0;
    info.free = le(edit + 488, 4);
    info.next = le(edit + 492, 4);
    others();
    if (info.free == NONE && due != NONE) {     /* marked already, and the count not yet written back */
        info.free = due;
        info.known = 1;
        due = NONE;
        return 0;
    }
    due = NONE;
    if (info.free == NONE || info.free > v.clusters)
        return 0;
    info.known = 1;
    return fsinfo_write(NONE, info.next);
}

/* after: `taken` clusters more are in use (less than 0: fewer) */
static void info_end(int64_t taken)
{
    if (room_left.known) {
        int64_t free = (int64_t)room_left.free - taken;
        if (free < 0 || free > v.clusters)
            room_left.known = 0;
        else
            room_left.free = (uint32_t)free;
    }
    if (info.known) {
        int64_t free = (int64_t)info.free - taken;
        if (free >= 0 && free <= v.clusters) {
            if (writes_now)
                due = (uint32_t)free;
            else
                fsinfo_write((uint32_t)free, hint);
        }
    }
}

/* ---- names ---- */

static uint32_t fold(uint32_t c)
{
    if (v.exfat)
        return c < 256 ? capitals[c] : c;
    if ((c >= 'a' && c <= 'z') || (c >= 0xe0 && c <= 0xfe && c != 0xf7))
        return c - 32;
    return c;
}

/* for the short names only, which we keep to ASCII */
static uint8_t upper(uint8_t c)
{
    return c >= 'a' && c <= 'z' ? c - 32 : c;
}

/* does a name in UTF-16 units spell these n Latin-1 characters, ignoring case? */
static int spells(const uint16_t *units, uint32_t length, const char *name, uint32_t n)
{
    if (length != n)
        return 0;
    for (uint32_t i = 0; i < n; i++)
        if (fold(units[i]) != fold((uint8_t)name[i]))
            return 0;
    return 1;
}

static int short_spells(const uint8_t *e, const char *name, uint32_t n)
{
    uint16_t u[12];
    uint32_t m = 0, base = 8, ext = 3;

    /* bytes above 127 are in a code page we do not know */
    for (int i = 0; i < 11; i++)
        if (e[i] >= 128)
            return 0;
    while (base && e[base - 1] == ' ')
        base--;
    while (ext && e[8 + ext - 1] == ' ')
        ext--;
    for (uint32_t i = 0; i < base; i++)
        u[m++] = e[i];
    if (ext)
        u[m++] = '.';
    for (uint32_t i = 0; i < ext; i++)
        u[m++] = e[8 + i];
    return spells(u, m, name, n);
}

static void alias_seen(const uint8_t *e)
{
    int end = 8, tilde, digits, number = 0;

    for (int i = 0; i < 3; i++)
        if (upper(e[8 + i]) != (uint8_t)alias.ext[i])
            return;
    while (end && e[end - 1] == ' ')
        end--;
    for (tilde = end - 1; tilde >= 0 && e[tilde] != '~'; tilde--)
        ;
    digits = end - tilde - 1;
    if (tilde < 1 || digits < 1 || digits > 4 || e[tilde + 1] == '0')
        return;
    for (int i = tilde + 1; i < end; i++) {
        if (e[i] < '0' || e[i] > '9')
            return;
        number = number * 10 + e[i] - '0';
    }
    if (number >= ALIASES || tilde != (alias.length < 7 - digits ? alias.length : 7 - digits))
        return;
    for (int i = 0; i < tilde; i++)
        if (upper(e[i]) != (uint8_t)alias.base[i])
            return;
    alias.taken[number / 8] |= (uint8_t)(1 << number % 8);
}

static void alias_seen_long(const uint16_t *u, uint32_t n)
{
    uint8_t e[11];
    uint32_t dot = n;

    for (uint32_t i = 0; i < n; i++) {
        if (u[i] > 126)
            return;
        if (u[i] == '.')
            dot = i;
    }
    if (!dot || dot > 8 || (dot < n && n - dot - 1 > 3))
        return;
    for (int i = 0; i < 11; i++)
        e[i] = ' ';
    for (uint32_t i = 0; i < dot; i++)
        e[i] = (uint8_t)u[i];
    for (uint32_t i = 0; i < 3 && dot + 1 + i < n; i++)
        e[8 + i] = (uint8_t)u[dot + 1 + i];
    alias_seen(e);
}

static void alias_basis(const char *name, uint32_t n)
{
    uint32_t i = 0, dot = n;

    clear(&alias, sizeof alias);
    while (i < n && (name[i] == '.' || name[i] == ' '))
        i++;
    for (uint32_t k = i; k < n; k++)
        if (name[k] == '.')
            dot = k;
    for (int k = 0; k < 3; k++)
        alias.ext[k] = ' ';
    for (int pass = 0; pass < 2; pass++) {
        uint32_t from = pass ? dot + 1 : i, to = pass ? n : dot;
        int m = 0, most = pass ? 3 : 8;
        for (uint32_t k = from; k < to && m < most; k++) {
            uint8_t c = upper((uint8_t)name[k]);
            if (c == ' ' || c == '.')
                continue;
            if (c >= 127 || c == '+' || c == ',' || c == ';' || c == '=' || c == '[' || c == ']')
                c = '_';
            (pass ? alias.ext : alias.base)[m++] = (char)c;
        }
        if (!pass)
            alias.length = m;
    }
    if (!alias.length)
        alias.base[alias.length++] = '_';
}

static int alias_make(uint8_t *out)
{
    for (int number = 1; number < ALIASES; number++) {
        if (alias.taken[number / 8] & 1 << number % 8)
            continue;
        int digits = number > 999 ? 4 : number > 99 ? 3 : number > 9 ? 2 : 1;
        int keep = alias.length < 7 - digits ? alias.length : 7 - digits;
        for (int i = 0; i < 8; i++)
            out[i] = i < keep ? (uint8_t)alias.base[i] : ' ';
        out[keep] = '~';
        for (int i = digits, x = number; i; i--, x /= 10)
            out[keep + i] = (uint8_t)('0' + x % 10);
        copy(out + 8, (const uint8_t *)alias.ext, 3);
        return 0;
    }
    return fail(H6_STORE_FULL);
}

/* a name we may give: its length into *length */
static int check_name(const char *name, uint32_t *length)
{
    static const char bad[] = "\"*/:<>?\\|";
    uint32_t n = 0;

    for (; name[n]; n++) {
        uint8_t c = (uint8_t)name[n];
        if (n == NAME_MOST || c < 32 || (c >= 127 && c < 160))
            return fail(H6_STORE_BAD_NAME);
        for (const char *p = bad; *p; p++)
            if (c == (uint8_t)*p)
                return fail(H6_STORE_BAD_NAME);
    }
    if (!n || name[n - 1] == '.' || name[n - 1] == ' ')
        return fail(H6_STORE_BAD_NAME);
    *length = n;
    return 0;
}

/* ---- folders ---- */

static uint32_t slots(void)
{
    uint64_t n = (uint64_t)dir.count << (v.shift + 4);
    return n > DIR_MOST ? DIR_MOST : (uint32_t)n;
}

static uint32_t slot_sector(uint32_t k)
{
    uint32_t in = k & ((16u << v.shift) - 1);
    return sector_of(list[dir.first + (k >> (v.shift + 4))]) + in / (SECTOR / 32);
}

static const uint8_t *slot(uint32_t k)
{
    uint32_t in = k & ((16u << v.shift) - 1);
    const uint8_t *b = peek(slot_sector(k), (1u << v.shift) - in / (SECTOR / 32));
    return b ? b + 32 * (k % (SECTOR / 32)) : 0;
}

/* free entries as they go by: `need` of them in one sector is best, else across two */
static struct {
    uint32_t need, run, in_sector, one, any;
} space;

static void free_slot(uint32_t k)
{
    if (!(k % (SECTOR / 32)))
        space.in_sector = 0;
    space.run++;
    space.in_sector++;
    if (space.need && space.in_sector >= space.need && space.one == NONE)
        space.one = k + 1 - space.need;
    if (space.need && space.run >= space.need && space.any == NONE)
        space.any = k + 1 - space.need;
}

static void used_slot(void)
{
    space.run = space.in_sector = 0;
}

static int free_rest(uint32_t end)
{
    uint32_t total = slots();

    if (end == total && (uint64_t)dir.count << (v.shift + 4) > total)
        return damaged();
    for (uint32_t k = end; k < total && k < end + 3 * (SECTOR / 32) && space.one == NONE; k++)
        free_slot(k);
    hit.end = end;
    hit.room = space.one != NONE ? space.one : space.any;
    if (hit.room == NONE || hit.room + space.need <= end)
        return 0;
    /* the end moves up: what the new entries cover, and the entry after them, must be blank */
    for (uint32_t k = end; k <= hit.room + space.need && k < total; k++) {
        const uint8_t *e = slot(k);
        if (!e)
            return -1;
        if (e[0])
            return damaged();
    }
    return 0;
}

static int find_fat(const char *name, uint32_t n)
{
    static const uint8_t place[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    uint32_t total = slots(), length = 0, by_long = 0, by_short = 0;
    int expect = -1;
    uint8_t checksum = 0, attr[2];
    uint32_t at[2] = { 0, 0 }, pieces[2], cluster[2], size[2];

    for (uint32_t k = 0; k < total; k++) {
        const uint8_t *e = slot(k);
        if (!e)
            return -1;
        if (!e[0]) {
            total = k;
            break;
        }
        if (e[0] == 0xe5) {
            free_slot(k);
            expect = -1;
            continue;
        }
        used_slot();
        if ((e[11] & 0x3f) == 0x0f) {
            int order = e[0] & 0x1f;
            if ((e[0] & 0x40) && order >= 1 && order <= 20) {
                clear(longname, sizeof longname);
                expect = order;
                checksum = e[13];
                length = (uint32_t)order * 13;
            }
            if (order != expect || !order || e[13] != checksum) {
                expect = -1;
                continue;
            }
            for (int i = 0; i < 13; i++)
                longname[(order - 1) * 13 + i] = (uint16_t)le(e + place[i], 2);
            expect = order - 1;
            continue;
        }
        if (e[11] & 0x08) {
            expect = -1;
            continue;
        }
        int has_long = 0;
        if (!expect) {
            uint8_t sum = 0;
            for (int i = 0; i < 11; i++)
                sum = (uint8_t)((sum >> 1 | sum << 7) + e[i]);
            has_long = sum == checksum;
        }
        expect = -1;
        alias_seen(e);
        int which = -1;
        if (has_long) {
            uint32_t m = 0;
            while (m < length && longname[m] && longname[m] != 0xffff)
                m++;
            alias_seen_long(longname, m);
            if (spells(longname, m, name, n)) {
                which = 0;
                by_long++;
            }
        }
        if (which < 0 && short_spells(e, name, n)) {
            which = 1;
            by_short++;
        }
        if (which >= 0) {
            at[which] = k;
            attr[which] = e[11];
            pieces[which] = has_long ? length / 13 : 0;
            cluster[which] = le(e + 20, 2) << 16 | le(e + 26, 2);
            size[which] = le(e + 28, 4);
        }
    }
    if (by_long > 1 || (!by_long && by_short > 1))
        return damaged();
    if (by_long || by_short) {
        int i = by_long ? 0 : 1;
        hit.found = 1;
        hit.at = at[i];
        hit.count = pieces[i];
        hit.attr = attr[i];
        hit.cluster = cluster[i];
        hit.length = hit.valid = attr[i] & 0x10 ? 0 : size[i];
        hit.contiguous = 0;
    }
    return free_rest(total);
}

static uint16_t set_sum(const uint8_t *entries, uint32_t count)
{
    uint16_t sum = 0;
    for (uint32_t i = 0; i < 32 * count; i++)
        if (i != 2 && i != 3)
            sum = (uint16_t)((sum >> 1 | sum << 15) + entries[i]);
    return sum;
}

/* the set that begins at entry k into set[]: how many follow the first, or -1 */
static int read_set(uint32_t k, uint32_t total)
{
    const uint8_t *e = slot(k);
    if (!e)
        return -1;
    int more = e[1];
    if (more < 2 || more > 18 || k + more >= total)
        return damaged();
    for (int i = 0; i <= more; i++) {
        e = slot(k + i);
        if (!e)
            return -1;
        if (i && (e[0] & 0xc0) != 0xc0)
            return damaged();
        copy(set + 32 * i, e, 32);
    }
    if (set_sum(set, more + 1) != le(set + 2, 2) || set[32] != 0xc0 || !set[35] || (set[35] + 14) / 15 > more - 1)
        return damaged();
    for (int i = 0; i < (set[35] + 14) / 15; i++)
        if (set[64 + 32 * i] != 0xc1)
            return damaged();
    return more;
}

static int find_exfat(const char *name, uint32_t n)
{
    uint32_t total = slots();

    for (uint32_t k = 0; k < total; k++) {
        const uint8_t *e = slot(k);
        if (!e)
            return -1;
        if (!e[0]) {
            total = k;
            break;
        }
        if (!(e[0] & 0x80)) {
            free_slot(k);
            continue;
        }
        used_slot();
        if (e[0] != 0x85)
            continue;
        int more = read_set(k, total);
        if (more < 0)
            return -1;
        uint32_t length = set[35];
        for (uint32_t i = 0; i < length; i++)
            longname[i] = (uint16_t)le(set + 64 + 32 * (i / 15) + 2 + 2 * (i % 15), 2);
        if (spells(longname, length, name, n)) {
            if (hit.found)
                return damaged();
            hit.found = 1;
            hit.at = k;
            hit.count = (uint32_t)more;
            hit.attr = set[4];
            hit.contiguous = (set[33] & 2) != 0;
            hit.cluster = le(set + 52, 4);
            hit.valid = le64(set + 40);
            hit.length = le64(set + 56);
            if (!(set[33] & 1) || hit.valid > hit.length)
                return damaged();
        }
        k += (uint32_t)more;
    }
    return free_rest(total);
}

/* look for a name in the folder, and for `need` free entries in a row */
static int find(const char *name, uint32_t n, uint32_t need)
{
    clear(&hit, sizeof hit);
    clear(&space, sizeof space);
    space.need = need;
    space.one = space.any = hit.room = NONE;
    return v.exfat ? find_exfat(name, n) : find_fat(name, n);
}

static int all_taken(uint32_t from)
{
    for (uint32_t i = from; i < listed; i++) {
        int taken = bit_get(list[i]);
        if (taken != 1)
            return taken < 0 ? -1 : damaged();
    }
    return 0;
}

/* the up-case table's first 256 characters: it names them in order, 0xffff and a count for those that stay as they are */
static int read_capitals(uint32_t first, uint32_t length)
{
    uint32_t code = 0;
    int skip = 0;

    for (uint32_t i = 0; i < 256; i++)
        capitals[i] = (uint16_t)i;
    for (uint32_t at = 0; at + 2 <= length && code < 256; at += 2) {
        uint32_t s = at / SECTOR;
        const uint8_t *b = peek(sector_of(list[first + (s >> v.shift)]) + (s & ((1u << v.shift) - 1)), 1);
        if (!b)
            return -1;
        uint32_t t = le(b + at % SECTOR, 2);
        if (skip) {
            code += t;
            skip = 0;
        } else if (t == 0xffff) {
            skip = 1;
        } else {
            capitals[code++] = (uint16_t)t;
        }
    }
    return 0;
}

static void use_root(uint32_t count)
{
    clear(&dir, sizeof dir);
    dir.root = 1;
    dir.count = count;
    dir.cluster = v.root;
}

static uint32_t root_count;

/* the root folder, and on exFAT the bitmap and the up-case table, which are named there */
static int open_root(void)
{
    listed = 0;
    if (gather(v.root, 0))
        return -1;
    root_count = listed;
    use_root(listed);
    if (!v.exfat)
        return 0;

    uint32_t bitmap = 0, up = 0, total = slots();
    uint64_t bitmap_length = 0, up_length = 0;
    for (uint32_t k = 0; k < total; k++) {
        const uint8_t *e = slot(k);
        if (!e)
            return -1;
        if (!e[0])
            break;
        if (e[0] == 0x81 && !(e[1] & 1)) {
            bitmap = le(e + 20, 4);
            bitmap_length = le64(e + 24);
        } else if (e[0] == 0x82) {
            up = le(e + 20, 4);
            up_length = le64(e + 24);
        }
    }
    unsigned bytes = cluster_bits();
    if (!bitmap || bitmap_length < (v.clusters + 7) / 8 || bitmap_length > 0x2000000 || !up || !up_length ||
        up_length > 0x20000)
        return damaged();
    bit_first = listed;
    if (gather(bitmap, 0))
        return -1;
    bit_count = listed - bit_first;
    if ((uint64_t)bit_count << bytes < (v.clusters + 7) / 8)
        return damaged();
    uint32_t up_first = listed;
    if (gather(up, 0))
        return -1;
    if ((uint64_t)(listed - up_first) << bytes < up_length)
        return damaged();
    if (all_taken(0))
        return -1;
    return read_capitals(up_first, (uint32_t)up_length);
}

/* into the folder of that name */
static int open_folder(const char *name, uint32_t n)
{
    if (name[0] == '.' && (n == 1 || (n == 2 && name[1] == '.')))
        return fail(H6_STORE_NOT_FOUND);
    if (find(name, n, 0))
        return -1;
    if (!hit.found || !(hit.attr & 0x10))
        return fail(H6_STORE_NOT_FOUND);
    uint32_t count = 0, from = listed;
    if (v.exfat) {
        unsigned bytes = cluster_bits();
        if (!hit.length || hit.length > 0x10000000 || (hit.length & ((1u << bytes) - 1)))
            return damaged();
        count = (uint32_t)(hit.length >> bytes);
    }
    if (gather(hit.cluster, v.exfat && hit.contiguous ? count : 0))
        return -1;
    if (v.exfat) {
        /* a chain may run on past the length, if the power went while the folder was being made longer */
        if (listed - from < count)
            return damaged();
        listed = from + count;
        if (all_taken(from))
            return -1;
    }
    struct folder in;
    clear(&in, sizeof in);
    in.first = from;
    in.count = listed - from;
    in.cluster = hit.cluster;
    in.contiguous = hit.contiguous;
    in.parent_first = dir.first;
    in.parent_count = dir.count;
    in.at = hit.at;
    in.more = hit.count;
    dir = in;
    return 0;
}

/* find the volume and check it may be written */
static int mount(void)
{
    int found = find_volume();
    if (found != 1)
        return damaged();
    if (safe_to_write())
        return -1;
    const uint8_t *b = peek(v.base, 1);
    if (!b)
        return -1;
    uint32_t sum = v.base;
    for (int i = 0; i < SECTOR; i++)
        if (!v.exfat || (i != 106 && i != 107 && i != 112))
            sum = (sum >> 1 | sum << 31) + b[i];
    if (sum != volume_id) {
        volume_id = sum;
        file.ok = room_left.known = 0;
        hint = 0;
        due = NONE;
    }
    if (open_root())
        return -1;
    if (!hint && fsinfo_read())
        hint = le(edit + 492, 4);
    return 0;
}

static const char *home = "";

void h6_store_set_home(const char *folder)
{
    home = folder;
}

/* from the folder looked at (the root) to the folder of `path`; the name is left in *name, *n. not: a folder to shun */
static int walk_to(const char *path, const char **name, uint32_t *n, uint32_t shun)
{
    const char *last = path;

    for (const char *p = path; *p; p++)
        if (*p == '/')
            last = p + 1;
    static const char own[] = "baremetal/";
    uint32_t k = 0;
    while (own[k] && path[k] == own[k])
        k++;
    if (home[0] && !own[k]) {               /* share_set_home(): the app's folder, here too */
        for (const char *h = home; *h;) {
            uint32_t m = 0;
            while (h[m] && h[m] != '/')
                m++;
            if (m) {
                if (open_folder(h, m))
                    return -1;
                if (shun && dir.cluster == shun)
                    return fail(H6_STORE_BUSY);
            }
            h += m + (h[m] == '/');
        }
        path += k;
    } else if (home[0] && !path[k] && own[k] == '/')
        return fail(H6_STORE_EXISTS);       /* the app's folder itself: not a new one at the top of the stick */
    for (const char *p = path; p < last;) {
        uint32_t m = 0;
        while (p[m] != '/')
            m++;
        if (m) {
            if (open_folder(p, m))
                return -1;
            if (shun && dir.cluster == shun)
                return fail(H6_STORE_BUSY);
        }
        p += m + 1;
    }
    uint32_t m = 0;
    while (last[m])
        m++;
    if (!m)
        return fail(H6_STORE_BUSY);         /* the root itself */
    *name = last;
    *n = m;
    return 0;
}

/* the file or folder at path, which must be there: its folder into dir, itself into hit */
static int open_entry(const char *path, const char **name, uint32_t *n)
{
    if (mount() || walk_to(path, name, n, 0) || find(*name, *n, 0))
        return -1;
    return hit.found ? 0 : fail(H6_STORE_NOT_FOUND);
}

static int write_entries(uint32_t at, uint32_t count, int backwards)
{
    uint32_t first = at / (SECTOR / 32), last = (at + count - 1) / (SECTOR / 32);

    for (uint32_t i = 0; i <= last - first; i++) {
        uint32_t s = backwards ? last - i : first + i, lba = slot_sector(s * (SECTOR / 32));
        if (take(lba, 0))
            return -1;
        for (uint32_t k = at; k < at + count; k++)
            if (k / (SECTOR / 32) == s)
                copy(edit + 32 * (k % (SECTOR / 32)), set + 32 * (k - at), 32);
        if (put(lba, 1, edit))
            return -1;
    }
    return 0;
}

static int add_entries(uint32_t count, int backwards)
{
    uint32_t stop = backwards ? (hit.room + count - 1) & ~(uint32_t)(SECTOR / 32 - 1) : hit.room;

    for (uint32_t k = hit.end; k < stop;) {
        uint32_t lba = slot_sector(k);
        if (take(lba, 0))
            return -1;
        do
            edit[32 * (k % (SECTOR / 32))] = v.exfat ? 0x05 : 0xe5;
        while (++k < stop && k % (SECTOR / 32));
        if (put(lba, 1, edit))
            return -1;
    }
    return write_entries(hit.room, count, backwards);
}

/* set or clear the mark that says the volume is being changed */
static int dirty(int on)
{
    if (take(v.base, 0))
        return -1;
    uint8_t *flag = edit + (v.exfat ? 106 : 65), bit = v.exfat ? 2 : 1;
    *flag = on ? *flag | bit : *flag & (uint8_t)~bit;
    return put(v.base, 1, edit);
}

/* ---- the entry of what is there ---- */

/* what of an entry is to change */
struct change {
    int contents;                       /* first, length, valid and contiguous */
    uint32_t first;
    uint64_t length, valid;
    int contiguous;
    uint8_t attr_set, attr_clear;
    uint32_t stamp;                     /* 0: the date stays */
};

/* change the entry at `at` of the folder looked at; more: the entries after it (exFAT) */
static int update_entry(uint32_t at, uint32_t more, const struct change *c)
{
    if (!v.exfat) {
        uint32_t lba = slot_sector(at);
        if (take(lba, 0))
            return -1;
        uint8_t *e = edit + 32 * (at % (SECTOR / 32));
        e[11] = (uint8_t)((e[11] & ~c->attr_clear) | c->attr_set);
        if (c->contents) {
            put_le(e + 20, c->first >> 16, 2);
            put_le(e + 26, c->first, 2);
            put_le(e + 28, c->length, 4);
        }
        if (c->stamp) {
            put_le(e + 18, c->stamp >> 16, 2);
            put_le(e + 22, c->stamp, 4);
        }
        return put(lba, 1, edit);
    }

    if (read_set(at, slots()) != (int)more)
        return damaged();
    set[4] = (uint8_t)((set[4] & ~c->attr_clear) | c->attr_set);
    if (c->stamp) {
        put_le(set + 12, c->stamp, 4);
        put_le(set + 16, c->stamp, 4);
        set[21] = 0;
        set[23] = set[24] = 0;          /* local time */
    }
    if (c->contents) {
        set[33] = (uint8_t)((set[33] & ~3) | (c->contiguous && c->first ? 3 : 1));
        put_le(set + 40, c->valid, 8);
        put_le(set + 52, c->first, 4);
        put_le(set + 56, c->length, 8);
    }
    put_le(set + 2, set_sum(set, more + 1), 2);

    if (at / (SECTOR / 32) == (at + 1) / (SECTOR / 32))
        return write_entries(at, 2, 0);

    uint32_t one = slot_sector(at), two = slot_sector(at + 1);
    if (take(one, 0) || take(two, 1))
        return -1;
    copy(edit + 32 * (at % (SECTOR / 32)), set, 32);
    if (equal(edit + SECTOR, set + 32, 32))
        return put(one, 1, edit);       /* only the first changes: one write */
    copy(edit + SECTOR, set + 32, 32);
    static uint8_t both[2 * SECTOR] __attribute__((aligned(64)));
    copy(both, edit, 2 * SECTOR);
    if (dirty(1))
        return -1;
    if (two == one + 1) {
        if (put(one, 2, both))
            return -1;
    } else if (put(one, 1, both) || put(two, 1, both + SECTOR)) {
        return -1;
    }
    return dirty(0);
}

/* ---- new entries ---- */

static uint32_t when(void)
{
    return clock_now ? clock_now() : 0;
}

static uint32_t entries(uint32_t n)
{
    return v.exfat ? 2 + (n + 14) / 15 : 1 + (n + 12) / 13;
}

/* the long name's pieces, last first, and the short entry */
static int make_fat(const char *name, uint32_t n, uint32_t pieces, uint8_t attr, uint32_t first)
{
    static const uint8_t place[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    uint8_t *s = set + 32 * pieces, sum = 0;
    uint32_t stamp = when() ? when() : 0x00210000;

    clear(set, sizeof set);
    if (alias_make(s))
        return -1;
    for (int i = 0; i < 11; i++)
        sum = (uint8_t)((sum >> 1 | sum << 7) + s[i]);
    for (uint32_t p = pieces; p; p--) {
        uint8_t *e = set + 32 * (pieces - p);
        e[0] = (uint8_t)(p | (p == pieces ? 0x40 : 0));
        e[11] = 0x0f;
        e[13] = sum;
        for (int k = 0; k < 13; k++) {
            uint32_t i = (p - 1) * 13 + k;
            put_le(e + place[k], i < n ? (uint8_t)name[i] : i == n ? 0 : 0xffff, 2);
        }
    }
    s[11] = attr;
    put_le(s + 14, stamp, 4);
    put_le(s + 18, stamp >> 16, 2);
    put_le(s + 20, first >> 16, 2);
    put_le(s + 22, stamp, 4);
    put_le(s + 26, first, 2);
    return 0;
}

static void make_exfat(const char *name, uint32_t n, uint32_t names, uint8_t attr)
{
    uint32_t stamp = when() ? when() : 0x00210000;
    uint16_t hash = 0;

    clear(set, sizeof set);
    set[0] = 0x85;
    set[1] = (uint8_t)(1 + names);
    set[4] = attr;
    put_le(set + 8, stamp, 4);
    put_le(set + 12, stamp, 4);
    put_le(set + 16, stamp, 4);
    set[32] = 0xc0;
    set[33] = 0x01;
    set[35] = (uint8_t)n;
    for (uint32_t i = 0; i < n; i++) {
        /* over the name in capitals, two bytes a character */
        uint32_t u = fold((uint8_t)name[i]);
        hash = (uint16_t)((hash >> 1 | hash << 15) + (u & 255));
        hash = (uint16_t)((hash >> 1 | hash << 15) + (u >> 8));
    }
    put_le(set + 36, hash, 2);
    for (uint32_t i = 0; i < names; i++)
        set[64 + 32 * i] = 0xc1;
    for (uint32_t i = 0; i < n; i++)
        set[64 + 32 * (i / 15) + 2 + 2 * (i % 15)] = (uint8_t)name[i];
    put_le(set + 2, set_sum(set, 2 + names), 2);
}

/* ---- folders made longer ---- */

static int wipe(uint32_t c)
{
    uint32_t left = 1u << v.shift, lba = sector_of(c);

    clear(bulk, sizeof bulk);
    while (left) {
        uint32_t n = left < BULK ? left : BULK;
        if (put(lba, n, bulk))
            return -1;
        lba += n;
        left -= n;
    }
    return 0;
}

/* one more cluster for the folder looked at. The caller then starts again from the path */
static int grow_folder(void)
{
    struct folder f = dir;
    uint32_t tail = list[f.first + f.count - 1];
    unsigned bytes = cluster_bits();

    /* 65536 entries is as many as FAT allows a folder; the same is plenty on exFAT */
    if (((uint64_t)f.count + 1) << (v.shift + 4) > 65536 && f.count > 1)
        return fail(H6_STORE_FULL);
    /* the folder's own entry must be changeable in one write */
    if (v.exfat && !f.root && f.at % (SECTOR / 32) == SECTOR / 32 - 1)
        return fail(H6_STORE_FULL);
    if (choose(1, tail + 1))
        return -1;
    uint32_t c = batch[0];
    int contiguous = v.exfat && !f.root && f.contiguous && c == tail + 1;

    if (info_begin() || wipe(c))
        return -1;
    if (!contiguous && table_write(&c, 1, 1))
        return -1;
    if (v.exfat && bitmap_write(&c, 1, 1))
        return -1;
    if (!contiguous) {
        if (v.exfat && !f.root && f.contiguous) {
            if (table_run(f.cluster, f.count, c))
                return -1;
        } else if (table_link(tail, c)) {
            return -1;
        }
    }
    if (v.exfat && !f.root) {
        struct change ch;
        clear(&ch, sizeof ch);
        ch.contents = 1;
        ch.first = f.cluster;
        ch.length = ch.valid = (uint64_t)(f.count + 1) << bytes;
        ch.contiguous = contiguous;
        dir.first = f.parent_first;
        dir.count = f.parent_count;
        int r = update_entry(f.at, f.more, &ch);
        dir = f;
        if (r)
            return -1;
    }
    hint = c + 1;
    info_end(1);
    return 0;
}

/* ---- create, make_dir ---- */

/* 0 done, 1 the folder was made longer: go again */
static int make(const char *path, int folder)
{
    const char *name;
    uint32_t n, checked;

    if (mount() || walk_to(path, &name, &n, 0) || check_name(name, &checked))
        return -1;
    uint32_t need = entries(n);
    if (!v.exfat)
        alias_basis(name, n);
    if (find(name, n, need))
        return -1;
    if (hit.found)
        return fail(H6_STORE_EXISTS);
    if (hit.room == NONE)
        return grow_folder() ? -1 : 1;

    uint32_t c = 0;
    uint8_t attr = folder ? 0x10 : 0x20;
    if (folder) {
        if (choose(1, hint))
            return -1;
        c = batch[0];
    }
    if (v.exfat) {
        make_exfat(name, n, need - 2, attr);
        if (folder) {
            set[33] = 0x03;             /* in one piece */
            put_le(set + 40, (uint64_t)1 << cluster_bits(), 8);
            put_le(set + 52, c, 4);
            put_le(set + 56, (uint64_t)1 << cluster_bits(), 8);
            put_le(set + 2, set_sum(set, need), 2);
        }
    } else if (make_fat(name, n, need - 1, attr, c)) {
        return -1;
    }

    if (folder) {
        if (info_begin() || wipe(c))
            return -1;
        if (!v.exfat) {
            uint32_t up = dir.root ? 0 : dir.cluster, stamp = when() ? when() : 0x00210000;
            clear(edit, SECTOR);
            for (int k = 0; k < 2; k++) {
                uint8_t *e = edit + 32 * k;
                uint32_t to = k ? up : c;
                for (int i = 0; i < 11; i++)
                    e[i] = i <= k ? '.' : ' ';
                e[11] = 0x10;
                put_le(e + 14, stamp, 4);
                put_le(e + 18, stamp >> 16, 2);
                put_le(e + 22, stamp, 4);
                put_le(e + 20, to >> 16, 2);
                put_le(e + 26, to, 2);
            }
            if (put(sector_of(c), 1, edit))
                return -1;
        }
        /* exFAT: in one piece, so nothing in the table */
        if (v.exfat ? bitmap_write(&c, 1, 1) : table_write(&c, 1, 1))
            return -1;
    }
    if (add_entries(need, v.exfat))
        return -1;
    if (folder) {
        hint = c + 1;
        info_end(1);
    }
    return 0;
}

/* ---- a file's contents ---- */

/* check the chain of the file in hit: exactly the clusters its size needs, marked taken, none of them a folder's */
static int load_chain(void)
{
    uint64_t need = clusters_for(hit.length);
    uint32_t c = hit.cluster, next = 0, tail = 0;

    if (need > v.clusters)
        return damaged();
    if (!need) {
        if (c)
            return damaged();
        file.ok = 1;
        file.id = volume_id;
        file.first = file.have = file.tail = 0;
        file.surplus = 0;
        file.contiguous = hit.contiguous;
        return 0;
    }
    if (file.ok && file.id == volume_id && file.first == c && file.have == need && file.contiguous == hit.contiguous &&
        !file.surplus && !in_list(file.tail) && !in_list(c)) {
        if (!hit.contiguous && (fat_get(0, file.tail, &next) || next < chain_end()))
            return damaged();
        if (v.exfat && bit_get(file.tail) != 1)
            return damaged();
        return 0;
    }
    file.ok = 0;
    for (uint32_t i = 0; i < need; i++) {
        if (!in_volume(c) || in_list(c))
            return damaged();
        if (v.exfat) {
            int taken = bit_get(c);
            if (taken != 1)
                return taken < 0 ? -1 : damaged();
        }
        tail = c;
        if (hit.contiguous) {
            c++;
        } else {
            if (fat_get(0, c, &c))
                return -1;
            if (i + 1 < need && c >= chain_end())
                return damaged();
        }
    }
    file.surplus = !hit.contiguous && c < chain_end();
    if (file.surplus) {
        /* it runs on: that must be a chain that ends */
        for (uint32_t i = 0; c < chain_end(); i++) {
            if (!in_volume(c) || in_list(c) || i >= v.clusters)
                return damaged();
            if (fat_get(0, c, &c))
                return -1;
        }
    }
    file.ok = 1;
    file.id = volume_id;
    file.first = hit.cluster;
    file.have = (uint32_t)need;
    file.tail = tail;
    file.contiguous = hit.contiguous;
    file.at_index = 0;
    file.at_cluster = hit.cluster;
    return 0;
}

/* cluster number index (< have) of the checked file; 0 on trouble */
static uint32_t cluster_at(uint32_t index)
{
    if (file.contiguous)
        return file.first + index;
    if (index < file.at_index) {
        file.at_index = 0;
        file.at_cluster = file.first;
    }
    while (file.at_index < index) {
        uint32_t c;
        if (fat_get(0, file.at_cluster, &c))
            return 0;
        if (!in_volume(c)) {
            damaged();
            return 0;
        }
        file.at_cluster = c;
        file.at_index++;
    }
    return file.at_cluster;
}

/* bytes to be put into a file: zeros, and from data_at on the caller's */
struct span {
    uint64_t from, to, data_at, old_valid;
    const uint8_t *data;
};

static void fill(uint8_t *out, const struct span *s, uint64_t at, uint32_t n)
{
    while (n--) {
        *out++ = s->data && at >= s->data_at ? s->data[at - s->data_at] : 0;
        at++;
    }
}

/*
 * The part of the span that lies in clusters number lo to hi (not hi). chosen: those are batch[], else the file's
 */
static int put_span(const struct span *s, uint32_t lo, uint32_t hi, int chosen)
{
    static uint8_t block[SECTOR] __attribute__((aligned(64)));
    unsigned bytes = cluster_bits();
    uint32_t mask = (1u << v.shift) - 1;
    uint64_t at = s->from, end = s->to;

    if (at < (uint64_t)lo << bytes)
        at = (uint64_t)lo << bytes;
    if (end > (uint64_t)hi << bytes)
        end = (uint64_t)hi << bytes;

#define WHERE(pos, out) do { uint32_t i_ = (uint32_t)((pos) >> bytes), c_ = chosen ? batch[i_ - lo] : cluster_at(i_); \
                             if (!c_) return -1; \
                             (out) = sector_of(c_) + ((uint32_t)((pos) >> 9) & mask); } while (0)
    while (at < end) {
        uint32_t lba, off = (uint32_t)at % SECTOR;
        WHERE(at, lba);
        if (off || end - at < SECTOR) {
            uint32_t n = SECTOR - off;
            if (n > end - at)
                n = (uint32_t)(end - at);
            /* what the sector holds is kept if any of it is part of the file */
            if (at - off < s->old_valid) {
                if (disk(lba, 1, block, 0))
                    return damaged();
            } else {
                clear(block, SECTOR);
            }
            fill(block + off, s, at, n);
            if (put(lba, 1, block))
                return -1;
            at += n;
            continue;
        }
        uint32_t run = 1;
        while (run < BULK && end - at >= (uint64_t)(run + 1) * SECTOR) {
            uint32_t next;
            WHERE(at + (uint64_t)run * SECTOR, next);
            if (next != lba + run)
                break;
            run++;
        }
        fill(bulk, s, at, run * SECTOR);
        if (put(lba, run, bulk))
            return -1;
        at += (uint64_t)run * SECTOR;
    }
#undef WHERE
    return 0;
}

/*
 * Give the file in hit (its chain checked) the size `length`, `valid` bytes of it written, with the span's bytes in it
 */
static int contents(uint64_t length, uint64_t valid, const struct span *s)
{
    uint32_t have = file.have;
    uint64_t wanted = clusters_for(length);
    struct change ch;

    if (!v.exfat && length > 0xffffffffu)
        return fail(H6_STORE_FULL);
    if (wanted > v.clusters)
        return fail(H6_STORE_FULL);
    uint32_t want = (uint32_t)wanted, more = want > have ? want - have : 0;

    clear(&ch, sizeof ch);
    ch.contents = 1;
    ch.length = length;
    ch.valid = v.exfat ? valid : length;
    ch.attr_set = 0x20;
    ch.stamp = when();

    /* much to take: is it there at all? (rather than write for a long time and give it all back) */
    if (more > BATCH) {
        uint32_t free;
        if (count_free(&free))
            return -1;
        if (free < more)
            return fail(H6_STORE_FULL);
    }
    uint32_t cut = 0;
    if (want < have && !(cut = cluster_at(want)))
        return -1;

    /* ---- from here on the stick may be written ---- */

    /* a chain that runs on past the size is ended where the size ends; what was beyond is left as it is */
    if (file.surplus) {
        if (table_link(file.tail, end_mark()))
            return -1;
        file.surplus = 0;
    }

    uint32_t head = 0, last = 0, done = 0;
    int run = v.exfat && (!have || file.contiguous);    /* all of it still in one piece */
    uint32_t expect = have ? file.tail + 1 : 0, from = have ? file.tail + 1 : hint;

    if (more || want < have)
        if (info_begin())
            return -1;
    while (done < more) {
        uint32_t n = more - done < BATCH ? more - done : BATCH;
        if (choose(n, from)) {
            /* give back what has been taken; the file is as it was */
            if (why == H6_STORE_FULL && (!done || !free_chain(head, done, run)))
                info_end(0);
            return -1;
        }
        if (put_span(s, have + done, have + done + n, 1))
            return -1;
        int was_run = run;
        if (!expect)
            expect = batch[0];
        for (uint32_t i = 0; run && i < n; i++)
            if (batch[i] != expect + i)
                run = 0;
        if (!run) {
            if (was_run && done) {          /* the earlier ones have nothing in the table yet */
                if (table_run(head, done, batch[0]))
                    return -1;
            }
            if (table_write(batch, n, 1))
                return -1;
            if (!was_run && done && table_link(last, batch[0]))
                return -1;
        }
        if (v.exfat && bitmap_write(batch, n, 1))
            return -1;
        if (!done)
            head = batch[0];
        last = batch[n - 1];
        expect = last + 1;
        from = last + 1;
        done += n;
    }

    /* what goes into the clusters the file has already */
    if (put_span(s, 0, have < want ? have : want, 0))
        return -1;

    ch.first = !want ? 0 : have ? file.first : head;
    ch.contiguous = more ? run : file.contiguous && want;

    if (more && have && !run) {
        if (v.exfat && file.contiguous) {
            if (table_run(file.first, have, head))
                return -1;
        } else if (table_link(file.tail, head)) {
            return -1;
        }
    }
    if (update_entry(hit.at, hit.count, &ch))
        return -1;

    if (want < have) {
        int was_contiguous = file.contiguous;
        file.ok = 0;
        if (want && !was_contiguous) {
            uint32_t end = cluster_at(want - 1);
            if (!end || table_link(end, end_mark()))
                return -1;
        }
        if (free_chain(cut, have - want, was_contiguous))
            return -1;
        info_end(-(int64_t)(have - want));
    } else {
        if (more) {
            /* the chain as it is now, for the next write */
            if (!have) {
                file.at_index = 0;
                file.at_cluster = head;
            }
            file.first = ch.first;
            file.have = want;
            file.tail = last;
            file.contiguous = ch.contiguous;
            hint = last + 1;
            info_end(more);
        }
    }
    return 0;
}

/* the file at path, to have its contents changed: into hit, its chain checked */
static int open_file(const char *path)
{
    const char *name;
    uint32_t n;

    if (open_entry(path, &name, &n))
        return -1;
    if (hit.attr & 0x10)
        return fail(H6_STORE_BUSY);
    return load_chain();
}

static int write_bytes(const char *path, uint32_t offset, const uint8_t *data, uint32_t count)
{
    if (!count || count > WRITE_MOST || !data)
        return fail(H6_STORE_BUSY);
    if (open_file(path))
        return -1;
    if (offset > hit.length)
        return fail(H6_STORE_BUSY);

    uint64_t end = (uint64_t)offset + count;
    struct span s;
    s.data = data;
    s.data_at = offset;
    s.old_valid = hit.valid;
    s.from = offset < hit.valid ? offset : hit.valid;
    s.to = end;
    return contents(end > hit.length ? end : hit.length, end > hit.valid ? end : hit.valid, &s);
}

static int resize_to(const char *path, uint32_t size)
{
    if (open_file(path))
        return -1;

    struct span s;
    s.data = 0;
    s.data_at = 0;
    s.old_valid = hit.valid;
    s.from = s.to = 0;
    /* FAT has no note of how much is written, so the new bytes are written as zeros; exFAT has, and they need not be */
    if (!v.exfat && size > hit.length) {
        s.from = hit.length;
        s.to = size;
    }
    return contents(size, hit.valid < size ? hit.valid : size, &s);
}

/* ---- remove ---- */

/* the found entry and those that go with it, struck, into set[] */
static int strike_prepare(uint32_t *at, uint32_t *count)
{
    *count = hit.count + 1;
    if (v.exfat) {
        *at = hit.at;
        if (read_set(*at, slots()) != (int)hit.count)
            return damaged();
        for (uint32_t i = 0; i < *count; i++)
            set[32 * i] &= 0x7f;
    } else {
        *at = hit.at - hit.count;
        if (*count > SET_MOST)
            return damaged();
        for (uint32_t i = 0; i < *count; i++) {
            const uint8_t *e = slot(*at + i);
            if (!e)
                return -1;
            copy(set + 32 * i, e, 32);
            set[32 * i] = 0xe5;
        }
    }
    return 0;
}

/* 1 if the folder looked at holds nothing, 0 if it does, -1 on trouble */
static int empty(void)
{
    uint32_t total = slots();

    for (uint32_t k = 0; k < total; k++) {
        const uint8_t *e = slot(k);
        if (!e)
            return -1;
        if (!e[0])
            return 1;
        if (v.exfat) {
            if (e[0] & 0x80)
                return 0;
        } else if (e[0] != 0xe5 && (e[11] & 0x3f) != 0x0f && !(e[0] == '.' && (e[11] & 0x10) && k < 2)) {
            return 0;
        }
    }
    return 1;
}

static int remove_at(const char *path)
{
    const char *name;
    uint32_t n, at, count, clusters = 0, first = 0;
    int contiguous = 0;

    if (open_entry(path, &name, &n))
        return -1;
    if (hit.attr & 0x10) {
        struct folder parent = dir;
        if (open_folder(name, n))
            return -1;
        int r = empty();
        if (r <= 0)
            return r ? -1 : fail(H6_STORE_NOT_EMPTY);
        clusters = dir.count;
        first = dir.cluster;
        contiguous = v.exfat && dir.contiguous;
        /* a folder whose clusters are one of those on the way to it */
        for (uint32_t i = dir.first; i < dir.first + dir.count; i++)
            for (uint32_t k = 0; k < dir.first; k++)
                if (list[i] == list[k])
                    return damaged();
        dir = parent;
        if (find(name, n, 0) || !hit.found)
            return damaged();
    } else {
        file.ok = 0;
        if (load_chain())
            return -1;
        clusters = file.have;
        first = file.first;
        contiguous = file.contiguous;
    }
    file.ok = 0;
    if (strike_prepare(&at, &count))
        return -1;

    /* ---- from here on the stick is written ---- */

    if (info_begin())
        return -1;
    /* the entry that makes it a file first: on FAT32 the last, on exFAT the first */
    if (write_entries(at, count, !v.exfat))
        return -1;
    if (clusters && free_chain(first, clusters, contiguous))
        return -1;
    info_end(-(int64_t)clusters);
    return 0;
}

/* ---- rename ---- */

static int rename_in_place(uint32_t old_at, uint32_t old_n, uint32_t need, uint32_t end)
{
    const uint32_t per = SECTOR / 32;
    uint32_t base = old_at - old_at % per, lba = slot_sector(base), run = 0, at = NONE;

    if ((old_at + old_n - 1) / per != old_at / per)
        return 0;
    if (take(lba, 1))
        return -1;
    uint8_t *s = edit + SECTOR;
    for (uint32_t i = 0; i < old_n; i++) {
        uint8_t *e = s + 32 * (old_at % per + i);
        *e = v.exfat ? *e & 0x7f : 0xe5;
    }
    for (uint32_t i = 0; i < per; i++) {
        uint8_t first = s[32 * i];
        run = (v.exfat ? !(first & 0x80) : first == 0xe5 || !first) ? run + 1 : 0;
        if (run >= need) {
            uint32_t p = i + 1 - need;
            if (at == NONE || p <= old_at % per)
                at = p;
        }
    }
    if (at == NONE)
        return 0;
    if (base + at + need > end) {
        for (uint32_t k = base + at + need; k <= base + per && k < slots(); k++) {
            if (k < end)
                continue;
            const uint8_t *e = k < base + per ? s + 32 * (k - base) : slot(k);
            if (!e)
                return -1;
            if (e[0])
                return damaged();
        }
        for (uint32_t k = end > base ? end : base; k < base + at; k++)
            s[32 * (k - base)] = v.exfat ? 0x05 : 0xe5;
    }
    copy(s + 32 * at, renamed, 32 * need);
    return put(lba, 1, s) ? -1 : 1;
}

/* 0 done, 1 the folder was made longer: go again */
static int move(const char *from, const char *to)
{
    const char *name, *new_name;
    uint32_t n, m, checked;

    file.ok = 0;
    if (open_entry(from, &name, &n))
        return -1;

    /* what is moved */
    int folder = (hit.attr & 0x10) != 0;
    if (folder) {
        if (!in_volume(hit.cluster) || in_list(hit.cluster))
            return damaged();
    } else if (load_chain()) {
        return -1;
    }
    file.ok = 0;
    struct folder source = dir;
    uint32_t found = hit.at, cluster = hit.cluster;
    uint32_t old_at = v.exfat ? hit.at : hit.at - hit.count, old_n = hit.count + 1, extra = 0;
    if (old_n > SET_MOST)
        return damaged();
    if (v.exfat) {
        if (read_set(old_at, slots()) != (int)hit.count)
            return damaged();
        extra = old_n - 2 - (set[35] + 14) / 15;    /* entries after the name's: kept as they are */
        copy(was, set, 32 * old_n);
    } else {
        for (uint32_t i = 0; i < old_n; i++) {
            const uint8_t *e = slot(old_at + i);
            if (!e)
                return -1;
            copy(was + 32 * i, e, 32);
        }
    }

    /* where to */
    use_root(root_count);
    if (walk_to(to, &new_name, &m, folder ? cluster : 0) || check_name(new_name, &checked))
        return -1;
    uint32_t need = entries(m) + extra;
    if (need > SET_MOST)
        return fail(H6_STORE_BUSY);
    if (!v.exfat)
        alias_basis(new_name, m);
    if (find(new_name, m, need))
        return -1;
    int together = dir.cluster == source.cluster;
    if (hit.found && !(together && hit.at == found))
        return fail(H6_STORE_EXISTS);

    /* the new entries: the new name, everything else as it was */
    if (v.exfat) {
        make_exfat(new_name, m, (m + 14) / 15, 0);
        copy(set + 4, was + 4, 28);
        set[33] = was[33];
        copy(set + 40, was + 40, 24);
        copy(set + 32 * (need - extra), was + 32 * (old_n - extra), 32 * extra);
        set[1] = (uint8_t)(need - 1);
        put_le(set + 2, set_sum(set, need), 2);
    } else {
        if (make_fat(new_name, m, need - 1, 0, 0))
            return -1;
        uint8_t *e = set + 32 * (need - 1);
        copy(e + 11, was + 32 * (old_n - 1) + 11, 21);
        e[12] = 0;                  /* the small-letter marks of the old short name */
    }
    copy(renamed, set, 32 * need);

    if (together) {
        int done = rename_in_place(old_at, old_n, need, hit.end);
        if (done)
            return done < 0 ? -1 : 0;
    }
    if (hit.room == NONE)
        return grow_folder() ? -1 : 1;

    /* the folder's ".." names its parent: check it before anything is written */
    uint32_t up = dir.root ? 0 : dir.cluster;
    int dotdot = folder && !v.exfat && !together;
    if (dotdot) {
        const uint8_t *e = peek(sector_of(cluster), 1);
        if (!e)
            return -1;
        if (!same(e + 32, "..         ") || !(e[32 + 11] & 0x10))
            return damaged();
    }

    /*
     * The old entries go, then the new ones are written. Between the two it has no name (never two, which could destroy
     * it later), and the volume is marked for a PC to see
     */
    struct folder target = dir;
    copy(set, was, 32 * old_n);
    for (uint32_t i = 0; i < old_n; i++)
        set[32 * i] = v.exfat ? set[32 * i] & 0x7f : 0xe5;
    if (dirty(1))
        return -1;
    dir = source;
    if (write_entries(old_at, old_n, !v.exfat))
        return -1;
    dir = target;
    /* while it has no name, so that there is never a named folder with a wrong ".." */
    if (dotdot) {
        if (take(sector_of(cluster), 0))
            return -1;
        put_le(edit + 32 + 20, up >> 16, 2);
        put_le(edit + 32 + 26, up, 2);
        if (put(sector_of(cluster), 1, edit))
            return -1;
    }
    copy(set, renamed, 32 * need);
    if (add_entries(need, v.exfat))
        return -1;
    return dirty(0);
}

/* ---- attributes, dates, space ---- */

static int stamp_entry(const char *path, uint8_t attr_set, uint8_t attr_clear, uint32_t stamp)
{
    const char *name;
    uint32_t n;
    struct change ch;

    if (open_entry(path, &name, &n))
        return -1;
    clear(&ch, sizeof ch);
    ch.attr_set = attr_set;
    ch.attr_clear = attr_clear;
    ch.stamp = stamp;
    return update_entry(hit.at, hit.count, &ch);
}

static int measure(void)
{
    if (find_volume() != 1 || open_root())
        return damaged();
    uint32_t free = NONE;
    if (fsinfo_read() && le(edit + 488, 4) <= v.clusters)
        free = le(edit + 488, 4);
    others();
    if (free == NONE)
        free = due;
    if (free == NONE && count_free(&free))
        return -1;
    room_left.known = 1;
    room_left.free = free;
    room_left.clusters = v.clusters;
    room_left.shift = v.shift;
    return 0;
}

/* ---- the calls ---- */

static void begin(void)
{
    window_count = 0;
    mirror_lba = NONE;
    table.count = 0;
    why = 0;
}

static int end(int r)
{
    if (r >= 0)
        return 0;
    /* whatever was remembered may be wrong now */
    if (why != H6_STORE_EXISTS && why != H6_STORE_NOT_FOUND && why != H6_STORE_BAD_NAME && why != H6_STORE_NOT_EMPTY)
        file.ok = room_left.known = 0;
    return why ? why : H6_STORE_FAILED;
}

#define CHANGING()  do { if (held) return H6_STORE_BUSY; if (!disk) return H6_STORE_FAILED; begin(); } while (0)

/* a folder may be made longer a cluster at a time; 16 entries go in the smallest, a name takes 21 at most */
static int make_all(const char *path, int folder)
{
    int r = 1;

    CHANGING();
    file.ok = 0;
    for (int i = 0; r == 1 && i < 4; i++) {
        begin();
        r = make(path, folder);
    }
    return end(r == 1 ? -1 : r);
}

static int s_create(const char *path)
{
    return make_all(path, 0);
}

static int s_make_dir(const char *path)
{
    return make_all(path, 1);
}

static int s_write(const char *path, uint32_t offset, const void *data, uint32_t count)
{
    CHANGING();
    return end(write_bytes(path, offset, data, count));
}

static int s_resize(const char *path, uint32_t size)
{
    CHANGING();
    return end(resize_to(path, size));
}

static int s_remove(const char *path)
{
    CHANGING();
    return end(remove_at(path));
}

static int s_rename(const char *from, const char *to)
{
    int r = 1;

    CHANGING();
    for (int i = 0; r == 1 && i < 4; i++) {
        begin();
        r = move(from, to);
    }
    return end(r == 1 ? -1 : r);
}

static int s_set_attributes(const char *path, uint8_t attr)
{
    CHANGING();
    attr &= H6_ATTR_READ_ONLY | H6_ATTR_ARCHIVE;
    return end(stamp_entry(path, attr, (uint8_t)((H6_ATTR_READ_ONLY | H6_ATTR_ARCHIVE) & ~attr), 0));
}

static int s_set_date(const char *path, uint32_t stamp)
{
    CHANGING();
    return end(stamp_entry(path, 0, 0, stamp));
}

static int s_space(uint64_t *size, uint64_t *free)
{
    if (!disk)
        return H6_STORE_FAILED;
    if (!room_left.known) {
        begin();
        if (measure())
            return H6_STORE_FAILED;
    }
    unsigned bytes = room_left.shift + 9;
    *size = (uint64_t)room_left.clusters << bytes;
    *free = (uint64_t)room_left.free << bytes;
    return 0;
}

/* write back the count that is due, if the stick is still as it was left */
static void settle(void)
{
    others();
    if (due == NONE || !disk || held)
        return;
    begin();
    if (!mount() && due != NONE && fsinfo_read() && le(edit + 488, 4) == NONE)
        (void)fsinfo_write(due, hint);
    due = NONE;
}

static int s_flush(void)
{
    settle();
    /* many sticks refuse the command and have nothing to store: that is no error to report to the Amiga */
    if (flusher)
        (void)flusher();
    return 0;
}

const h6_store_t *h6_store(h6_store_raw_t raw, int (*flush)(void), uint32_t (*clock)(void))
{
    static const h6_store_t calls = {
        s_create, s_write, s_resize, s_make_dir, s_remove, s_rename, s_set_attributes, s_set_date, s_space, s_flush
    };
    disk = raw;
    flusher = flush;
    clock_now = clock;
    held = 0;
    writes_now = 0;
    h6_store_changed();
    return &calls;
}

void h6_store_changed(void)
{
    file.ok = 0;
    room_left.known = 0;
    volume_id = 0;
    hint = 0;
    due = NONE;
}

void h6_store_writes(uint32_t (*count)(void))
{
    writes_now = count;
    writes_seen = count ? count() : 0;
    due = NONE;
}

void h6_store_hold(int hold)
{
    if (held && !hold)
        h6_store_changed();             /* what was held for has written the stick */
    if (hold && !held)
        settle();                       /* before the other writer starts */
    held = hold;
}
