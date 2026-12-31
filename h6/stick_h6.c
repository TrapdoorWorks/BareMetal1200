/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The hard drives as files on a USB stick: baremetal/drive.hdf, baremetal/drive.vhd of the fixed kind, or files a
 * configuration names, on exFAT or FAT32. Up to two, one a unit. The file system is only read, once, to find where the file's sectors are. After that reads and writes go to
 * those sectors and nowhere else: the file never grows, moves or changes its name, so nothing of the file system has to
 * be written, and a mistake cannot reach other files. Nothing here touches the H6, so the file also builds on a PC.
 */

#include <stdint.h>

#include "stick_h6.h"
#include "drive_h6.h"

#define SECTOR      512
#define EXTENTS     1024        /* pieces the file may be in */
#define WINDOW      32          /* sectors read at a time */
#define WINDOWS     8

static stick_raw_t stick;

struct extent {
    uint32_t in_file, on_stick, count;
};
static struct unit {
    struct extent extent[EXTENTS];
    int extents;
    uint32_t sectors;                   /* 0: holds no file */
    uint32_t length;                    /* of the whole file, a VHD's footer included */
    uint32_t bare;                      /* it is one partition of this many sectors: see bare_block() */
    uint8_t dos[4];                     /* and its file system */
} units[H6_STICK_SLOTS];                /* the two drives, then their checkpoints' side files */

static struct {
    int unit;                           /* whose sectors these are */
    uint32_t first, count, used;
    uint8_t data[WINDOW * SECTOR];
} window[WINDOWS];
static uint32_t ticks;

static struct {
    int exfat;
    uint32_t fat, heap, cluster, clusters, root;    /* cluster: sectors in one */
} fs;

static uint8_t sector[SECTOR], fat_sector[SECTOR];
static uint32_t fat_at;

static uint32_t le(const uint8_t *p, int n)
{
    uint32_t v = 0;
    while (n--)
        v = v << 8 | p[n];
    return v;
}

static int same(const uint8_t *p, const char *text)
{
    while (*text)
        if (*p++ != (uint8_t)*text++)
            return 0;
    return 1;
}

static int get(uint32_t lba, uint8_t *to)
{
    return stick(lba, 1, to, 0);
}

/* the cluster after this one, by the table; 0 at the end or on trouble */
static uint32_t next_cluster(uint32_t c)
{
    uint32_t at = fs.fat + c / (SECTOR / 4);
    if (at != fat_at) {
        if (get(at, fat_sector)) {
            fat_at = 0;
            return 0;
        }
        fat_at = at;
    }
    uint32_t n = le(fat_sector + 4 * (c % (SECTOR / 4)), 4);
    if (!fs.exfat)
        n &= 0x0fffffff;
    return n >= 2 && n < fs.clusters + 2 ? n : 0;
}

static uint32_t sector_of(uint32_t c)
{
    return fs.heap + (c - 2) * fs.cluster;
}

/* every cluster lies inside the volume, and the volume's sectors can be counted in 32 bits */
static int sound(uint32_t base, uint64_t length)
{
    uint64_t heap = (uint64_t)fs.heap - base;

    return base + length <= 0xffffffffu && fs.heap > base && fs.fat > base && fs.clusters &&
           fs.clusters < 0x0ffffff0 && heap + (uint64_t)fs.clusters * fs.cluster <= length;
}

