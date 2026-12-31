/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Save, delete, rename, copy and create files on a USB stick: FAT32 and exFAT, on a whole stick or in an MBR or GPT partition (the
 * volume is chosen as share_h6.c chooses it). The stick holds the owner's own data, so everything is read and checked
 * before the first write, and anything that looks wrong stops it with nothing written. Nothing here touches the H6, so
 * the file also builds on a PC (writetest/).
 *
 * A replaced file is never written over. The order is:
 *   1. (FAT32) the count of free clusters in FSInfo is marked unknown
 *   2. the new contents go into clusters that are free
 *   3. those clusters are marked taken (the FAT, every copy; on exFAT also the allocation bitmap)
 *   4. the folder is changed to point at them: the moment the new file takes the old one's place
 *   5. the old clusters are marked free, then (FAT32) the count is put back
 *
 * A deleted file is first struck from its folder, then its clusters are marked free (and the count as above). A cut
 * leaves the file there and whole, or gone, with at worst lost clusters, a few unused long name entries (FAT32) or
 * unused entries of its set (exFAT, only when the set lies in two sectors).
 *
 * A renamed file's new entries take the old ones' place in one sector write: either name, never both. If that sector
 * has not the room, the old entries are struck and then the new ones written elsewhere, with the volume marked dirty
 * between the two: a cut there leaves the file without a name, its clusters lost but intact for a PC to recover
 * (chkdsk puts them in FOUND.000).
 *
 * A file that is created or copied takes free clusters a megabyte at a time, and gets its name when all is written. A
 * cut before that leaves lost clusters only. Copying reads the source and leaves it alone.
 *
 * WHAT A POWER CUT CAN LEAVE (with a stick that writes whole sectors, in the order they were sent; there is no way here
 * to ask it to flush): the file is either as it was (or not there, if it was new) or complete and new, and no other file
 * is touched. Around that there can be
 *   - lost clusters (taken, but in no file): a check on a PC (chkdsk, fsck) gives them back
 *   - FAT32: the two tables differing in those entries, the free count unknown, or a few unused long name entries
 *   - exFAT: the volume is not marked dirty for any of this
 * with one exception. exFAT keeps a checksum across a file's entries, and if the first two of them lie in different
 * sectors (never so for a file made here unless the folder had no other room; 1 file in 16 of those made elsewhere),
 * replacing it takes two sectors. A cut between the two leaves that one file damaged until a PC has repaired it; for
 * that short time the volume is marked dirty, so the PC knows to look and nothing more is written from here.
 *
 * Not done: folders are never made or made longer; a file in more than OLD_MOST clusters is not replaced by h6_write_file; exFAT with
 * two tables (TexFAT) and sectors other than 512 bytes are refused. A volume whose files share clusters, or whose
 * free marks are wrong for other files, cannot be told apart from a sound one without reading all of it, and is not.
 */

#include <stdint.h>

#include "write_h6.h"
#include "drive_h6.h"
#include "stick_h6.h"

#define SECTOR      512
#define WINDOW      32          /* sectors read at a time */
#define LIST_MOST   8192        /* clusters of the folders on the way, the bitmap and the up-case table */
#define OLD_MOST    256         /* clusters of a file h6_write_file replaces */
#define NEW_MOST    (H6_WRITE_MOST / SECTOR)
#define DIR_MOST    (1u << 18)  /* 32-byte entries we follow in one folder: 8 MB */
#define SET_MOST    21          /* entries of one file */
#define ALIASES     4096        /* numbers tried in a short name, NAME~1234 */
#define NONE        0xffffffffu

#define BULK        128         /* sectors in one large transfer: 64 KB, as much as the stick takes at once */
#define TABLE       32          /* sectors of a table or bitmap changed at a time */
#define STEP        2048        /* sectors of a file written in one step: 1 MB */
#define BATCH       (STEP + 1)  /* clusters handled at a time */
#define PATH_MOST   256

static write_raw_t disk;
static const char *why;
static uint32_t now;

struct volume {
    int exfat;
    uint32_t base, length;      /* the volume, in sectors of the stick */
    uint32_t fat, fat_size, copies; /* the first table that is written, one table's size, how many are written */
    uint32_t heap, clusters, root;
    uint32_t fsinfo;            /* FAT32: its sector, or 0 */
    unsigned shift;             /* a cluster is 1 << shift sectors */
};
static struct volume v;

static uint8_t window[WINDOW * SECTOR] __attribute__((aligned(64)));
static uint32_t window_first, window_count;
static uint8_t edit[2 * SECTOR] __attribute__((aligned(64)));

static uint32_t list[LIST_MOST], listed;    /* clusters that are in use and must stay as they are */
static uint32_t dir_first, dir_count;       /* the folder looked at now: a piece of list */
static uint32_t bit_first, bit_count;       /* exFAT: the bitmap: likewise */
static struct {                 /* the clusters of a file to be taken away: checked, then freed */
    uint32_t first, count;
    int contiguous;
} old;
static uint32_t fresh[NEW_MOST], fresh_count;
static uint32_t batch[BATCH], sources[BATCH];
static uint8_t bulk[BULK * SECTOR] __attribute__((aligned(64)));
static struct {                 /* the piece of a table in bulk[], and which of its sectors have changed */
    uint32_t first, count;
    uint8_t changed[TABLE];
} table;

static uint8_t set[SET_MOST * 32], renamed[SET_MOST * 32];
static uint16_t longname[20 * 13];

static struct {                 /* what find() found */
    int found;
    uint32_t at, count;         /* FAT: the short entry and the long name's before it; exFAT: the file entry and how
                                   many follow it */
    uint32_t room;              /* where `need` free entries begin, or NONE */
    uint32_t end;               /* the first entry never used */
    uint32_t cluster;
    uint64_t length, valid;
    int contiguous;
    int alias;                  /* FAT: found only by the short name of a file that has a long one */
    uint8_t attr;
} hit;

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

/* the first reason is the one that is told */
static int fail(const char *reason)
{
    if (!why)
        why = reason;
    return -1;
}

static int damaged(void)
{
    return fail("the stick needs checking on a PC");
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
            fail("the stick could not be read");
            return 0;
        }
    }
    window_first = lba;
    window_count = run;
    return window;
}

/* a sector into edit[], to be changed and written back */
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
    if (lba < v.base || lba - v.base >= v.length || count > v.length - (lba - v.base))
        return damaged();
    if (disk(lba, count, data, 1))
        return fail("the stick could not be written");
    return 0;
}

/* ---- the volume ---- */

/* is this the start of a file system we read? The same tests as share_h6.c, so that it is the same volume */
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

/* a volume found in a partition of this many sectors: 1, or -1 if it claims more than that */
static int within(uint64_t sectors)
{
    return v.length <= sectors ? 1 : damaged();
}

static int gpt(void)
{
    static uint8_t table[SECTOR];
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
            copy(table, b, SECTOR);
        }
        const uint8_t *e = table + size * (i % per);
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
    static uint8_t table[64];

    if (volume(0))
        return 1;
    const uint8_t *b = peek(0, 1);
    if (!b || le(b + 510, 2) != 0xaa55)
        return 0;
    copy(table, b + 446, 64);
    for (int i = 0; i < 4; i++) {
        const uint8_t *p = table + 16 * i;
        if (p[4] == 0xee)
            return gpt();
        if (p[4] && le(p + 8, 4) && volume(le(p + 8, 4)))
            return within(le(p + 12, 4));
    }
    return 0;
}

/* what share_h6.c need not care about, but a writer must */
static int safe_to_write(void)
{
    const uint8_t *b = peek(v.base, 1);

    if (!b)
        return -1;
    if (!v.exfat) {
        if (le(b + 17, 2) || le(b + 19, 2) || le(b + 22, 2) || le(b + 42, 2))
            return damaged();
        if (b[65] & 3)
            return fail("the stick was not ejected: check it on a PC");
        for (uint32_t k = 0; k < v.copies; k++) {
            b = peek(v.fat + k * v.fat_size, 1);
            if (!b)
                return -1;
            /* the two top bits of entry 1: clear when not shut down cleanly, or after a disk error */
            if ((le(b + 4, 4) & 0x0c000000) != 0x0c000000)
                return fail("the stick was not ejected: check it on a PC");
        }
        return 0;
    }

    if (b[110] != 1)
        return fail("exFAT with two tables is not written");
    if (b[105] != 1)
        return fail("unknown exFAT version");
    if (b[106] & 6)
        return fail("the stick was not ejected: check it on a PC");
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

/* the entry of cluster c in table number k */
static int fat_get(uint32_t k, uint32_t c, uint32_t *value)
{
    uint32_t s = c / (SECTOR / 4);
    const uint8_t *b = peek(v.fat + k * v.fat_size + s, v.fat_size - s);
    if (!b)
        return -1;
    *value = le(b + 4 * (c % (SECTOR / 4)), 4);
    if (!v.exfat)
        *value &= 0x0fffffff;
    return 0;
}

static uint32_t chain_end(void)
{
    return v.exfat ? 0xfffffff8 : 0x0ffffff8;
}

/* the sector of the exFAT bitmap that has the bit of cluster c */
static uint32_t bit_sector(uint32_t c)
{
    uint32_t s = (c - 2) / (SECTOR * 8);
    return sector_of(list[bit_first + (s >> v.shift)]) + (s & ((1u << v.shift) - 1));
}

/* exFAT: 1 if the bitmap says cluster c is taken, 0 if free, -1 on trouble */
static int bit_get(uint32_t c)
{
    uint32_t s = (c - 2) / (SECTOR * 8);
    const uint8_t *b = peek(bit_sector(c), (1u << v.shift) - (s & ((1u << v.shift) - 1)));
    if (!b)
        return -1;
    return b[(c - 2) / 8 % SECTOR] >> ((c - 2) % 8) & 1;
}

static int in_list(uint32_t c, const uint32_t *of, uint32_t n)
{
    while (n--)
        if (*of++ == c)
            return 1;
    return 0;
}

/* add a folder's (or a system file's) clusters to list; in one piece: count of them, else count 0: by the table */
static int gather(uint32_t first, uint32_t count)
{
    uint32_t c = first;

    for (uint32_t i = 0;; i++) {
        if (!in_volume(c))
            return damaged();
        if (listed == LIST_MOST)        /* a circle ends up here too */
            return fail("a folder is too large");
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
 * The clusters of the file found: exactly as many as its size needs, each one marked taken, none of them a folder's.
 * A chain that ends where it should has no circle in it. Into old, to be freed later
 */
static int check_chain(void)
{
    unsigned bytes = v.shift + 9;
    uint64_t need = (hit.length >> bytes) + ((hit.length & (((uint64_t)1 << bytes) - 1)) != 0);
    uint32_t c = hit.cluster;

    old.count = 0;
    if (need > v.clusters)
        return damaged();
    if (!need)
        return c ? damaged() : 0;
    for (uint32_t i = 0; i < need; i++) {
        if (!in_volume(c) || in_list(c, list, listed))
            return damaged();
        if (v.exfat) {
            int taken = bit_get(c);
            if (taken != 1)
                return taken < 0 ? -1 : damaged();
        }
        if (hit.contiguous) {
            c++;
        } else {
            if (fat_get(0, c, &c))
                return -1;
            if (i + 1 == need ? c < chain_end() : c >= chain_end())
                return damaged();
        }
    }
    old.first = hit.cluster;
    old.count = (uint32_t)need;
    old.contiguous = hit.contiguous;
    return 0;
}

/* choose n free clusters into fresh[]; nothing is marked yet */
static int choose(uint32_t n, uint32_t from)
{
    if (!in_volume(from))
        from = 2;
    fresh_count = 0;
    for (uint32_t i = 0, c = from; fresh_count < n && i < v.clusters; i++, c = c - 2 + 1 < v.clusters ? c + 1 : 2) {
        if (v.exfat) {
            int taken = bit_get(c);
            if (taken < 0)
                return -1;
            if (taken)
                continue;
        } else {
            uint32_t k, value = 0;
            for (k = 0; k < v.copies && !value; k++)
                if (fat_get(k, c, &value))
                    return -1;
            if (value)
                continue;
        }
        /* free, yet in use: the marks are not to be trusted */
        if (in_list(c, list, listed))
            return damaged();
        fresh[fresh_count++] = c;
    }
    return fresh_count == n ? 0 : fail("the stick is full");
}

/* write back what has changed of the piece in bulk[] */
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

/* sector lba of a table or bitmap, to be changed; left: how many of it there are from there on. 0 on trouble */
static uint8_t *table_sector(uint32_t lba, uint32_t left)
{
    if (lba - table.first >= table.count) {
        if (table_flush())
            return 0;
        uint32_t n = left < TABLE ? left : TABLE;
        if (disk(lba, n, bulk, 0)) {
            fail("the stick could not be read");
            return 0;
        }
        table.first = lba;
        table.count = n;
        clear(table.changed, sizeof table.changed);
    }
    table.changed[lba - table.first] = 1;
    return bulk + (lba - table.first) * SECTOR;
}

/* the entry of cluster c in table number k becomes value */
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

/* in every table that is written, chain these clusters together, or free them */
static int table_write(const uint32_t *c, uint32_t n, int chain)
{
    table.count = 0;
    for (uint32_t k = 0; k < v.copies; k++) {
        for (uint32_t i = 0; i < n; i++)
            if (table_set(k, c[i], !chain ? 0 : i + 1 < n ? c[i + 1] : v.exfat ? 0xffffffff : 0x0fffffff))
                return -1;
        if (table_flush())
            return -1;
    }
    return 0;
}

/* in every table that is written, cluster from is followed by to */
static int table_link(uint32_t from, uint32_t to)
{
    table.count = 0;
    for (uint32_t k = 0; k < v.copies; k++)
        if (table_set(k, from, to) || table_flush())
            return -1;
    return 0;
}

/* exFAT: mark these clusters taken, or free */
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

/* ---- folders ---- */

static uint32_t slots(void)
{
    uint64_t n = (uint64_t)dir_count << (v.shift + 4);
    return n > DIR_MOST ? DIR_MOST : (uint32_t)n;
}

/* where entry k of the folder is */
static uint32_t slot_sector(uint32_t k)
{
    uint32_t in = k & ((16u << v.shift) - 1);
    return sector_of(list[dir_first + (k >> (v.shift + 4))]) + in / (SECTOR / 32);
}

static const uint8_t *slot(uint32_t k)
{
    uint32_t in = k & ((16u << v.shift) - 1);
    const uint8_t *b = peek(slot_sector(k), (1u << v.shift) - in / (SECTOR / 32));
    return b ? b + 32 * (k % (SECTOR / 32)) : 0;
}

static uint32_t fold(uint32_t c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static uint8_t upper(uint8_t c)
{
    return c >= 'a' && c <= 'z' ? c - 32 : c;
}

/* does a name in UTF-16 units spell these n ASCII characters, ignoring case? */
static int spells(const uint16_t *units, uint32_t length, const char *name, uint32_t n)
{
    if (length != n)
        return 0;
    for (uint32_t i = 0; i < n; i++)
        if (fold(units[i]) != fold((uint8_t)name[i]))
            return 0;
    return 1;
}

/* a short entry's name against the one wanted */
static int short_spells(const uint8_t *e, const char *name, uint32_t n)
{
    uint16_t u[12];
    uint32_t m = 0, base = 8, ext = 3;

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

/* an existing short name, 11 bytes: if it is one of those our new file could be given, note its number */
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

/* a long name that is also a possible short name counts against the number too */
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

/* the end of the folder has been reached at entry end: the rest is free */
static int free_rest(uint32_t end)
{
    uint32_t total = slots();

    /* no end among the entries we are prepared to read, and more of them after */
    if (end == total && (uint64_t)dir_count << (v.shift + 4) > total)
        return fail("a folder is too large");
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
        hit.length = hit.valid = size[i];
        hit.contiguous = 0;
        hit.alias = !by_long && pieces[1];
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

/* exFAT: every cluster listed from `from` on must be marked taken */
static int all_taken(uint32_t from)
{
    for (uint32_t i = from; i < listed; i++) {
        int taken = bit_get(list[i]);
        if (taken != 1)
            return taken < 0 ? -1 : damaged();
    }
    return 0;
}

/* the root folder, and on exFAT the bitmap and the up-case table, which are named there */
static int open_root(void)
{
    listed = 0;
    if (gather(v.root, 0))
        return -1;
    dir_first = 0;
    dir_count = listed;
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
    unsigned bytes = v.shift + 9;
    if (!bitmap || bitmap_length < (v.clusters + 7) / 8 || bitmap_length > 0x2000000 || !up || !up_length ||
        up_length > 0x20000)
        return damaged();
    bit_first = listed;
    if (gather(bitmap, 0))
        return -1;
    bit_count = listed - bit_first;
    if ((uint64_t)bit_count << bytes < (v.clusters + 7) / 8 || gather(up, 0))
        return damaged();
    return all_taken(0);
}

/* the folders walked through so far, and the one that is not there: the reason names it */
static char no_folder[96];
static uint32_t no_folder_n;

static void walked(const char *name, uint32_t n)
{
    if (!name) {
        static const char start[] = "there is no such folder: ";
        for (no_folder_n = 0; start[no_folder_n]; no_folder_n++)
            no_folder[no_folder_n] = start[no_folder_n];
    } else {
        if (no_folder_n < sizeof no_folder - 1)
            no_folder[no_folder_n++] = '/';
        for (uint32_t i = 0; i < n && no_folder_n < sizeof no_folder - 1; i++)
            no_folder[no_folder_n++] = name[i];
    }
    no_folder[no_folder_n] = 0;
}

/* into the folder of that name */
static int open_folder(const char *name, uint32_t n)
{
    walked(name, n);
    if (name[0] == '.' && (n == 1 || (n == 2 && name[1] == '.')))
        return fail(no_folder);
    if (find(name, n, 0))
        return -1;
    if (!hit.found || !(hit.attr & 0x10))
        return fail(no_folder);
    uint32_t count = 0, from = listed;
    if (v.exfat) {
        unsigned bytes = v.shift + 9;
        if (!hit.length || hit.length > 0x10000000 || (hit.length & ((1u << bytes) - 1)))
            return damaged();
        count = (uint32_t)(hit.length >> bytes);
    }
    if (gather(hit.cluster, v.exfat && hit.contiguous ? count : 0))
        return -1;
    dir_first = from;
    dir_count = listed - from;
    if (v.exfat)
        return dir_count == count ? all_taken(from) : damaged();
    return 0;
}

/* write `count` entries from set[] at entry `at` of the folder, a sector at a time; backwards: the first one last */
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

/*
 * Put `count` new entries from set[] into the free ones at hit.room. An entry of zero ends a folder, so where the new
 * ones go beyond that end, those left in front of them are first marked as deleted. That alone changes nothing that
 * can be seen. backwards (exFAT): that goes for the new set's own first sector too, which is written last
 */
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

/* ---- names ---- */

static int good_character(char c)
{
    static const char bad[] = "\"*/:<>?\\|";
    if (c < 32 || c > 126)
        return 0;
    for (const char *p = bad; *p; p++)
        if (c == *p)
            return 0;
    return 1;
}

/* CON, NUL, COM1 and the like, with or without an extension: Windows cannot open them */
static int device_name(const char *name, uint32_t n)
{
    static const char *const devices[] = { "CON", "PRN", "AUX", "NUL", "COM#", "LPT#" };
    uint32_t base = 0;

    while (base < n && name[base] != '.')
        base++;
    while (base && name[base - 1] == ' ')
        base--;
    for (int i = 0; i < 6; i++) {
        const char *d = devices[i];
        uint32_t k = 0;
        while (d[k] && k < base &&
               (d[k] == '#' ? name[k] >= '1' && name[k] <= '9' : upper((uint8_t)name[k]) == (uint8_t)d[k]))
            k++;
        if (!d[k] && k == base)
            return 1;
    }
    return 0;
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
            if (c == '+' || c == ',' || c == ';' || c == '=' || c == '[' || c == ']')
                c = '_';
            (pass ? alias.ext : alias.base)[m++] = (char)c;
        }
        if (!pass)
            alias.length = m;
    }
    if (!alias.length)
        alias.base[alias.length++] = '_';
}

/* NAME~1 with the lowest number not yet seen, as 11 bytes */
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
    return fail("too many files with such a name");
}

/* ---- the new entries ---- */

static void fat_dates(uint8_t *e, int created)
{
    uint32_t when = now ? now : 0x00210000;

    if (created) {
        put_le(e + 14, when, 4);
    }
    put_le(e + 18, when >> 16, 2);
    put_le(e + 22, when, 4);
}

/* the long name's pieces, last first, and the short entry */
static int make_fat(const char *name, uint32_t n, uint32_t pieces, uint32_t first, uint32_t size)
{
    static const uint8_t place[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    uint8_t *s = set + 32 * pieces, sum = 0;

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
    s[11] = 0x20;
    put_le(s + 20, first >> 16, 2);
    put_le(s + 26, first, 2);
    put_le(s + 28, size, 4);
    fat_dates(s, 1);
    return 0;
}

static void exfat_stream(uint32_t first, uint32_t size)
{
    set[33] = 0x01;                     /* clusters may be given; they are chained in the table */
    put_le(set + 40, size, 8);
    put_le(set + 52, first, 4);
    put_le(set + 56, size, 8);
}

static void make_exfat(const char *name, uint32_t n, uint32_t names, uint32_t first, uint32_t size)
{
    uint32_t when = now ? now : 0x00210000;
    uint16_t hash = 0;

    clear(set, sizeof set);
    set[0] = 0x85;
    set[1] = (uint8_t)(1 + names);
    set[4] = 0x20;
    put_le(set + 8, when, 4);
    put_le(set + 12, when, 4);
    put_le(set + 16, when, 4);
    set[32] = 0xc0;
    set[35] = (uint8_t)n;
    for (uint32_t i = 0; i < n; i++) {
        /* over the name in capitals, two bytes a character */
        hash = (uint16_t)((hash >> 1 | hash << 15) + upper((uint8_t)name[i]));
        hash = (uint16_t)(hash >> 1 | hash << 15);
    }
    put_le(set + 36, hash, 2);
    exfat_stream(first, size);
    for (uint32_t i = 0; i < names; i++)
        set[64 + 32 * i] = 0xc1;
    for (uint32_t i = 0; i < n; i++)
        set[64 + 32 * (i / 15) + 2 + 2 * (i % 15)] = (uint8_t)name[i];
    put_le(set + 2, set_sum(set, 2 + names), 2);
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

/* give the file that was found its new clusters and size; its name entries stay */
static int replace(uint32_t first, uint32_t size)
{
    if (!v.exfat) {
        uint32_t lba = slot_sector(hit.at);
        if (take(lba, 0))
            return -1;
        uint8_t *e = edit + 32 * (hit.at % (SECTOR / 32));
        e[11] |= 0x20;
        put_le(e + 20, first >> 16, 2);
        put_le(e + 26, first, 2);
        put_le(e + 28, size, 4);
        if (now)
            fat_dates(e, 0);
        return put(lba, 1, edit);
    }

    if (read_set(hit.at, slots()) != (int)hit.count)
        return damaged();
    set[4] |= 0x20;
    if (now) {
        put_le(set + 12, now, 4);
        put_le(set + 16, now, 4);
        set[21] = 0;
        set[23] = set[24] = 0;          /* local time */
    }
    exfat_stream(first, size);
    put_le(set + 2, set_sum(set, hit.count + 1), 2);

    if (hit.at / (SECTOR / 32) == (hit.at + 1) / (SECTOR / 32))
        return write_entries(hit.at, 2, 0);

    /* two sectors: together if they are neighbours, and marked, for a cut between them breaks the set */
    uint32_t one = slot_sector(hit.at), two = slot_sector(hit.at + 1);
    if (take(one, 0) || take(two, 1))
        return -1;
    copy(edit + 32 * (hit.at % (SECTOR / 32)), set, 32);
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
    dirty(0);                           /* the file is in place whether this works or not */
    return 0;
}

/* ---- FSInfo ---- */

/* FAT32's note of how many clusters are free: 1 if there is one, its sector left in edit[] */
static int fsinfo_read(void)
{
    if (v.exfat || !v.fsinfo || take(v.base + v.fsinfo, 0))
        return 0;
    return le(edit, 4) == 0x41615252 && le(edit + 484, 4) == 0x61417272 && le(edit + 508, 4) == 0xaa550000;
}

static int fsinfo_write(uint32_t free, uint32_t next)
{
    if (!fsinfo_read())
        return fail("the stick could not be read");
    put_le(edit + 488, free, 4);
    put_le(edit + 492, next, 4);
    return put(v.base + v.fsinfo, 1, edit);
}

/* ---- the file ---- */

void h6_write_time(uint32_t stamp)
{
    now = stamp;
}

/* a name we take: its length into *length */
static int check_name(const char *name, uint32_t *length)
{
    uint32_t n = 0;

    while (name[n] && n <= H6_WRITE_NAME_MOST) {
        if (!good_character(name[n]))
            return fail("that name has a character not allowed");
        n++;
    }
    if (!n)
        return fail("no file name");
    if (n > H6_WRITE_NAME_MOST)
        return fail("the name is too long");
    if (name[n - 1] == '.' || name[n - 1] == ' ')
        return fail("a name cannot end in a dot or space");
    if (device_name(name, n))
        return fail("Windows keeps that name for itself");
    *length = n;
    return 0;
}

static const char *home = "";

void h6_write_set_home(const char *folder)
{
    home = folder;
}

/* check the file's name, find the volume and walk to the file's folder; the name is left in *file, *length */
static int open_parent(const char *path, const char **file, uint32_t *length)
{
    const char *name = path;

    for (const char *p = path; *p; p++)
        if (*p == '/')
            name = p + 1;
    if (check_name(name, length))
        return -1;
    int found = find_volume();
    if (found != 1)
        return found ? -1 : fail("no FAT32 or exFAT volume");
    if (safe_to_write() || open_root())
        return -1;
    const char *p = path;
    static const char own[] = "baremetal/";
    uint32_t k = 0;
    walked(0, 0);
    while (own[k] && path[k] == own[k])
        k++;
    if (home[0] && !own[k]) {                /* share_set_home(): the app's folder, for writing too */
        for (const char *h = home; *h;) {
            uint32_t m = 0;
            while (h[m] && h[m] != '/')
                m++;
            if (m && open_folder(h, m))
                return -1;
            h += m + (h[m] == '/');
        }
        p += k;
    }
    while (p < name) {
        uint32_t m = 0;
        while (p[m] != '/')
            m++;
        if (m && open_folder(p, m))
            return -1;
        p += m + 1;
    }
    *file = name;
    return 0;
}

/* free the clusters in old. 0, or -1: what is left of them is lost until a check on a PC */
static int free_old(void)
{
    return old.count ? free_chain(old.first, old.count, old.contiguous) : 0;
}

/* the file that was found may be taken away or given new contents: its clusters into old */
static int may_change(void)
{
    if (hit.attr & 0x10)
        return fail("that name is a folder");
    if (hit.attr & 0x01)
        return fail("the file is read-only");
    return check_chain();
}

static int save(const char *path, const uint8_t *data, uint32_t size)
{
    static uint8_t block[SECTOR] __attribute__((aligned(64)));
    const char *name;
    uint32_t n;

    if (size > H6_WRITE_MOST || (size && !data))
        return fail("too much to save");
    if (open_parent(path, &name, &n))
        return -1;

    uint32_t length = v.exfat ? 0 : (n + 12) / 13, names = (n + 14) / 15;
    uint32_t need = v.exfat ? 2 + names : length + 1;
    if (!v.exfat)
        alias_basis(name, n);
    if (find(name, n, need))
        return -1;

    old.count = 0;
    if (hit.found) {
        unsigned most = v.shift + 9;
        if (!(hit.attr & 0x11) && hit.length > (uint64_t)OLD_MOST << most)
            return fail("the file there is too large to replace");
        if (may_change())
            return -1;
    } else if (hit.room == NONE) {
        return fail("the folder is full");
    }

    uint32_t free = NONE, next = NONE;
    int info = fsinfo_read();
    if (info) {
        free = le(edit + 488, 4);
        next = le(edit + 492, 4);
    }
    unsigned bytes = v.shift + 9;
    if (choose((size + ((1u << bytes) - 1)) >> bytes, next))
        return -1;
    uint32_t first = fresh_count ? fresh[0] : 0;

    if (!hit.found) {
        if (v.exfat)
            make_exfat(name, n, names, first, size);
        else if (make_fat(name, n, length, first, size))
            return -1;
    }

    /* ---- from here on the stick is written ---- */

    if (info && free != NONE && fsinfo_write(NONE, next))
        return -1;

    for (uint32_t at = 0; at < size; at += SECTOR) {
        uint32_t m = size - at < SECTOR ? size - at : SECTOR, s = at / SECTOR;
        clear(block, SECTOR);
        copy(block, data + at, m);
        if (put(sector_of(fresh[s >> v.shift]) + (s & ((1u << v.shift) - 1)), 1, block))
            return -1;
    }
    if (table_write(fresh, fresh_count, 1) || (v.exfat && bitmap_write(fresh, fresh_count, 1)))
        return -1;

    if (hit.found ? replace(first, size) : add_entries(v.exfat ? 2 + names : need, v.exfat))
        return -1;

    /* The file is saved. Trouble from here on costs only clusters, which a check on a PC gives back */
    if (free_old())
        return 0;
    if (info && free != NONE && free <= v.clusters) {
        uint32_t left = free - fresh_count + old.count;
        if (free >= fresh_count && left <= v.clusters)
            fsinfo_write(left, fresh_count ? fresh[fresh_count - 1] : next);
    }
    return 0;
}

static int erase(const char *path)
{
    const char *name;
    uint32_t n;

    if (open_parent(path, &name, &n) || find(name, n, 0))
        return -1;
    old.count = 0;
    if (!hit.found)
        return fail("there is no such file");
    if (may_change())
        return -1;

    /* the folder's entries of the file, marked as deleted */
    uint32_t at = hit.at, count = hit.count + 1;
    if (v.exfat) {
        if (read_set(at, slots()) != (int)hit.count)
            return damaged();
        for (uint32_t i = 0; i < count; i++)
            set[32 * i] &= 0x7f;
    } else {
        at -= hit.count;
        if (count > SET_MOST)
            return damaged();
        for (uint32_t i = 0; i < count; i++) {
            const uint8_t *e = slot(at + i);
            if (!e)
                return -1;
            copy(set + 32 * i, e, 32);
            set[32 * i] = 0xe5;
        }
    }

    uint32_t free = NONE, next = NONE;
    int info = fsinfo_read();
    if (info) {
        free = le(edit + 488, 4);
        next = le(edit + 492, 4);
    }

    /* ---- from here on the stick is written ---- */

    if (info && free != NONE && fsinfo_write(NONE, next))
        return -1;
    /* the entry that makes it a file first: on FAT32 the last, on exFAT the first */
    if (write_entries(at, count, !v.exfat))
        return -1;
    if (!free_old() && info && free <= v.clusters && old.count <= v.clusters - free)
        fsinfo_write(free + old.count, next);
    return 0;
}

/* ---- renaming ---- */

/* entries a name of n characters takes, without any an exFAT file has besides */
static uint32_t entries(uint32_t n)
{
    return v.exfat ? 2 + (n + 14) / 15 : 1 + (n + 12) / 13;
}

/*
 * The new entries (renamed[], need of them) into the sector of the old ones (old_n from old_at), in one write: 1 done,
 * 0 there is not the room, -1 trouble. end: the first entry of the folder never used
 */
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
    /* where the old ones were, if it fits there; else the first room */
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
    /* beyond the end: what follows must be blank */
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

static int move(const char *path, const char *new_name)
{
    const char *name;
    uint32_t n, m;

    if (check_name(new_name, &m) || open_parent(path, &name, &n) || find(name, n, 0))
        return -1;
    if (!hit.found)
        return fail("there is no such file");
    if (may_change())
        return -1;

    /* the old entries into set[] */
    uint32_t found = hit.at, old_n = hit.count + 1, old_at = v.exfat ? hit.at : hit.at - hit.count;
    uint32_t extra = 0;
    if (old_n > SET_MOST)
        return damaged();
    if (v.exfat) {
        if (read_set(old_at, slots()) != (int)hit.count)
            return damaged();
        extra = old_n - 2 - (set[35] + 14) / 15;    /* entries after the name's: kept as they are */
    } else {
        for (uint32_t i = 0; i < old_n; i++) {
            const uint8_t *e = slot(old_at + i);
            if (!e)
                return -1;
            copy(set + 32 * i, e, 32);
        }
    }
    static uint8_t was[SET_MOST * 32];
    copy(was, set, 32 * old_n);

    uint32_t need = entries(m) + extra;
    if (need > SET_MOST)
        return fail("that file cannot be renamed here");
    if (!v.exfat)
        alias_basis(new_name, m);
    if (find(new_name, m, need))
        return -1;
    if (hit.found && hit.at != found)
        return fail("that name is taken");

    /* the new entries: the new name, everything else as it was */
    if (v.exfat) {
        make_exfat(new_name, m, (m + 14) / 15, 0, 0);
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

    int done = rename_in_place(old_at, old_n, need, hit.end);
    if (done)
        return done < 0 ? -1 : 0;

    /*
     * No room in that sector: the old entries go, then the new ones are written elsewhere. Between the two the file has
     * no name (never two, which could destroy it later), and the volume is marked for a PC to see
     */
    if (hit.room == NONE)
        return fail("the folder is full");
    copy(set, was, 32 * old_n);
    for (uint32_t i = 0; i < old_n; i++)
        set[32 * i] = v.exfat ? set[32 * i] & 0x7f : 0xe5;
    if (dirty(1) || write_entries(old_at, old_n, !v.exfat))
        return -1;
    copy(set, renamed, 32 * need);
    if (add_entries(need, v.exfat))
        return -1;
    dirty(0);
    return 0;
}

/* ---- jobs: a file made or copied a step at a time ---- */

struct __attribute__((may_alias)) job {
    write_raw_t raw;
    struct volume v;
    uint32_t boot;              /* a sum over the boot sector: is it still the same stick? */
    uint32_t size, sectors, sector;     /* bytes; sectors to write, and written */
    uint32_t need, have;        /* clusters wanted, and taken so far */
    uint32_t first, tail;       /* of those taken */
    uint32_t run;               /* where the free clusters in one piece begin, or 0 */
    uint32_t cursor;            /* else where to look next */
    uint32_t free, next;        /* FSInfo as it was */
    uint32_t source_first, source_cluster, source_index;
    uint32_t source_valid;      /* bytes of the source that hold something */
    uint8_t copying, source_contiguous, info, marked, vhd, make, kind;
    uint32_t front, span;       /* a copy: sectors before its source's, and how many of the source's */
    uint8_t stream;             /* the size is not known: h6_stream_write() feeds it, and size is what has come */
    uint32_t date[3];           /* for a new volume: days since 1978, minutes, ticks */
    char path[PATH_MOST];
};

_Static_assert(sizeof(struct job) <= sizeof(h6_job_t), "h6_job_t is too small");

static h6_job_t *active;        /* while one is at work, nothing else may write */

static struct job *state(h6_job_t *job)
{
    return (struct job *)job->room;
}

static int busy(void)
{
    return active ? fail("a file is still being made") : 0;
}

static int boot_sum(uint32_t *sum)
{
    window_count = 0;
    const uint8_t *b = peek(v.base, 1);
    if (!b)
        return -1;
    *sum = 0;
    for (int i = 0; i < SECTOR; i++)
        if (!v.exfat || (i != 106 && i != 107 && i != 112))
            *sum = (*sum >> 1 | *sum << 31) + b[i];
    return 0;
}

/* count the free clusters; j->need of them must be there, in one piece if there is such a piece */
static int room_for(struct job *j)
{
    uint32_t count = 0, run = 0, start = 0;

    for (uint32_t c = 2; c < v.clusters + 2 && !start; c++) {
        uint32_t value;
        if (v.exfat) {
            int taken = bit_get(c);
            if (taken < 0)
                return -1;
            value = (uint32_t)taken;
        } else if (fat_get(0, c, &value)) {
            return -1;
        }
        if (value) {
            run = 0;
            continue;
        }
        count++;
        if (++run == j->need)
            start = c + 1 - run;
    }
    if (!start && count < j->need)
        return fail("not enough free space");
    /* every table must agree that it is free */
    for (uint32_t k = 1; k < v.copies && start; k++)
        for (uint32_t i = 0; i < j->need && start; i++) {
            uint32_t value;
            if (fat_get(k, start + i, &value))
                return -1;
            if (value)
                start = 0;
        }
    j->run = start;
    return 0;
}

/* n more free clusters into batch[] */
static int choose_more(struct job *j, uint32_t n)
{
    uint32_t got = 0, looked = 0;

    while (got < n) {
        uint32_t from = got, value;

        if (j->run) {
            for (; got < n; got++)
                batch[got] = j->run + j->have + got;
        } else {
            for (; got < n && looked < v.clusters; looked++) {
                uint32_t c = j->cursor;
                j->cursor = c - 1 < v.clusters ? c + 1 : 2;
                if (v.exfat) {
                    int taken = bit_get(c);
                    if (taken < 0)
                        return -1;
                    value = (uint32_t)taken;
                } else if (fat_get(0, c, &value)) {
                    return -1;
                }
                if (!value)
                    batch[got++] = c;
            }
            if (got < n && looked >= v.clusters)
                return fail("not enough free space");
        }
        /* the other tables, then the folders: a cluster marked free that is in use must not be written */
        uint32_t kept = from;
        for (uint32_t i = from; i < got; i++) {
            if (!in_volume(batch[i]) || in_list(batch[i], list, listed))
                return damaged();
            batch[kept++] = batch[i];
        }
        for (uint32_t k = v.exfat ? v.copies : 1; k < v.copies; k++) {
            uint32_t still = from;
            for (uint32_t i = from; i < kept; i++) {
                if (fat_get(k, batch[i], &value))
                    return -1;
                if (!value)
                    batch[still++] = batch[i];
            }
            kept = still;
        }
        if (j->run) {
            for (uint32_t i = from; i < kept; i++) {
                if (v.exfat) {
                    int taken = bit_get(batch[i]);
                    if (taken)
                        return taken < 0 ? -1 : damaged();
                } else if (fat_get(0, batch[i], &value)) {
                    return -1;
                } else if (value) {
                    return damaged();
                }
            }
            if (kept < got)
                return damaged();
        }
        got = kept;
    }
    return 0;
}

/* the next megabyte, or what is left: into free clusters, which are then marked as the file's */
static void big(uint8_t *at, uint64_t value, int bytes)
{
    while (bytes--) {
        at[bytes] = (uint8_t)value;
        value >>= 8;
    }
}

#define ADF_BYTES       901120u

/* a hard drive's table: 16 heads of 32, the partition from cylinder 2, which leaves HDToolBox room before it */
#define DRIVE_HEADS     16u
#define DRIVE_TRACK     32u
#define DRIVE_LOW       2u

enum { MAKE_ZEROS, MAKE_FLOPPY, MAKE_TABLE, MAKE_DRIVE, MAKE_AROUND };

/* an empty formatted volume named after the file: block n of blocks */
static void volume_sector(uint8_t *s, uint32_t n, uint32_t blocks, uint8_t kind, const struct job *j)
{
    const char *name = j->path;
    uint32_t length = 0;

    for (const char *p = j->path; *p; p++)
        if (*p == '/')
            name = p + 1;
    while (name[length] && length < 30)
        length++;
    for (uint32_t i = 0; name[i]; i++)              /* without ".adf" */
        if (name[i] == '.' && !name[i + 4] && i < length)
            length = i;
    h6_drive_volume(s, n, blocks, kind, name, length, j->date);
}

/* sector n of a file made here, or of what a copy has around its source; s is zeros on the way in */
static void made_sector(uint8_t *s, uint32_t n, const struct job *j)
{
    if (j->make == MAKE_FLOPPY) {
        volume_sector(s, n, ADF_BYTES / SECTOR, 0, j);
    } else if (j->make == MAKE_TABLE || j->make == MAKE_DRIVE) {
        const uint32_t cylinder = DRIVE_HEADS * DRIVE_TRACK, first = DRIVE_LOW * cylinder;
        uint32_t all = j->sectors - j->vhd;
        all -= all % H6_DRIVE_CYLINDER;
        /* after any other drive: an empty one would start to a bare prompt, with the Workbench on the other */
        struct h6_drive d = { DRIVE_HEADS, DRIVE_TRACK, DRIVE_LOW, all / cylinder - 1, j->make == MAKE_DRIVE,
                              "DH0", { 'D', 'O', 'S', 3 }, -1 };
        uint32_t blocks = (d.high + 1 - DRIVE_LOW) * cylinder;
        if (n < 2)
            h6_drive_table(s, n, &d);
        else if (d.partition && n >= first && n - first < blocks)
            volume_sector(s, n - first, blocks, 3, j);
    } else if (j->make == MAKE_AROUND && n < 2) {
        struct h6_drive d = { .heads = 1, .track = H6_BARE_FRONT, .partition = 1, .name = "DH0",
                              .dos = { 'D', 'O', 'S', j->kind } };
        while (j->span % d.track)
            d.track /= 2;
        d.low = H6_BARE_FRONT / d.track;
        d.high = d.low + j->span / d.track - 1;
        h6_drive_table(s, n, &d);
    }
}

static uint64_t vhd_seed;
static uint32_t vhd_made;

void h6_write_seed(uint64_t seed)
{
    vhd_seed = seed;
}

/* the last sector of a fixed VHD ("Virtual Hard Disk Image Format Specification"): all values big endian */
static void vhd_footer(uint8_t *f, uint32_t bytes)
{
    uint32_t total = bytes / SECTOR, spt, heads, cth, sum = 0;

    for (int i = 0; i < SECTOR; i++)
        f[i] = 0;
    for (int i = 0; i < 8; i++)
        f[i] = (uint8_t)"conectix"[i];
    big(f + 8, 2, 4);                           /* features: none, the reserved bit */
    big(f + 12, 0x00010000, 4);
    big(f + 16, ~0ull, 8);                      /* no further header */
    for (int i = 0; i < 4; i++) {
        f[28 + i] = (uint8_t)"bm12"[i];
        f[36 + i] = (uint8_t)"Wi2k"[i];
    }
    big(f + 32, 0x00010000, 4);
    big(f + 40, bytes, 8);
    big(f + 48, bytes, 8);
    if (total > 65535u * 16 * 255)
        total = 65535u * 16 * 255;
    if (total >= 65535u * 16 * 63) {
        spt = 255;
        heads = 16;
        cth = total / spt;
    } else {
        spt = 17;
        cth = total / spt;
        heads = (cth + 1023) / 1024;
        if (heads < 4)
            heads = 4;
        if (cth >= heads * 1024 || heads > 16) {
            spt = 31;
            heads = 16;
            cth = total / spt;
        }
        if (cth >= heads * 1024) {
            spt = 63;
            heads = 16;
            cth = total / spt;
        }
    }
    big(f + 56, cth / heads, 2);
    f[58] = (uint8_t)heads;
    f[59] = (uint8_t)spt;
    big(f + 60, 2, 4);                          /* fixed */
    /* an identifier: has to differ between disks, two of one size too, or a checkpoint (diffvhd_h6.c) could be taken for
     * another disk's. From the seed, how many have been made, and the date */
    uint64_t x = vhd_seed ^ ((uint64_t)++vhd_made << 40) ^ ((uint64_t)now << 8) ^ total;
    for (int i = 0; i < 16; i++) {
        x = (x + 0x9e3779b97f4a7c15ull) * 0xbf58476d1ce4e5b9ull;
        f[68 + i] = (uint8_t)((x ^ x >> 31) >> 24);
    }
    for (int i = 0; i < SECTOR; i++)
        sum += f[i];
    big(f + 64, ~sum, 4);
}

static int write_part(struct job *j)
{
    uint32_t mask = (1u << v.shift) - 1;
    uint32_t n = j->sectors - j->sector < STEP ? j->sectors - j->sector : STEP;
    uint32_t end = j->sector + n, lo = j->sector >> v.shift, hi = (end - 1) >> v.shift;
    uint32_t more = hi + 1 - j->have;

    if (more && choose_more(j, more))
        return -1;
    /* which of the source's sectors, if any */
    uint32_t a = j->sector > j->front ? j->sector - j->front : 0, b = end > j->front ? end - j->front : 0;
    if (b > j->span)
        b = j->span;
    lo = a >> v.shift;
    if (j->copying && a < b)
        for (uint32_t i = lo; i <= (b - 1) >> v.shift; i++) {
            while (!j->source_contiguous && j->source_index < i) {
                if (fat_get(0, j->source_cluster, &j->source_cluster))
                    return -1;
                if (!in_volume(j->source_cluster))
                    return damaged();
                j->source_index++;
            }
            sources[i - lo] = j->source_contiguous ? j->source_first + i : j->source_cluster;
        }

    /* cluster number i of the new file: the last one taken before, or one of the new ones */
#define TO(s)   (sector_of((s) >> v.shift < j->have ? j->tail : batch[((s) >> v.shift) - j->have]) + ((s) & mask))
#define FROM(s) (sector_of(sources[(((s) - j->front) >> v.shift) - lo]) + (((s) - j->front) & mask))
#define REAL(s) (j->copying && (s) >= j->front && (s) - j->front < j->span)
    if (!j->copying)
        clear(bulk, sizeof bulk);
    for (uint32_t s = j->sector; s < end;) {
        uint32_t to = TO(s), r = 1;
        int real = REAL(s);
        while (r < BULK && s + r < end && TO(s + r) == to + r && REAL(s + r) == real &&
               (!real || FROM(s + r) == FROM(s) + r))
            r++;
        if (real) {
            /* what was never written, and what is past the end, is zeros */
            uint64_t at = (uint64_t)(s - j->front) * SECTOR;
            uint32_t good = at >= j->source_valid ? 0 : j->source_valid - at < r * SECTOR ?
                            (uint32_t)(j->source_valid - at) : r * SECTOR;
            if (good && disk(FROM(s), r, bulk, 0))
                return fail("the stick could not be read");
            clear(bulk + good, r * SECTOR - good);
        } else {
            if (j->copying)
                clear(bulk, r * SECTOR);
            for (uint32_t k = 0; k < r && j->make; k++)
                made_sector(bulk + k * SECTOR, s + k, j);
        }
        int footer = j->vhd && s + r == j->sectors;
        if (footer)
            vhd_footer(bulk + (r - 1) * SECTOR, j->size - SECTOR);
        if (put(to, r, bulk))
            return -1;
        if (!j->copying && j->make)
            clear(bulk, r * SECTOR);
        else if (footer)
            clear(bulk + (r - 1) * SECTOR, SECTOR);
        s += r;
    }
#undef TO
#undef FROM
#undef REAL

    if (more) {
        /* an exFAT file in one piece has nothing in the table */
        if (!(v.exfat && j->run)) {
            if (table_write(batch, more, 1) || (j->have && table_link(j->tail, batch[0])))
                return -1;
        }
        if (v.exfat && bitmap_write(batch, more, 1))
            return -1;
        if (!j->have)
            j->first = batch[0];
        j->tail = batch[more - 1];
        j->have += more;
    }
    j->sector = end;
    return 0;
}

/* all is written: give it its name. *named is set once the folder may have been touched */
static int finish(struct job *j, int *named)
{
    const char *name;
    uint32_t n, base = v.base;

    if (open_parent(j->path, &name, &n))
        return -1;
    if (v.base != base)
        return fail("the stick has changed");
    uint32_t need = entries(n);
    if (!v.exfat)
        alias_basis(name, n);
    if (find(name, n, need))
        return -1;
    if (hit.found)
        return fail("that name is taken");
    if (hit.room == NONE)
        return fail("the folder is full");
    if (v.exfat) {
        make_exfat(name, n, need - 2, j->first, j->size);
        if (j->run && j->first) {
            set[33] = 3;            /* in one piece: the table is not used */
            put_le(set + 2, set_sum(set, need), 2);
        }
    } else if (make_fat(name, n, need - 1, j->first, j->size)) {
        return -1;
    }
    *named = 1;
    if (add_entries(need, v.exfat))
        return -1;
    if (j->info && j->free <= v.clusters && j->have <= j->free)
        fsinfo_write(j->free - j->have, j->have ? j->tail : j->next);
    return 0;
}

/* give back what has been taken, and end the job */
static void give_up(struct job *j)
{
    uint32_t sum;

    active = 0;
    table.count = 0;
    v = j->v;
    if (boot_sum(&sum) || sum != j->boot)
        return;
    if (j->have && free_chain(j->first, j->have, v.exfat && j->run))
        return;
    if (j->marked && j->info && j->free != NONE)
        fsinfo_write(j->free, j->next);
}

/* the parts common to making and copying: the name must be free, with room for it and for the file */
static int prepare(struct job *j, const char *name, uint32_t n)
{
    uint32_t need = entries(n);

    if (!v.exfat)
        alias_basis(name, n);
    if (find(name, n, need))
        return -1;
    if (hit.found)
        return fail("that name is taken");
    if (hit.room == NONE)
        return fail("the folder is full");
    unsigned bytes = v.shift + 9;
    j->need = (uint32_t)(((uint64_t)j->size + ((1u << bytes) - 1)) >> bytes);
    j->sectors = (uint32_t)(((uint64_t)j->size + SECTOR - 1) / SECTOR);
    if (j->need && room_for(j))
        return -1;
    j->info = (uint8_t)fsinfo_read();
    j->free = j->next = NONE;
    if (j->info) {
        j->free = le(edit + 488, 4);
        j->next = le(edit + 492, 4);
    }
    j->cursor = in_volume(j->next) ? j->next : 2;
    j->v = v;
    return boot_sum(&j->boot);
}

/* the path of the file `name` in the folder of `path` */
static int join(char *to, const char *path, const char *name)
{
    uint32_t n = 0, folder = 0;

    for (uint32_t i = 0; path[i] && i < PATH_MOST; i++)
        if (path[i] == '/')
            folder = i + 1;
    while (n < folder)
        to[n] = path[n], n++;
    while (*name && n + 1 < PATH_MOST)
        to[n++] = *name++;
    to[n] = 0;
    return *name ? fail("the path is too long") : 0;
}

static int start_create(struct job *j, const char *path, uint32_t size)
{
    const char *name;
    uint32_t n;

    uint32_t i = 0;
    for (; path[i] && i + 1 < PATH_MOST; i++)
        j->path[i] = path[i];
    j->path[i] = 0;
    if (path[i])
        return fail("the path is too long");
    j->size = size;
    if (open_parent(j->path, &name, &n))
        return -1;
    return prepare(j, name, n);
}

/*
 * The source, whose folder entry was just found, is one partition with no rigid disk block (stick_h6.c): 0, and what
 * the VHD of it is to be. 1 if it is not such a file
 */
static int start_around(struct job *j)
{
    uint32_t sectors = j->size / SECTOR, cluster = j->source_first, index = 0;
    const uint8_t *s = j->size >= 2 * SECTOR ? peek(sector_of(cluster), 1) : 0;

    if (j->size >= 2 * SECTOR && !s)
        return -1;
    if (!s || !same(s, "DOS"))
        return 1;
    int ours = h6_bare_dos(s);
    j->kind = s[3];
    for (int i = 0; ours && i < H6_BARE_SIZES && !j->span; i++) {
        uint32_t size = h6_bare_size(sectors, i), root = h6_bare_root(size);
        if (!size || (uint64_t)root * SECTOR + SECTOR > j->source_valid)
            continue;
        uint32_t to = root >> v.shift;
        if (j->source_contiguous) {
            cluster = j->source_first + to;
        } else {
            if (index > to)
                cluster = j->source_first, index = 0;
            for (; index < to; index++) {
                if (fat_get(0, cluster, &cluster))
                    return -1;
                if (!in_volume(cluster))
                    return damaged();
            }
        }
        s = peek(sector_of(cluster) + (root & ((1u << v.shift) - 1)), 1);
        if (!s)
            return -1;
        if (h6_bare_is_root(s))
            j->span = size;
    }
    if (!j->span)
        return fail("no partition table, and not the Amiga's own file system");
    j->front = H6_BARE_FRONT;
    uint32_t all = (j->front + j->span + H6_DRIVE_CYLINDER - 1) / H6_DRIVE_CYLINDER * H6_DRIVE_CYLINDER;
    if (all > 0xfffffc00u / SECTOR)
        return fail("a VHD is below 4 GB: there is no room for the table");
    j->size = (all + 1) * SECTOR;
    j->make = MAKE_AROUND;
    j->vhd = 1;
    return 0;
}

static int start_copy(struct job *j, const char *path, const char *new_name, int around)
{
    const char *name;
    uint32_t n, m;

    if (check_name(new_name, &m) || join(j->path, path, new_name) || open_parent(path, &name, &n) || find(name, n, 0))
        return -1;
    if (!hit.found)
        return fail("there is no such file");
    if (hit.attr & 0x10)
        return fail("that name is a folder");
    if (hit.length > 0xffffffffu)
        return fail("the file there is too large");
    if (check_chain())
        return -1;
    j->copying = 1;
    j->size = (uint32_t)hit.length;
    j->source_valid = hit.valid < hit.length ? (uint32_t)hit.valid : (uint32_t)hit.length;
    j->source_first = j->source_cluster = hit.cluster;
    j->source_contiguous = (uint8_t)hit.contiguous;
    if (around) {
        int r = start_around(j);
        if (r)
            return r;
    } else {
        j->span = j->size / SECTOR + (j->size % SECTOR != 0);
    }
    return prepare(j, new_name, m);
}

/* ---- the calls ---- */

/* what every call does before its work */
static void begin(write_raw_t raw)
{
    disk = raw;
    window_count = 0;
    table.count = 0;
    why = 0;
}

static int told(int r, const char *otherwise, char *err, uint32_t errlen)
{
    if (err && errlen) {
        const char *s = r >= 0 ? "" : why ? why : otherwise;
        uint32_t i = 0;
        for (; s[i] && i + 1 < errlen; i++)
            err[i] = s[i];
        err[i] = 0;
    }
    return r;
}

int h6_write_file(write_raw_t raw, const char *path, const void *data, uint32_t size, char *err, uint32_t errlen)
{
    begin(raw);
    return told(busy() || save(path, data, size) ? -1 : 0, "could not save", err, errlen);
}

/* the footer on the end of the file at path, after checking that new_name is free */
static int add_footer(const char *path, const char *new_name)
{
    static uint8_t block[SECTOR] __attribute__((aligned(64)));
    const char *name;
    uint32_t n, m;

    if (check_name(new_name, &m) || open_parent(path, &name, &n) || find(new_name, m, 0))
        return -1;
    if (hit.found)
        return fail("that name is taken");
    if (find(name, n, 0))
        return -1;
    if (!hit.found)
        return fail("there is no such file");
    if (may_change())
        return -1;
    if (!hit.length || hit.length % SECTOR || hit.length > 0xfffffc00u)
        return fail("not a drive: it must be whole sectors, below 4 GB");

    uint32_t size = (uint32_t)hit.length, sectors = size / SECTOR, per = 1u << v.shift;
    uint32_t last = old.first;
    if (old.contiguous)
        last += old.count - 1;
    else
        for (uint32_t i = 1; i < old.count; i++)
            if (fat_get(0, last, &last))
                return -1;

    const uint8_t *end = peek(sector_of(last) + ((sectors - 1) & (per - 1)), 1);
    if (!end)
        return -1;
    if (same(end, "conectix")) {
        /* the footer of a fixed VHD of just what is before it: an earlier go that lost power before the rename */
        uint64_t holds = 0;
        for (int i = 48; i < 56; i++)
            holds = holds << 8 | end[i];
        if (holds == size - SECTOR && end[63] == 2)
            return 0;
        return fail("it is a VHD already");
    }

    /* one partition with no rigid disk block (stick_h6.c): not a drive as a VHD is one */
    const uint8_t *start = peek(sector_of(old.first), 1);
    if (!start)
        return -1;
    if (same(start, "DOS"))
        return fail("it has no partition table, which a VHD needs");

    int more = !(sectors & (per - 1));          /* the last cluster is full */
    uint32_t free = NONE, next = NONE, to = last;
    int info = fsinfo_read();
    if (info) {
        free = le(edit + 488, 4);
        next = le(edit + 492, 4);
    }
    fresh_count = 0;
    if (more) {
        if (choose(1, last + 1))
            return -1;
        to = fresh[0];
    }
    vhd_footer(block, size);

    /* ---- from here on the stick is written ---- */

    if (more && info && free != NONE && fsinfo_write(NONE, next))
        return -1;
    if (put(sector_of(to) + (sectors & (per - 1)), 1, block))
        return -1;
    if (more && table_write(fresh, 1, 1))
        return -1;
    if (v.exfat && old.contiguous) {
        /* a file in one piece has nothing in the table: the chain is written out before the entry says to use it */
        table.count = 0;
        for (uint32_t k = 0; k < v.copies; k++) {
            for (uint32_t i = 0; i < old.count; i++)
                if (table_set(k, old.first + i, i + 1 < old.count ? old.first + i + 1 : more ? to : 0xffffffff))
                    return -1;
            if (table_flush())
                return -1;
        }
    } else if (more && table_link(last, to)) {
        return -1;
    }
    if (more && v.exfat && bitmap_write(fresh, 1, 1))
        return -1;
    if (replace(old.first, size + SECTOR))
        return -1;
    if (more && info && free != NONE && free && free <= v.clusters)
        fsinfo_write(free - 1, to);
    return 0;
}

int h6_make_vhd(write_raw_t raw, const char *path, const char *new_name, char *err, uint32_t errlen)
{
    begin(raw);
    int r = busy() || add_footer(path, new_name);
    if (!r) {
        begin(raw);
        r = move(path, new_name);
    }
    return told(r ? -1 : 0, "could not convert", err, errlen);
}

int h6_delete_file(write_raw_t raw, const char *path, char *err, uint32_t errlen)
{
    begin(raw);
    return told(busy() || erase(path) ? -1 : 0, "could not delete", err, errlen);
}

int h6_rename_file(write_raw_t raw, const char *path, const char *new_name, char *err, uint32_t errlen)
{
    begin(raw);
    return told(busy() || move(path, new_name) ? -1 : 0, "could not rename", err, errlen);
}

int h6_create_vhd_begin(h6_job_t *job, write_raw_t raw, const char *path, uint32_t data_size, char *err, uint32_t errlen)
{
    if (!data_size || data_size % SECTOR || data_size > 0xfffffc00u) {
        begin(raw);
        return told(fail("a VHD is whole sectors, below 4 GB"), "could not create", err, errlen);
    }
    int r = h6_create_begin(job, raw, path, data_size + SECTOR, err, errlen);
    if (!r)
        state(job)->vhd = 1;
    return r;
}

static void dated(struct job *j, uint32_t amiga_seconds)
{
    j->date[0] = amiga_seconds / 86400u;
    j->date[1] = amiga_seconds % 86400u / 60u;
    j->date[2] = amiga_seconds % 60u * 50u;
}

int h6_create_adf_begin(h6_job_t *job, write_raw_t raw, const char *path, uint32_t amiga_seconds, char *err,
                        uint32_t errlen)
{
    int r = h6_create_begin(job, raw, path, ADF_BYTES, err, errlen);

    if (!r) {
        struct job *j = state(job);
        j->make = MAKE_FLOPPY;
        dated(j, amiga_seconds);
    }
    return r;
}

int h6_create_drive_begin(h6_job_t *job, write_raw_t raw, const char *path, uint32_t data_size, int vhd, int ready,
                          uint32_t amiga_seconds, char *err, uint32_t errlen)
{
    if (data_size < 1u << 20 || data_size % SECTOR || data_size > 0xfffffc00u) {
        begin(raw);
        return told(fail("a drive is whole sectors, from 1 MB to below 4 GB"), "could not create", err, errlen);
    }
    int r = h6_create_begin(job, raw, path, data_size + (vhd ? SECTOR : 0), err, errlen);

    if (!r) {
        struct job *j = state(job);
        j->vhd = vhd != 0;
        j->make = ready ? MAKE_DRIVE : MAKE_TABLE;
        dated(j, amiga_seconds);
    }
    return r;
}

int h6_table_vhd_begin(h6_job_t *job, write_raw_t raw, const char *path, const char *new_name, char *err, uint32_t errlen)
{
    struct job *j = state(job);

    begin(raw);
    int r = busy() ? -1 : 0;
    if (!r) {
        clear(job, sizeof *job);
        j->raw = raw;
        r = start_copy(j, path, new_name, 1);
        if (!r)
            active = job;
    }
    return told(r, "could not convert", err, errlen);
}

int h6_create_begin(h6_job_t *job, write_raw_t raw, const char *path, uint32_t size, char *err, uint32_t errlen)
{
    struct job *j = state(job);

    begin(raw);
    int r = busy();
    if (!r) {
        clear(job, sizeof *job);
        j->raw = raw;
        r = start_create(j, path, size);
        if (!r)
            active = job;
    }
    return told(r ? -1 : 0, "could not create", err, errlen);
}

int h6_copy_begin(h6_job_t *job, write_raw_t raw, const char *path, const char *new_name, char *err, uint32_t errlen)
{
    struct job *j = state(job);

    begin(raw);
    int r = busy();
    if (!r) {
        clear(job, sizeof *job);
        j->raw = raw;
        r = start_copy(j, path, new_name, 0);
        if (!r)
            active = job;
    }
    return told(r ? -1 : 0, "could not copy", err, errlen);
}

int h6_job_step(h6_job_t *job, char *err, uint32_t errlen)
{
    struct job *j = state(job);
    uint32_t sum, value;
    int named = 0;

    if (active != job || j->stream) {       /* a stream is ended by h6_stream_end() only */
        why = "nothing is being made";
        return told(-1, 0, err, errlen);
    }
    begin(j->raw);
    v = j->v;
    /* before anything is written: still the same stick, with our clusters as we left them */
    if (boot_sum(&sum) || sum != j->boot ||
        (j->have && !(v.exfat && j->run) && (fat_get(0, j->tail, &value) || value < chain_end())) ||
        (j->have && v.exfat && bit_get(j->tail) != 1)) {
        fail("the stick has changed or gone");
        active = 0;
        return told(-1, 0, err, errlen);
    }
    if (!j->marked) {
        if (j->info && j->free != NONE && fsinfo_write(NONE, j->next))
            goto failed;
        j->marked = 1;
    }
    if (j->sector < j->sectors && write_part(j))
        goto failed;
    if (j->sector < j->sectors)
        return told(1, 0, err, errlen);
    if (finish(j, &named))
        goto failed;
    active = 0;
    return told(0, 0, err, errlen);

failed:
    /* if the folder may name the file by now, its clusters stay taken: at worst they are lost */
    if (named)
        active = 0;
    else
        give_up(j);
    return told(-1, "could not make the file", err, errlen);
}

void h6_job_cancel(h6_job_t *job)
{
    if (active != job)
        return;
    begin(state(job)->raw);
    give_up(state(job));
}

uint32_t h6_job_done(const h6_job_t *job)
{
    const struct job *j = (const struct job *)job->room;
    uint64_t done = (uint64_t)j->sector * SECTOR;
    return done < j->size ? (uint32_t)done : j->size;
}

uint32_t h6_job_size(const h6_job_t *job)
{
    return ((const struct job *)job->room)->size;
}

/* ---- a stream: a file of a size not known in advance, which takes the place of one of that name when complete ---- */

#define STREAM_SECTORS  BULK    /* most written at once */

static uint8_t part[SECTOR];    /* what has come of the sector not yet full */

/*
 * The name the stream is for, in its folder: not there, with room for it, or a file that may be replaced. At the start,
 * so that the caller hears of it before sending anything, and again at the end, when it counts
 */
static int stream_target(struct job *j, uint32_t *need)
{
    const char *name;
    uint32_t n;

    if (open_parent(j->path, &name, &n))
        return -1;
    *need = entries(n);
    if (!v.exfat)
        alias_basis(name, n);
    if (find(name, n, *need))
        return -1;
    old.count = 0;
    if (hit.found) {
        if (hit.alias)
            return fail("that is another file's short name");
        return may_change();
    }
    return hit.room == NONE ? fail("the folder is full") : 0;
}

static int start_stream(struct job *j, const char *path)
{
    uint32_t i = 0, need;

    for (; path[i] && i + 1 < PATH_MOST; i++)
        j->path[i] = path[i];
    j->path[i] = 0;
    if (path[i])
        return fail("the path is too long");
    j->stream = 1;
    if (stream_target(j, &need))
        return -1;
    j->info = (uint8_t)fsinfo_read();
    j->free = j->next = NONE;
    if (j->info) {
        j->free = le(edit + 488, 4);
        j->next = le(edit + 492, 4);
    }
    j->cursor = in_volume(j->next) ? j->next : 2;
    j->v = v;
    return boot_sum(&j->boot);
}

/* the job's volume, if it is still the same stick with our clusters as we left them */
static int stream_resume(struct job *j)
{
    uint32_t sum, value;

    begin(j->raw);
    v = j->v;
    if (boot_sum(&sum) || sum != j->boot || (j->have && (fat_get(0, j->tail, &value) || value < chain_end())) ||
        (j->have && v.exfat && bit_get(j->tail) != 1))
        return fail("the stick has changed or gone");
    return 0;
}

/* count sectors (1..STREAM_SECTORS) from bulk[] onto the end: data first, then the clusters are marked as taken */
static int stream_put(struct job *j, uint32_t count)
{
    uint32_t mask = (1u << v.shift) - 1, end = j->sector + count;
    uint32_t need = ((end - 1) >> v.shift) + 1, more = need > j->have ? need - j->have : 0;

    if (more && choose_more(j, more))
        return -1;
#define TO(s)   (sector_of((s) >> v.shift < j->have ? j->tail : batch[((s) >> v.shift) - j->have]) + ((s) & mask))
    for (uint32_t s = j->sector; s < end;) {
        uint32_t to = TO(s), r = 1;
        while (s + r < end && TO(s + r) == to + r)
            r++;
        if (put(to, r, bulk + (s - j->sector) * SECTOR))
            return -1;
        s += r;
    }
#undef TO
    if (more) {
        /* a stream is always chained in the table, on exFAT too: replace() writes its entry that way */
        if (table_write(batch, more, 1) || (j->have && table_link(j->tail, batch[0])) ||
            (v.exfat && bitmap_write(batch, more, 1)))
            return -1;
        if (!j->have)
            j->first = batch[0];
        j->tail = batch[more - 1];
        j->have += more;
    }
    j->sector = end;
    return 0;
}

static int stream_take(struct job *j, const uint8_t *data, uint32_t count)
{
    if (count > 0xffffffffu - j->size)
        return fail("the file is too large");
    if (!j->marked) {
        if (j->info && j->free != NONE && fsinfo_write(NONE, j->next))
            return -1;
        j->marked = 1;
    }
    while (count) {
        uint32_t held = j->size % SECTOR, room = STREAM_SECTORS * SECTOR - held;
        uint32_t m = count < room ? count : room, all = held + m, rest = all % SECTOR;
        copy(bulk, part, held);
        copy(bulk + held, data, m);
        copy(part, bulk + all - rest, rest);
        if (all >= SECTOR && stream_put(j, all / SECTOR))
            return -1;
        j->size += m;
        data += m;
        count -= m;
    }
    return 0;
}

/* the last part of a sector, then the name: a new one, or the old file's, which is then freed */
static int stream_finish(struct job *j, int *named)
{
    uint32_t need, base = j->v.base, held = j->size % SECTOR;

    if (held) {
        if (!j->marked) {
            if (j->info && j->free != NONE && fsinfo_write(NONE, j->next))
                return -1;
            j->marked = 1;
        }
        clear(bulk, SECTOR);
        copy(bulk, part, held);
        if (stream_put(j, 1))
            return -1;
    }
    if (stream_target(j, &need))
        return -1;
    if (v.base != base)
        return fail("the stick has changed");

    int replaced = hit.found;
    if (!replaced) {
        const char *name = j->path;
        uint32_t n = 0;
        for (const char *p = j->path; *p; p++)
            if (*p == '/')
                name = p + 1;
        while (name[n])
            n++;
        if (v.exfat)
            make_exfat(name, n, need - 2, j->first, j->size);
        else if (make_fat(name, n, need - 1, j->first, j->size))
            return -1;
    }
    *named = 1;
    if (replaced ? replace(j->first, j->size) : add_entries(need, v.exfat))
        return -1;
    /* The file is in place. Trouble from here on costs only clusters */
    if (replaced && free_old())
        return 0;
    /* the count is put back only if it is still as this job left it */
    if (j->info && j->free <= v.clusters && j->have <= j->free && j->free - j->have + old.count <= v.clusters &&
        fsinfo_read() && le(edit + 488, 4) == (j->marked ? NONE : j->free))
        fsinfo_write(j->free - j->have + old.count, j->have ? j->tail : j->next);
    return 0;
}

int h6_stream_begin(h6_job_t *job, write_raw_t raw, const char *path, char *err, uint32_t errlen)
{
    struct job *j = state(job);

    begin(raw);
    int r = busy();
    if (!r) {
        clear(job, sizeof *job);
        j->raw = raw;
        r = start_stream(j, path);
        if (!r)
            active = job;
    }
    return told(r ? -1 : 0, "could not create", err, errlen);
}

int h6_stream_write(h6_job_t *job, const void *data, uint32_t count, char *err, uint32_t errlen)
{
    struct job *j = state(job);

    if (active != job || !j->stream) {
        why = "nothing is being made";
        return told(-1, 0, err, errlen);
    }
    if (stream_resume(j)) {
        active = 0;
        return told(-1, 0, err, errlen);
    }
    if (stream_take(j, data, count)) {
        give_up(j);
        return told(-1, "could not write the file", err, errlen);
    }
    return told(0, 0, err, errlen);
}

int h6_stream_end(h6_job_t *job, char *err, uint32_t errlen)
{
    struct job *j = state(job);
    int named = 0;

    if (active != job || !j->stream) {
        why = "nothing is being made";
        return told(-1, 0, err, errlen);
    }
    if (stream_resume(j)) {
        active = 0;
        return told(-1, 0, err, errlen);
    }
    if (stream_finish(j, &named)) {
        /* if the folder may name the file by now, its clusters stay taken: at worst they are lost */
        if (named)
            active = 0;
        else
            give_up(j);
        return told(-1, "could not make the file", err, errlen);
    }
    active = 0;
    return told(0, 0, err, errlen);
}

int h6_job_active(void)
{
    return active != 0;
}

int h6_name_ok(const char *name, char *err, uint32_t errlen)
{
    uint32_t n;

    why = 0;
    return told(check_name(name, &n), "that name cannot be used", err, errlen);
}