/* is this the start of a file system we read? fills fs */
static int volume(uint32_t base)
{
    if (get(base, sector) || le(sector + 510, 2) != 0xaa55)
        return 0;
    if (same(sector + 3, "EXFAT   ")) {
        if (sector[108] != 9 || sector[109] > 16)
            return 0;                       /* sectors of 512 bytes only */
        fs.exfat = 1;
        fs.fat = base + le(sector + 80, 4);
        fs.heap = base + le(sector + 88, 4);
        fs.clusters = le(sector + 92, 4);
        fs.root = le(sector + 96, 4);
        fs.cluster = 1u << sector[109];
        uint64_t length = le(sector + 72, 4) | (uint64_t)le(sector + 76, 4) << 32;
        return sound(base, length);
    }
    if (same(sector + 82, "FAT32   ") && le(sector + 11, 2) == SECTOR && sector[13]) {
        uint32_t reserved = le(sector + 14, 2), fats = sector[16], size = le(sector + 36, 4);
        fs.exfat = 0;
        fs.cluster = sector[13];
        fs.fat = base + reserved;
        fs.heap = base + reserved + fats * size;
        fs.clusters = (le(sector + 32, 4) - reserved - fats * size) / fs.cluster;
        fs.root = le(sector + 44, 4);
        /* with the two tables no longer kept alike, the one in use is named here */
        if (sector[40] & 0x80) {
            if ((sector[40] & 15u) >= fats)
                return 0;
            fs.fat += (sector[40] & 15) * size;
        }
        return reserved + (uint64_t)fats * size < le(sector + 32, 4) && sound(base, le(sector + 32, 4));
    }
    return 0;
}

/* the whole stick, or one of its partitions */
static int find_volume(void)
{
    static uint8_t table[SECTOR];

    if (volume(0))
        return 1;
    if (get(0, table) || le(table + 510, 2) != 0xaa55)
        return 0;
    for (int i = 0; i < 4; i++) {
        const uint8_t *p = table + 446 + 16 * i;
        if (p[4] == 0xee) {                             /* GPT: its entries from sector 2 */
            for (uint32_t s = 2; s < 6; s++) {
                if (get(s, table))
                    return 0;
                for (int e = 0; e < 4; e++)
                    if (le(table + 128 * e + 32, 4) && volume(le(table + 128 * e + 32, 4)))
                        return 1;
            }
            return 0;
        }
        if (p[4] && le(p + 8, 4) && volume(le(p + 8, 4)))
            return 1;
    }
    return 0;
}

struct found {
    uint32_t cluster, size, valid;
    int contiguous, directory;
};

static char lower(uint32_t c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : c < 128 ? c : '?';
}

static int name_is(const char *have, const char *want)
{
    while (*want && *have == *want)
        have++, want++;
    return !*want && !*have;
}

/* look a name up in a directory. size_in_bytes: of a directory without a table chain (exFAT), 0 to follow the chain */
static int look(const struct found *dir, const char *want, struct found *out)
{
    static uint8_t block[SECTOR];
    uint32_t c = dir->cluster, left = dir->contiguous ? dir->size : 0;
    char name[64];
    int n = 0, secondaries = 0, length = 0;
    uint8_t checksum = 0;
    struct found f = { 0 };

    for (uint32_t hops = 0; c && hops < 4096; hops++) {
        for (uint32_t s = 0; s < fs.cluster; s++) {
            if (get(sector_of(c) + s, block))
                return 0;
            for (int i = 0; i < SECTOR; i += 32) {
                const uint8_t *e = block + i;
                if (!e[0])
                    return 0;                           /* nothing after this */
                if (fs.exfat) {
                    if (e[0] == 0x85) {
                        secondaries = e[1];
                        f = (struct found){ 0 };
                        f.directory = (e[4] & 0x10) != 0;
                        n = length = 0;
                    } else if (e[0] == 0xc0 && secondaries) {
                        f.contiguous = (e[1] & 2) != 0;
                        length = e[3];
                        f.valid = le(e + 12, 4) ? 0xffffffff : le(e + 8, 4);
                        f.cluster = le(e + 20, 4);
                        f.size = le(e + 28, 4) ? 0xffffffff : le(e + 24, 4);
                        secondaries--;
                    } else if (e[0] == 0xc1 && secondaries) {
                        for (int k = 0; k < 15 && n < length && n < 63; k++)
                            name[n++] = lower(le(e + 2 + 2 * k, 2));
                        if (!--secondaries) {
                            name[n] = 0;
                            if (n == length && name_is(name, want)) {
                                *out = f;
                                return 1;
                            }
                        }
                    } else {
                        secondaries = 0;
                    }
                    continue;
                }
                if (e[0] == 0xe5) {
                    n = 0;
                    continue;
                }
                if (e[11] == 0x0f) {                    /* a piece of a long name, last piece first */
                    static const uint8_t at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
                    int base = ((e[0] & 0x1f) - 1) * 13;
                    if (e[0] & 0x40) {
                        for (int k = 0; k < 64; k++)
                            name[k] = 0;
                        n = 1;
                        checksum = e[13];
                    }
                    if (e[13] != checksum)
                        n = 0;
                    for (int k = 0; k < 13 && base >= 0 && base + k < 63; k++) {
                        uint32_t ch = le(e + at[k], 2);
                        if (ch && ch != 0xffff)
                            name[base + k] = lower(ch);
                    }
                    continue;
                }
                if (n) {                                /* a long name left over from something else? */
                    uint8_t sum = 0;
                    for (int k = 0; k < 11; k++)
                        sum = (uint8_t)((sum >> 1 | sum << 7) + e[k]);
                    if (sum != checksum)
                        n = 0;
                }
                if (!n) {                               /* only a short name: NAME    EXT */
                    int m = 0;
                    for (int k = 0; k < 8 && e[k] != ' '; k++)
                        name[m++] = lower(e[k]);
                    if (e[8] != ' ')
                        name[m++] = '.';
                    for (int k = 8; k < 11 && e[k] != ' '; k++)
                        name[m++] = lower(e[k]);
                    name[m] = 0;
                }
                n = 0;
                if (!(e[11] & 0x08) && name_is(name, want)) {
                    out->directory = (e[11] & 0x10) != 0;
                    out->contiguous = 0;
                    out->cluster = le(e + 20, 2) << 16 | le(e + 26, 2);
                    out->size = out->valid = le(e + 28, 4);
                    return 1;
                }
            }
        }
        if (dir->contiguous) {
            if (left <= fs.cluster * SECTOR)
                return 0;
            left -= fs.cluster * SECTOR;
            c++;
        } else {
            c = next_cluster(c);
        }
    }
    return 0;
}

/* where the file's sectors are */
static int map(struct unit *u, const struct found *f, uint32_t sectors)
{
    struct extent *extent = u->extent;
    uint32_t c = f->cluster, done = 0;

    int extents = 0;
    if (f->contiguous && (c < 2 || (uint64_t)(c - 2) + (sectors + (uint64_t)fs.cluster - 1) / fs.cluster > fs.clusters))
        return 0;
    while (done < sectors) {
        if (c < 2 || c >= fs.clusters + 2)
            return 0;
        uint32_t at = sector_of(c), n = fs.cluster;
        if (f->contiguous)
            n = sectors - done;
        if (n > sectors - done)
            n = sectors - done;
        if (extents && extent[extents - 1].on_stick + extent[extents - 1].count == at) {
            extent[extents - 1].count += n;
        } else {
            if (extents == EXTENTS)
                return 0;
            extent[extents].in_file = done;
            extent[extents].on_stick = at;
            extent[extents].count = n;
            extents++;
        }
        done += n;
        if (done < sectors)
            c = next_cluster(c);
    }
    /* a chain that goes on past the file's end is not this file's, or runs in a circle */
    if (!f->contiguous) {
        uint32_t at = fs.fat + c / (SECTOR / 4);
        if (get(at, fat_sector))
            return 0;
        fat_at = at;
        if (le(fat_sector + 4 * (c % (SECTOR / 4)), 4) < (fs.exfat ? 0xfffffff8 : 0x0ffffff8) &&
            (le(fat_sector + 4 * (c % (SECTOR / 4)), 4) & 0x0fffffff) < 0x0ffffff8)
            return 0;
    }
    u->extents = extents;
    return 1;
}

/* the piece that holds this sector of the file */
static int piece(const struct unit *u, uint32_t lba)
{
    const struct extent *extent = u->extent;
    int low = 0, high = u->extents - 1;

    while (low < high) {
        int middle = (low + high + 1) / 2;
        if (extent[middle].in_file <= lba)
            low = middle;
        else
            high = middle - 1;
    }
    return low;
}

static int fixed_vhd_footer(const uint8_t *p)
{
    return same(p, "conectix") && p[60] == 0 && p[61] == 0 && p[62] == 0 && p[63] == 2;
}

/* does either file lie on sectors of the other: the same file named twice, or a damaged file system */
static int shares(const struct unit *a, const struct unit *b)
{
    for (int i = 0; i < a->extents; i++)
        for (int j = 0; j < b->extents; j++)
            if (a->extent[i].on_stick < b->extent[j].on_stick + b->extent[j].count &&
                b->extent[j].on_stick < a->extent[i].on_stick + a->extent[i].count)
                return 1;
    return 0;
}

/* does the file just mapped into this slot share sectors with a file another slot holds */
static int overlaps(int slot)
{
    for (int i = 0; i < H6_STICK_SLOTS; i++)
        if (i != slot && units[i].sectors && shares(&units[slot], &units[i]))
            return 1;
    return 0;
}

/* sector lba of a unit's file as it is on the stick now, past the cache: 0, or -1 */
static int file_sector(const struct unit *u, uint32_t lba, uint8_t *to)
{
    int p = piece(u, lba);
    return stick(u->extent[p].on_stick + (lba - u->extent[p].in_file), 1, to, 0);
}

/* nothing but zeros where anything with content would have something: a new drive, to be partitioned */
static int blank(const struct unit *u, uint32_t sectors)
{
    uint32_t most = sectors < H6_STICK_BLANK_SECTORS ? sectors : H6_STICK_BLANK_SECTORS;

    if (sectors < H6_STICK_BLANK_LEAST)
        return 0;
    /* read into the first window, which holds nothing after this */
    window[0].count = 0;
    for (uint32_t lba = 0; lba < most;) {
        int p = piece(u, lba);
        uint32_t in = lba - u->extent[p].in_file, n = u->extent[p].count - in;
        if (n > WINDOW)
            n = WINDOW;
        if (n > most - lba)
            n = most - lba;
        if (stick(u->extent[p].on_stick + in, n, window[0].data, 0))
            return 0;
        for (uint32_t i = 0; i < n * SECTOR; i++)
            if (window[0].data[i])
                return 0;
        lba += n;
    }
    return 1;
}

/* is the file one formatted partition with no rigid disk block? Its size, or 0; its first sector is in sector */
static uint32_t bare_partition(struct unit *u, uint32_t sectors)
{
    if (!h6_bare_dos(sector))
        return 0;
    for (int i = 0; i < 4; i++)
        u->dos[i] = sector[i];
    for (int i = 0; i < H6_BARE_SIZES; i++) {
        uint32_t size = h6_bare_size(sectors, i);
        if (size && !file_sector(u, h6_bare_root(size), sector) && h6_bare_is_root(sector))
            return size;
    }
    return 0;
}

/*
 * The sectors the Amiga sees before such a partition: 0 the rigid disk block, 1 the partition's, the rest zeros. A
 * cylinder is one head of as many sectors, up to H6_BARE_FRONT, as go into the partition's size without a rest: the file
 * system finds its root block by the size, so that has to be the one it was formatted with
 */
static void bare_block(int unit, uint32_t lba, uint8_t *to)
{
    const struct unit *u = &units[unit];
    /* not DH0 or DH1, which the other drive's own partitions are likely to be called */
    struct h6_drive d = { .heads = 1, .track = H6_BARE_FRONT, .partition = 1, .name = { 'H', 'F', (char)('0' + unit), 0 } };

    for (int i = 0; i < SECTOR; i++)
        to[i] = 0;
    while (u->bare % d.track)
        d.track /= 2;
    d.low = H6_BARE_FRONT / d.track;
    d.high = d.low + u->bare / d.track - 1;
    for (int i = 0; i < 4; i++)
        d.dos[i] = u->dos[i];
    h6_drive_table(to, lba, &d);
}

/* take a file as a unit's drive: its size in sectors, or 0 */
static uint32_t take(int unit, const struct found *f)
{
    struct unit *u = &units[unit];
    struct found file = *f;

    /* all of it must have been written: beyond that point exFAT counts the content as zeros */
    if (file.size == 0xffffffff || file.size < 1024 || file.size % SECTOR || file.valid != file.size)
        return 0;
    uint32_t sectors = file.size / SECTOR;
    if (!map(u, &file, sectors) || overlaps(unit))
        return 0;
    u->length = sectors;

    /* a fixed VHD is the drive and a footer; anything else must be the drive itself, with its rigid disk block, or a
     * blank one that has none yet, or one formatted partition */
    if (file_sector(u, sectors - 1, sector))
        return 0;
    if (fixed_vhd_footer(sector))
        sectors--;
    else if (same(sector, "conectix"))
        return 0;                   /* a footer of another kind: a sparse VHD's sectors are not the drive's */
    if (file_sector(u, 0, sector) || same(sector, "conectix"))
        return 0;
    int rdb = 0;
    for (uint32_t s = 0; s < 16 && s < sectors; s++)
        if (!file_sector(u, s, sector))
            rdb |= same(sector, "RDSK");
    if (!rdb && sectors == u->length && !file_sector(u, 0, sector) && (u->bare = bare_partition(u, sectors)) != 0)
        /* in whole cylinders of the drive's own, 16 heads of 63: some of them are all that ide_h6.c tells of */
        sectors = (H6_BARE_FRONT + u->bare + 1007) / 1008 * 1008;
    else if (!rdb && !blank(u, sectors))
        return 0;
    u->sectors = sectors;
    return sectors;
}

static void forget(int unit)
{
    units[unit].sectors = units[unit].bare = 0;
    units[unit].extents = 0;
    for (int i = 0; i < WINDOWS; i++)
        if (window[i].unit == unit)
            window[i].count = 0;
}

void h6_stick_close(void)
{
    for (int i = 0; i < H6_STICK_SLOTS; i++)
        forget(i);
}

static int start(int unit, stick_raw_t raw)
{
    stick = raw;
    forget(unit);
    forget(H6_STICK_SIDE(unit));
    fat_at = 0;
    return find_volume();
}

static const char *home = "";

void h6_stick_set_home(const char *folder)
{
    home = folder;
}

uint32_t h6_stick_open(stick_raw_t raw)
{
    static const char *const names[] = { "drive.hdf", "drive.vhd" };
    struct found root = { 0 }, dir, file;

    if (!start(0, raw))
        return 0;
    root.cluster = fs.root;
    const char *h = home[0] ? home : "baremetal";
    for (dir = root; *h;) {
        char part[256];
        uint32_t m = 0;
        while (h[m] && h[m] != '/' && m < sizeof part - 1) {
            part[m] = h[m];
            m++;
        }
        part[m] = 0;
        struct found next;
        if (!look(&dir, part, &next) || !next.directory)
            return 0;
        dir = next;
        h += m + (h[m] == '/');
    }

    for (int i = 0; i < 2; i++) {
        if (!look(&dir, names[i], &file) || file.directory)
            continue;
        uint32_t sectors = take(0, &file);
        if (sectors)
            return sectors;
    }
    return 0;
}

uint32_t h6_stick_open_entry(int unit, stick_raw_t raw, const share_entry_t *entry)
{
    struct found file = { 0 };

    if (unit < 0 || unit >= H6_STICK_DRIVES || !start(unit, raw) || entry->directory)
        return 0;
    file.cluster = entry->cluster;
    file.contiguous = entry->contiguous;
    /* a size of 4 GB or more is refused by take() */
    file.size = entry->size >= 0xffffffff ? 0xffffffff : (uint32_t)entry->size;
    file.valid = entry->valid >= 0xffffffff ? 0xffffffff : (uint32_t)entry->valid;
    return take(unit, &file);
}

uint32_t h6_stick_file_open(int slot, stick_raw_t raw, const share_entry_t *entry)
{
    struct found file = { 0 };

    if (slot < 0 || slot >= H6_STICK_SLOTS)
        return 0;
    stick = raw;
    forget(slot);
    fat_at = 0;
    if (!find_volume() || entry->directory || entry->size >= 0xffffffffu || entry->size < SECTOR ||
        entry->size % SECTOR || entry->valid != entry->size)
        return 0;
    file.cluster = entry->cluster;
    file.contiguous = entry->contiguous;
    file.size = file.valid = (uint32_t)entry->size;
    uint32_t sectors = file.size / SECTOR;
    if (!map(&units[slot], &file, sectors) || overlaps(slot))
        return 0;
    units[slot].sectors = units[slot].length = sectors;
    return sectors;
}

void h6_stick_file_close(int slot)
{
    if (slot >= 0 && slot < H6_STICK_SLOTS)
        forget(slot);
}

static void copy(uint8_t *to, const uint8_t *from, uint32_t n)
{
    while (n--)
        *to++ = *from++;
}

static int read_sector(int unit, uint32_t lba, uint8_t *to)
{
    const struct extent *extent = units[unit].extent;
    int oldest = 0;

    for (int i = 0; i < WINDOWS; i++) {
        if (window[i].unit == unit && lba - window[i].first < window[i].count) {
            window[i].used = ++ticks;
            copy(to, window[i].data + (lba - window[i].first) * SECTOR, SECTOR);
            return 0;
        }
        if (window[i].used < window[oldest].used)
            oldest = i;
    }

    int p = piece(&units[unit], lba);
    uint32_t in = lba - extent[p].in_file, n = extent[p].count - in;
    if (n > WINDOW)
        n = WINDOW;
    window[oldest].count = 0;
    if (stick(extent[p].on_stick + in, n, window[oldest].data, 0))
        return -1;
    window[oldest].unit = unit;
    window[oldest].first = lba;
    window[oldest].count = n;
    window[oldest].used = ++ticks;
    copy(to, window[oldest].data, SECTOR);
    return 0;
}

/* count sectors of a slot's file from lba, which lie within it */
static int slot_rw(int unit, uint32_t lba, uint32_t count, uint8_t *data, int write)
{
    const struct extent *extent = units[unit].extent;

    if (!write) {
        for (uint32_t i = 0; i < count; i++)
            if (read_sector(unit, lba + i, data + i * SECTOR))
                return -1;
        return 0;
    }

    while (count) {
        int p = piece(&units[unit], lba);
        uint32_t in = lba - extent[p].in_file, n = extent[p].count - in;
        if (n > count)
            n = count;
        int failed = stick(extent[p].on_stick + in, n, data, 1);
        /* what is held of these sectors is brought up to date, or dropped if it is not known what the stick has */
        for (int w = 0; w < WINDOWS; w++)
            for (uint32_t i = 0; i < n; i++)
                if (window[w].unit == unit && lba + i - window[w].first < window[w].count) {
                    if (failed)
                        window[w].count = 0;
                    else
                        copy(window[w].data + (lba + i - window[w].first) * SECTOR, data + i * SECTOR, SECTOR);
                }
        if (failed)
            return -1;
        lba += n;
        data += n * SECTOR;
        count -= n;
    }
    return 0;
}

int h6_stick_rw(int unit, uint32_t lba, uint32_t count, uint8_t *data, int write)
{
    if (unit < 0 || unit >= H6_STICK_DRIVES || lba >= units[unit].sectors || count > units[unit].sectors - lba)
        return -1;
    uint32_t bare = units[unit].bare;
    if (!bare)
        return slot_rw(unit, lba, count, data, write);
    /* what is around the partition is not in the file: it cannot be written */
    if (lba >= H6_BARE_FRONT && lba - H6_BARE_FRONT < bare && count <= bare - (lba - H6_BARE_FRONT))
        return slot_rw(unit, lba - H6_BARE_FRONT, count, data, write);
    if (write)
        return -1;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t at = lba + i;
        if (at < H6_BARE_FRONT || at - H6_BARE_FRONT >= bare)
            bare_block(unit, at, data + i * SECTOR);
        else if (read_sector(unit, at - H6_BARE_FRONT, data + i * SECTOR))
            return -1;
    }
    return 0;
}

int h6_stick_file_rw(int slot, uint32_t lba, uint32_t count, void *data, int write)
{
    if (slot < 0 || slot >= H6_STICK_SLOTS || !units[slot].sectors || lba >= units[slot].length ||
        count > units[slot].length - lba)
        return -1;
    return slot_rw(slot, lba, count, data, write);
}
