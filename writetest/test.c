/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Test h6/write_h6.c on a PC. The volumes are made by mkfs.fat and mkfs.exfat, partition tables by sfdisk, FAT32
 * folders and files by mtools. A checker of our own reads the whole tree after each change (every cluster used once and
 * marked, nothing else changed), share_h6.c reads the new file back, and fsck looks at the result. Power cuts are
 * made after every sector written. Run by run.sh, in the output folder.
 */

#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "share_h6.h"
#include "write_h6.h"

static uint8_t *disk, *kept;
static uint32_t disk_sectors, base, length;     /* length: of the volume */
static int exfat, sparse;
static uint32_t written, limit, outside, calls, fail_at;
static int checks, failures;
static char label[100];

#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL %s:%d [%s]: %s\n", __FILE__, __LINE__, label, #x); \
                      if (failures > 30) exit(1); } } while (0)

static int raw(uint32_t lba, uint32_t count, void *data, int write)
{
    calls++;
    if (fail_at && calls >= fail_at)
        return -1;
    if (!count || lba >= disk_sectors || count > disk_sectors - lba)
        return -1;
    if (!write) {
        memcpy(data, disk + (size_t)lba * 512, (size_t)count * 512);
        return 0;
    }
    if (lba < base || lba + count > base + length)
        outside++;
    for (uint32_t i = 0; i < count; i++) {
        if (written >= limit)
            return -1;                          /* the power went */
        /* a sparse image stays sparse */
        if (!sparse || memcmp(disk + (size_t)(lba + i) * 512, (uint8_t *)data + 512 * i, 512))
            memcpy(disk + (size_t)(lba + i) * 512, (uint8_t *)data + 512 * i, 512);
        written++;
    }
    return 0;
}

static int reader(uint32_t lba, uint32_t count, void *data)
{
    return raw(lba, count, data, 0);
}

static void sh(const char *format, ...)
{
    char command[2000];
    va_list a;
    va_start(a, format);
    vsnprintf(command, sizeof command, format, a);
    va_end(a);
    if (system(command)) {
        printf("command failed: %s\n", command);
        exit(2);
    }
}

static uint32_t le(const uint8_t *p, int n)
{
    uint32_t v = 0;
    while (n--)
        v = v << 8 | p[n];
    return v;
}

static void put(uint8_t *p, uint64_t v, int n)
{
    while (n--) {
        *p++ = (uint8_t)v;
        v >>= 8;
    }
}

/* ---- our own reading of a volume ---- */

static struct {
    uint32_t fat, fatsize, nfats, heap, clusters, root, per, bitmap;
} g;

static uint8_t *sec(uint32_t s)
{
    return disk + (size_t)(base + s) * 512;
}

static uint8_t *clus(uint32_t c)
{
    return sec(g.heap + (c - 2) * g.per);
}

static uint32_t fat(uint32_t k, uint32_t c)
{
    uint32_t v = le(sec(g.fat + k * g.fatsize) + 4 * c, 4);
    return exfat ? v : v & 0x0fffffff;
}

static void set_fat(uint32_t c, uint32_t v)
{
    for (uint32_t k = 0; k < g.nfats; k++)
        put(sec(g.fat + k * g.fatsize) + 4 * c, v, 4);
}

static void geometry(void)
{
    uint8_t *b = sec(0);
    if (exfat) {
        g.fat = le(b + 80, 4);
        g.fatsize = le(b + 84, 4);
        g.nfats = 1;
        g.heap = le(b + 88, 4);
        g.clusters = le(b + 92, 4);
        g.root = le(b + 96, 4);
        g.per = 1u << b[109];
    } else {
        g.fat = le(b + 14, 2);
        g.nfats = b[16];
        g.fatsize = le(b + 36, 4);
        g.heap = g.fat + g.nfats * g.fatsize;
        g.per = b[13];
        g.clusters = (le(b + 32, 4) - g.heap) / g.per;
        g.root = le(b + 44, 4);
    }
}

typedef struct {
    char path[300];
    uint32_t size, attr, first;
    uint64_t hash;
} file_t;

#define FILES 1500

typedef struct {
    file_t f[FILES];
    int n;
    int errors, lost, differ, orphans, badsets, wrongfree;
} state_t;

static uint8_t *used;
static state_t *cur;

static void bad(const char *what, const char *path)
{
    cur->errors++;
    if (getenv("WT_VERBOSE"))
        printf("  checker: %s %s\n", what, path);
}

static uint64_t hash_more(uint64_t h, const uint8_t *p, uint32_t n)
{
    while (n--)
        h = (h ^ *p++) * 1099511628211ull;
    return h;
}

/* the clusters of a chain, marking them used */
static uint32_t chain(uint32_t first, uint32_t count, int contiguous, uint32_t *to, uint32_t most, const char *path)
{
    uint32_t c = first, n = 0;
    for (;;) {
        if (c < 2 || c >= g.clusters + 2) {
            bad("chain leaves the volume", path);
            return n;
        }
        if (used[c]++) {
            bad("cluster used twice", path);
            return n;
        }
        if (n == most) {
            bad("chain too long", path);
            return n;
        }
        to[n++] = c;
        if (contiguous) {
            if (n == count)
                return n;
            c++;
        } else {
            c = fat(0, c);
            if (c >= (exfat ? 0xfffffff8 : 0x0ffffff8))
                return n;
        }
    }
}

static void walk(uint32_t first, uint32_t count, int contiguous, const char *path);

static void file_found(const char *path, uint32_t first, uint32_t size, int contiguous, uint32_t attr)
{
    static uint32_t list[300000];
    uint32_t bytes = g.per * 512, need = (uint32_t)(((uint64_t)size + bytes - 1) / bytes), n = 0;

    if (!need && first)
        bad("empty file with a cluster", path);
    if (need)
        n = chain(first, need, contiguous, list, 300000, path);
    if (n != need)
        bad("size and chain disagree", path);
    if (cur->n == FILES) {
        bad("too many files", path);
        return;
    }
    file_t *f = &cur->f[cur->n++];
    snprintf(f->path, sizeof f->path, "%s", path);
    f->size = size;
    f->attr = attr;
    f->first = first;
    f->hash = 14695981039346656037ull;
    for (uint32_t i = 0; i < n && size > i * bytes; i++)
        f->hash = hash_more(f->hash, clus(list[i]), size - i * bytes < bytes ? size - i * bytes : bytes);
}

static void walk(uint32_t first, uint32_t count, int contiguous, const char *path)
{
    static const int place[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    uint32_t *list = malloc(4096 * 4);
    uint32_t n = chain(first, count, contiguous, list, 4096, path), bytes = g.per * 512;
    uint8_t *d = malloc((size_t)n * bytes + 32);
    char lname[300] = "", full[600];
    int expect = -1, pieces = 0;
    uint8_t sum = 0;

    for (uint32_t i = 0; i < n; i++)
        memcpy(d + (size_t)i * bytes, clus(list[i]), bytes);
    uint32_t slots = n * bytes / 32;
    for (uint32_t k = 0; k < slots; k++) {
        uint8_t *e = d + 32 * k;
        if (!e[0])
            break;
        if (exfat) {
            if (e[0] == 0x81 || e[0] == 0x82) {
                static uint32_t sys[70000];
                uint32_t size = le(e + 24, 4);
                chain(le(e + 20, 4), 0, 0, sys, 70000, "system");
                if (e[0] == 0x81)
                    g.bitmap = le(e + 20, 4);
                (void)size;
                continue;
            }
            if (e[0] != 0x85) {
                if ((e[0] & 0xc0) == 0xc0)
                    cur->orphans++;
                continue;
            }
            int more = e[1];
            uint16_t s = 0, hash = 0;
            if (more < 2 || k + more >= slots) {
                cur->badsets++;
                continue;
            }
            for (int i = 0; i < 32 * (more + 1); i++)
                if (i != 2 && i != 3)
                    s = (uint16_t)((s >> 1 | s << 15) + e[i]);
            if (s != le(e + 2, 2) || e[32] != 0xc0) {
                cur->badsets++;
                continue;
            }
            int len = e[35];
            char name[300];
            for (int i = 0; i < len; i++) {
                uint32_t u = le(e + 64 + 32 * (i / 15) + 2 + 2 * (i % 15), 2);
                uint32_t up = u >= 'a' && u <= 'z' ? u - 32 : u;
                hash = (uint16_t)((hash >> 1 | hash << 15) + (up & 255));
                hash = (uint16_t)((hash >> 1 | hash << 15) + (up >> 8));
                name[i] = u < 128 ? (char)u : '?';
            }
            name[len] = 0;
            if (hash != le(e + 36, 2))
                bad("name hash", name);
            snprintf(full, sizeof full, "%s/%s", path, name);
            uint32_t size = le(e + 56, 4), c = le(e + 52, 4);
            if (le(e + 40, 4) > size)
                bad("valid length", full);
            if (e[4] & 0x10)
                walk(c, size / bytes, (e[33] & 2) != 0, full);
            else
                file_found(full, c, size, (e[33] & 2) != 0, e[4]);
            k += more;
            continue;
        }
        if (e[0] == 0xe5) {
            if (expect >= 0)
                cur->orphans++;
            expect = -1;
            continue;
        }
        if (e[11] == 0x0f) {
            if (e[0] & 0x40) {
                if (expect >= 0)
                    cur->orphans++;
                expect = pieces = e[0] & 0x1f;
                sum = e[13];
                memset(lname, 0, sizeof lname);
            }
            if ((e[0] & 0x1f) != expect || e[13] != sum) {
                cur->orphans++;
                expect = -1;
                continue;
            }
            for (int i = 0; i < 13; i++) {
                uint32_t u = le(e + place[i], 2);
                if (u && u != 0xffff && (expect - 1) * 13 + i < 299)
                    lname[(expect - 1) * 13 + i] = u < 128 ? (char)u : '?';
            }
            expect--;
            continue;
        }
        if (e[11] & 8) {
            expect = -1;
            continue;
        }
        uint8_t s = 0;
        for (int i = 0; i < 11; i++)
            s = (uint8_t)((s >> 1 | s << 7) + e[i]);
        char name[300];
        if (!expect && s == sum) {
            strcpy(name, lname);
        } else {
            if (expect >= 0)
                cur->orphans++;
            int m = 0;
            for (int i = 0; i < 8 && e[i] != ' '; i++)         /* byte 12: shown in small letters */
                name[m++] = (char)(e[12] & 0x08 ? tolower(e[i]) : e[i]);
            if (e[8] != ' ')
                name[m++] = '.';
            for (int i = 8; i < 11 && e[i] != ' '; i++)
                name[m++] = (char)(e[12] & 0x10 ? tolower(e[i]) : e[i]);
            name[m] = 0;
        }
        expect = -1;
        (void)pieces;
        if (!strcmp(name, ".") || !strcmp(name, ".."))
            continue;
        snprintf(full, sizeof full, "%s/%s", path, name);
        uint32_t c = le(e + 20, 2) << 16 | le(e + 26, 2);
        if (e[11] & 0x10)
            walk(c, 0, 0, full);
        else
            file_found(full, c, le(e + 28, 4), 0, e[11]);
    }
    free(d);
    free(list);
}

static void check(state_t *s)
{
    memset(s, 0, sizeof *s);
    cur = s;
    geometry();
    used = calloc(g.clusters + 2, 1);
    g.bitmap = 0;
    walk(g.root, 0, 0, "");
    if (exfat) {
        for (uint32_t c = 2; c < g.clusters + 2; c++) {
            int bit = clus(g.bitmap)[(c - 2) / 8] >> ((c - 2) % 8) & 1;     /* the bitmap is one run */
            if (used[c] && !bit)
                bad("used but marked free", "");
            if (!used[c] && bit)
                s->lost++;
        }
    } else {
        uint32_t empty = 0;
        for (uint32_t c = 2; c < g.clusters + 2; c++) {
            if (used[c] && !fat(0, c))
                bad("used but free", "");
            if (!used[c] && fat(0, c))
                s->lost++;
            if (!fat(0, c))
                empty++;
            for (uint32_t k = 1; k < g.nfats; k++)
                if (fat(k, c) != fat(0, c))
                    s->differ++;
        }
        uint32_t said = le(sec(1) + 488, 4);
        if (said != 0xffffffff && said != empty)
            s->wrongfree++;
    }
    free(used);
}

static void expect_clean(const state_t *s)
{
    CHECK(!s->errors);
    CHECK(!s->lost);
    CHECK(!s->differ);
    CHECK(!s->orphans);
    CHECK(!s->badsets);
    CHECK(!s->wrongfree);
}

static const file_t *lookup(const state_t *s, const char *path)
{
    for (int i = 0; i < s->n; i++)
        if (!strcasecmp(s->f[i].path + 1, path))
            return &s->f[i];
    return 0;
}

/* every file but `path` is the same in both */
static int others_same(const state_t *a, const state_t *b, const char *path)
{
    int na = 0, nb = 0;
    for (int i = 0; i < a->n; i++) {
        if (path && !strcasecmp(a->f[i].path + 1, path))
            continue;
        na++;
        const file_t *f = 0;
        for (int k = 0; k < b->n && !f; k++)
            if (!strcmp(b->f[k].path, a->f[i].path))
                f = &b->f[k];
        if (!f || f->size != a->f[i].size || f->hash != a->f[i].hash || f->attr != a->f[i].attr ||
            f->first != a->f[i].first)
            return 0;
    }
    for (int i = 0; i < b->n; i++)
        if (!path || strcasecmp(b->f[i].path + 1, path))
            nb++;
    return na == nb;
}

/* ---- the volumes ---- */

static void save_file(const char *name, const uint8_t *p, size_t n)
{
    FILE *f = fopen(name, "wb");
    if (!f || fwrite(p, 1, n, f) != n || fclose(f))
        exit(2);
}

static void load(const char *name)
{
    FILE *f = fopen(name, "rb");
    if (!f)
        exit(2);
    fseek(f, 0, SEEK_END);
    size_t n = (size_t)ftell(f);
    rewind(f);
    free(disk);
    disk = malloc(n);
    if (!disk || fread(disk, 1, n, f) != n)
        exit(2);
    fclose(f);
    disk_sectors = (uint32_t)(n / 512);
}

/* FAT32 by mtools: needs the volume on its own in vol.img */
static void volume_out(void)
{
    save_file("vol.img", disk + (size_t)base * 512, (size_t)length * 512);
}

static void fsck(void)
{
    volume_out();
    char command[200];
    snprintf(command, sizeof command, "%s -n vol.img >fsck.log 2>&1", exfat ? "fsck.exfat" : "fsck.fat");
    int r = system(command);
    CHECK(r == 0);
    if (r)
        sh("cat fsck.log");
}

/* ---- making things on exFAT, where mtools cannot ---- */

static int bit(uint32_t c)
{
    return clus(g.bitmap)[(c - 2) / 8] >> ((c - 2) % 8) & 1;
}

/* n clusters, `step` apart; chained in the table if asked */
static uint32_t x_alloc(uint32_t n, uint32_t step, int chained)
{
    uint32_t c, i;
    for (c = 2; c + (n - 1) * step < g.clusters + 2; c++) {
        for (i = 0; i < n && !bit(c + i * step); i++)
            ;
        if (i == n)
            break;
    }
    for (i = 0; i < n; i++) {
        uint32_t x = c + i * step;
        clus(g.bitmap)[(x - 2) / 8] |= (uint8_t)(1 << (x - 2) % 8);
        set_fat(x, chained ? (i + 1 < n ? x + step : 0xffffffff) : 0);
        memset(clus(x), 0, g.per * 512);
    }
    return c;
}

typedef struct {
    uint32_t first, step, n;
} xdir_t;

static uint8_t *x_slot(xdir_t d, uint32_t k)
{
    uint32_t per = g.per * 16, c = d.first;
    if (!d.n) {                                     /* the root: by the table */
        for (uint32_t i = 0; i < k / per; i++)
            c = fat(0, c);
    } else {
        c += k / per * d.step;
    }
    return clus(c) + 32 * (k % per);
}

static void x_set(xdir_t d, uint32_t k, const char *name, int attr, uint32_t first, uint32_t size, int contiguous)
{
    int n = (int)strlen(name), names = (n + 14) / 15;
    uint8_t set[20 * 32] = { 0 };
    uint16_t sum = 0, hash = 0;

    set[0] = 0x85;
    set[1] = (uint8_t)(1 + names);
    set[4] = (uint8_t)attr;
    put(set + 8, 0x58210000, 4);
    put(set + 12, 0x58210000, 4);
    put(set + 16, 0x58210000, 4);
    set[32] = 0xc0;
    set[33] = (uint8_t)(contiguous ? 3 : 1);
    set[35] = (uint8_t)n;
    for (int i = 0; i < n; i++) {
        int up = name[i] >= 'a' && name[i] <= 'z' ? name[i] - 32 : name[i];
        hash = (uint16_t)((hash >> 1 | hash << 15) + up);
        hash = (uint16_t)(hash >> 1 | hash << 15);
        set[64 + 32 * (i / 15)] = 0xc1;
        set[64 + 32 * (i / 15) + 2 + 2 * (i % 15)] = (uint8_t)name[i];
    }
    put(set + 36, hash, 2);
    put(set + 40, size, 8);
    put(set + 52, first, 4);
    put(set + 56, size, 8);
    for (int i = 0; i < 32 * (2 + names); i++)
        if (i != 2 && i != 3)
            sum = (uint16_t)((sum >> 1 | sum << 15) + set[i]);
    put(set + 2, sum, 2);
    for (int i = 0; i < 2 + names; i++)
        memcpy(x_slot(d, k + i), set + 32 * i, 32);
}

static uint32_t x_end(xdir_t d)
{
    uint32_t k = 0;
    while (x_slot(d, k)[0])
        k++;
    return k;
}

static void x_file(xdir_t d, const char *name, int attr, uint32_t size, int contiguous, uint32_t k)
{
    uint32_t bytes = g.per * 512, n = (size + bytes - 1) / bytes;
    uint32_t first = n ? x_alloc(n, 1, !contiguous) : 0;
    for (uint32_t i = 0; i < size; i++)
        clus(first + i / bytes)[i % bytes] = (uint8_t)(i * 11 + size);
    x_set(d, k, name, attr, first, size, contiguous);
}

static xdir_t x_mkdir(xdir_t parent, const char *name, uint32_t n, uint32_t step, int contiguous)
{
    xdir_t d = { 0, contiguous ? 1 : step, n };
    d.first = x_alloc(n, d.step, !contiguous);
    x_set(parent, x_end(parent), name, 0x10, d.first, n * g.per * 512, contiguous);
    return d;
}

static xdir_t configs;          /* exFAT: baremetal/configs */

/*
 * A stick: layout 0 the whole of it, 1 MBR, 2 GPT; `per` sectors a cluster; folder `shape`: exFAT only, how configs
 * is kept: 0 one cluster, 1 three in one piece, 2 three scattered
 */
static void make(int ex, uint32_t per, int layout, int shape)
{
    uint32_t sectors = 131072;                  /* 64 MB */

    exfat = ex;
    snprintf(label, sizeof label, "%s %u sectors/cluster, layout %d, shape %d", ex ? "exFAT" : "FAT32", per, layout,
             shape);
    sh("rm -f vol.img disk.img && truncate -s %u vol.img", sectors * 512);
    if (ex)
        sh("mkfs.exfat -q -c %u vol.img >mkfs.log 2>&1 || mkfs.exfat -c %u vol.img >mkfs.log 2>&1", per * 512,
           per * 512);
    else
        sh("mkfs.fat -F 32 -s %u -n TESTSTICK vol.img >mkfs.log 2>&1", per);

    if (!ex) {
        sh("mmd -i vol.img ::/baremetal ::/baremetal/configs");
        sh("printf 'keep me, keep me\\n' >other.txt && mcopy -i vol.img other.txt ::/baremetal/other.txt");
        sh("head -c 70000 /dev/urandom >big.bin && mcopy -i vol.img big.bin '::/A file in the root.bin'");
    }
    length = sectors;
    base = 0;
    if (layout) {
        sh("truncate -s %u disk.img", (sectors + 4096) * 512);
        sh("printf 'label: %s\\nstart=2048, size=%u%s\\n' | sfdisk -q disk.img >sfdisk.log 2>&1",
           layout == 1 ? "dos" : "gpt", sectors, layout == 1 ? (ex ? ", type=7" : ", type=c") : "");
        sh("dd if=vol.img of=disk.img bs=512 seek=2048 conv=notrunc status=none");
        load("disk.img");
        base = 2048;
    } else {
        load("vol.img");
    }
    if (ex) {
        geometry();
        g.bitmap = 0;
        xdir_t root = { g.root, 1, 0 };
        for (uint32_t k = 0; k < g.per * 16; k++)
            if (x_slot(root, k)[0] == 0x81)
                g.bitmap = le(x_slot(root, k) + 20, 4);
        xdir_t metal = x_mkdir(root, "baremetal", per == 1 ? 2 : 1, 1, 0);
        configs = x_mkdir(metal, "configs", shape ? 3 : 1, shape == 2 ? 3 : 1, shape == 1);
        x_file(metal, "other.txt", 0x20, 17, 1, x_end(metal));
        x_file(root, "A file in the root.bin", 0x20, 70000, 0, x_end(root));
    }
    free(kept);
    kept = malloc((size_t)disk_sectors * 512);
}

/* ---- the tests ---- */

static uint8_t content[H6_WRITE_MOST];
static state_t before, after;
static char err[80];

static void fill(uint32_t size, int k)
{
    for (uint32_t i = 0; i < size && i < sizeof content; i++)
        content[i] = (uint8_t)(i * 7 + (i >> 8) * 3 + k * 31 + 1);
}

static int save(const char *path, uint32_t size)
{
    written = 0;
    limit = ~0u;
    calls = 0;
    err[0] = 0;
    return h6_write_file(raw, path, content, size, err, sizeof err);
}

static int read_back(const char *path, uint32_t size)
{
    share_entry_t e;
    static uint8_t got[H6_WRITE_MOST + 1];
    if (share_open(reader) || share_lookup(0, path, &e) != 1 || e.size != size)
        return 0;
    if (share_read(&e, 0, got, sizeof got) != (int32_t)size)
        return 0;
    return !memcmp(got, content, size);
}

/* save, and look at everything */
static void good(const char *path, uint32_t size, int k)
{
    fill(size, k);
    check(&before);
    int r = save(path, size);
    if (r)
        printf("  [%s] %s: %s\n", label, path, err);
    CHECK(r == 0);
    CHECK(!outside);
    check(&after);
    expect_clean(&after);
    CHECK(others_same(&before, &after, path));
    CHECK(after.n == before.n + !lookup(&before, path));
    const file_t *f = lookup(&after, path);
    CHECK(f && f->size == size && f->hash == hash_more(14695981039346656037ull, content, size));
    CHECK(read_back(path, size));
}

/* must fail, having written nothing */
static void refused(const char *path, uint32_t size, const char *reason)
{
    memcpy(kept, disk, (size_t)disk_sectors * 512);
    fill(size, 9);
    int r = save(path, size);
    CHECK(r == -1);
    CHECK(!written);
    if (!strstr(err, reason)) {
        printf("  [%s] wanted \"%s\", got \"%s\" (%s)\n", label, reason, err, path);
        CHECK(0);
    }
    CHECK(!memcmp(kept, disk, (size_t)disk_sectors * 512));
}

static int erase(const char *path)
{
    written = 0;
    limit = ~0u;
    calls = 0;
    err[0] = 0;
    return h6_delete_file(raw, path, err, sizeof err);
}

static int gone(const char *path)
{
    share_entry_t e;
    return !share_open(reader) && share_lookup(0, path, &e) == 0;
}

/* delete, and look at everything */
static void deleted(const char *path)
{
    check(&before);
    CHECK(lookup(&before, path));
    int r = erase(path);
    if (r)
        printf("  [%s] delete %s: %s\n", label, path, err);
    CHECK(r == 0);
    CHECK(!outside);
    check(&after);
    expect_clean(&after);
    CHECK(others_same(&before, &after, path));
    CHECK(after.n == before.n - 1 && !lookup(&after, path));
    CHECK(gone(path));
}

static void delete_refused(const char *path, const char *reason)
{
    memcpy(kept, disk, (size_t)disk_sectors * 512);
    CHECK(erase(path) == -1);
    CHECK(!written);
    if (!strstr(err, reason)) {
        printf("  [%s] wanted \"%s\", got \"%s\" (delete %s)\n", label, reason, err, path);
        CHECK(0);
    }
    CHECK(!memcmp(kept, disk, (size_t)disk_sectors * 512));
}

/*
 * The power goes after each sector of a delete: the file is there and whole, or gone; nothing else changes. orphans:
 * the entries lie in two sectors, and unused ones may stay behind
 */
static void cut_delete(const char *path)
{
    size_t bytes = (size_t)disk_sectors * 512;
    uint8_t *start = malloc(bytes);
    static state_t old, now;

    memcpy(start, disk, bytes);
    check(&old);
    const file_t *o = lookup(&old, path);
    CHECK(o);
    CHECK(erase(path) == 0);
    uint32_t total = written;

    for (uint32_t at = 0; at < total; at++) {
        memcpy(disk, start, bytes);
        written = 0;
        limit = at;
        int r = h6_delete_file(raw, path, err, sizeof err);
        CHECK(!outside);
        check(&now);
        CHECK(!now.errors && !now.badsets);
        CHECK(others_same(&old, &now, path));
        const file_t *f = lookup(&now, path);
        CHECK(!f || (f->size == o->size && f->hash == o->hash));
        CHECK(r == -1 || !f);
        CHECK(!(sec(0)[106] & 2) || !exfat);
    }
    memcpy(disk, start, bytes);
    CHECK(erase(path) == 0);
    free(start);
}

static void deletes(int ex)
{
    static const uint32_t per[] = { 1, 8, 64 };
    for (int i = 0; i < 3; i++) {
        make(ex, per[i], i, ex ? i : 0);
        const char *a = per[i] == 1 ? (ex ? "baremetal/a.cfg" : "a.cfg") : "baremetal/configs/My setup.cfg";
        good(a, 4096, 1);
        cut_delete(a);
        check(&after);
        expect_clean(&after);
        fsck();
        delete_refused(a, "no such file");
        good(a, 0, 2);
        cut_delete(a);
        good(a, 700, 3);
        /* found whatever the case */
        deleted(per[i] == 1 ? (ex ? "BAREMETAL/A.CFG" : "A.CFG") : "BareMetal/CONFIGS/my setup.CFG");
        deleted("baremetal/other.txt");
        delete_refused("baremetal", "is a folder");
        delete_refused("baremetal/configs", "is a folder");
        delete_refused("baremetal/nowhere/a.cfg", "no such folder");
        delete_refused("baremetal/", "no file name");
        deleted("A file in the root.bin");
        /* the room is used again */
        for (int k = 0; k < 40; k++) {
            good(a, 100 + k, k);
            deleted(a);
        }
        fsck();
    }
}

/* files made by others, sets over two sectors, read-only and large ones */
static void delete_foreign(int have_exfat)
{
    make(0, 1, 0, 0);
    volume_out();
    sh("head -c 3000 /dev/urandom >x.bin");
    sh("mcopy -i vol.img x.bin ::/baremetal/configs/SHORT.CFG");
    for (int i = 0; i < 6; i++)     /* some of these names lie across two clusters */
        sh("mcopy -i vol.img x.bin '::/baremetal/configs/A file with quite a long name, number %d.cfg'", i);
    sh("mcopy -i vol.img x.bin '::/baremetal/configs/Read only.cfg' && mattrib -i vol.img +r '::/baremetal/configs/Read only.cfg'");
    sh("head -c 200000 /dev/urandom >huge.bin && mcopy -i vol.img huge.bin ::/baremetal/configs/huge.cfg");
    load("vol.img");
    delete_refused("baremetal/configs/read only.cfg", "read-only");
    cut_delete("baremetal/configs/huge.cfg");       /* 391 clusters */
    check(&after);
    CHECK(!after.errors && !after.differ && !after.wrongfree);
    for (int i = 0; i < 6; i++) {
        char path[120];
        snprintf(path, sizeof path, "baremetal/configs/A file with quite a long name, number %d.cfg", i);
        cut_delete(path);
    }
    cut_delete("baremetal/configs/short.cfg");
    check(&after);
    CHECK(!after.errors && !after.lost && !after.orphans && !after.differ && !after.wrongfree);
    fsck();
    /* by its short name, the long one goes too */
    good("baremetal/configs/By either name.cfg", 10, 1);
    check(&before);
    CHECK(erase("baremetal/configs/BYEITH~1.CFG") == 0);
    check(&after);
    expect_clean(&after);
    CHECK(after.n == before.n - 1);
    fsck();

    if (!have_exfat)
        return;
    for (int scattered = 0; scattered < 2; scattered++) {
        make(1, scattered ? 1 : 2, 0, scattered ? 2 : 0);
        for (uint32_t k = 0; k < 15; k++)
            x_slot(configs, k)[0] = 0x05;
        x_file(configs, "Over two sectors.cfg", 0x20, 1500, 1, 15);
        x_file(configs, "ro", 0x21, 5, 1, 0);
        delete_refused("baremetal/configs/ro", "read-only");
        cut_delete("baremetal/configs/Over two sectors.cfg");
        check(&after);
        expect_clean(&after);
        fsck();
    }
}

/*
 * The power goes after each sector in turn. The file is then the old or the new one (or missing, if new); nothing else
 * has changed; at worst clusters are lost. straddle: an exFAT replacement over two sectors, where the file may be left
 * broken if the volume is left marked
 */
static void cut(const char *path, uint32_t size, int k, int straddle)
{
    size_t bytes = (size_t)disk_sectors * 512;
    uint8_t *start = malloc(bytes);
    static state_t old, now;

    memcpy(start, disk, bytes);
    check(&old);
    fill(size, k);
    CHECK(save(path, size) == 0);
    uint32_t total = written;
    uint64_t wanted = hash_more(14695981039346656037ull, content, size);
    const file_t *o = lookup(&old, path);

    for (uint32_t at = 0; at < total; at++) {
        memcpy(disk, start, bytes);
        fill(size, k);
        written = 0;
        limit = at;
        int r = h6_write_file(raw, path, content, size, err, sizeof err);
        CHECK(!outside);
        check(&now);
        CHECK(!now.errors);
        const file_t *f = lookup(&now, path);
        if (straddle && now.badsets) {
            CHECK(r == -1 && now.badsets == 1 && (sec(0)[106] & 2));
            CHECK(others_same(&old, &now, path));
            refused(path, 5, "not ejected");
            continue;
        }
        CHECK(!now.badsets);
        CHECK(others_same(&old, &now, path));
        int is_new = f && f->size == size && f->hash == wanted;
        int is_old = o ? f && f->size == o->size && f->hash == o->hash : !f;
        CHECK(is_new || is_old);
        CHECK(r == -1 || is_new);
    }
    memcpy(disk, start, bytes);
    fill(size, k);
    CHECK(save(path, size) == 0);
    free(start);
}

static void names(void)
{
    char longest[200] = "baremetal/configs/", name[120];

    memset(name, 'x', sizeof name);
    memcpy(name, "A very long name ", 17);
    memcpy(name + 100, ".cfg", 5);
    strcat(longest, name);
    good(longest, 1000, 1);
    good(longest, 2000, 2);
    memmove(name + 101, name + 100, 5);
    name[100] = 'y';
    char more[200];
    snprintf(more, sizeof more, "baremetal/configs/%s", name);
    refused(more, 10, "too long");

    static const char *const no[] = { "a*b", "a?b", "a:b", "a|b", "a\"b", "a<b", "a>b", "a\\b", "a\tb", "a\x80", 0 };
    for (int i = 0; no[i]; i++) {
        snprintf(more, sizeof more, "baremetal/configs/%s", no[i]);
        refused(more, 10, "not allowed");
    }
    refused("baremetal/configs/", 10, "no file name");
    refused("baremetal/configs/..", 10, "dot or space");
    refused("baremetal/configs/a.", 10, "dot or space");
    refused("baremetal/configs/a ", 10, "dot or space");
    refused("baremetal/configs/con.cfg", 10, "Windows");
    refused("baremetal/configs/Com7", 10, "Windows");
    refused("baremetal/nowhere/a.cfg", 10, "no such folder: /baremetal/nowhere");
    refused("baremetal/configs/../a.cfg", 10, "no such folder");
    refused("baremetal/other.txt/a.cfg", 10, "no such folder");
    refused("baremetal/configs", 10, "is a folder");
    refused("baremetal/configs/a.cfg", H6_WRITE_MOST + 1, "too much");
    good("baremetal/configs/[odd] +name;=,.cfg", 20, 3);
    good("baremetal/configs/.hidden", 20, 3);
    good("baremetal/configs/ leading space.cfg", 20, 3);
    good("baremetal/configs/a.b.c.longextension", 20, 3);
    fill(20, 3);
    CHECK(save("/baremetal//configs/Console.cfg", 20) == 0 && read_back("baremetal/configs/console.cfg", 20));
}

static void basics(int ex, uint32_t per, int layout, int shape)
{
    make(ex, per, layout, shape);
    check(&before);
    expect_clean(&before);
    fsck();

    good("baremetal/configs/My setup.cfg", 300, 1);
    good("baremetal/configs/My setup.cfg", 300, 2);
    good("BareMetal/CONFIGS/my SETUP.CFG", 4096, 3);           /* grows, and keeps its name */
    CHECK(lookup(&after, "baremetal/configs/My setup.cfg") &&
          !strcmp(lookup(&after, "baremetal/configs/My setup.cfg")->path, "/baremetal/configs/My setup.cfg"));
    good("baremetal/configs/My setup.cfg", 10, 4);
    good("baremetal/configs/My setup.cfg", 0, 5);
    good("baremetal/configs/My setup.cfg", 0, 5);
    good("baremetal/configs/My setup.cfg", 513, 6);
    good("root.cfg", 100, 7);
    good("baremetal/empty.cfg", 0, 7);
    good("baremetal/other.txt", 2000, 8);
    fsck();

    const char *victim = per == 1 ? (ex ? "baremetal/Power cut.cfg" : "Power cut.cfg") : "baremetal/configs/Power cut.cfg";
    cut(victim, 1500, 1, 0);
    cut(victim, 4096, 2, 0);
    cut(victim, 0, 3, 0);
    cut(victim, 600, 4, 0);
    check(&after);
    CHECK(!after.errors && !after.badsets);

    make(ex, per, layout, shape);
    if (per > 1)                /* a folder of one small cluster has not the room */
        names();
    for (int i = 1; i <= 12; i++) {   /* numbers past 9 in the short names */
        char path[80];
        snprintf(path, sizeof path, "baremetal/configs/My setup %d.cfg", i);
        fill(50, i);
        if (save(path, 50)) {
            if (!strstr(err, "folder is full"))
                printf("  [%s] %s: %s\n", label, path, err);
            CHECK(strstr(err, "folder is full"));
            break;
        }
        CHECK(read_back(path, 50));
    }
    check(&after);
    expect_clean(&after);
    fsck();
}

/* until there is no room in the folder: the failure writes nothing, and replacing still works */
static void full_folder(int ex, uint32_t per, int shape)
{
    char path[80];
    int i;

    make(ex, per, 0, shape);
    for (i = 0; i < 3000; i++) {
        snprintf(path, sizeof path, "baremetal/configs/Setup number %d.cfg", i);
        fill(20, i);
        if (save(path, 20))
            break;
    }
    CHECK(i > 2 && i < 3000 && strstr(err, "folder is full") && !written);
    refused(path, 20, "folder is full");
    good("baremetal/configs/Setup number 1.cfg", 700, 5);
    /* a short name still fits where a long one does not, if anything is left */
    check(&after);
    expect_clean(&after);
    fsck();
    printf("  %s: %d files fitted in the folder\n", label, i);
}

static void full_volume(int ex, uint32_t per)
{
    make(ex, per, 1, 0);
    good("baremetal/configs/a.cfg", 1000, 1);
    geometry();
    uint32_t spare[64], n = 0, want = (4096 + per * 512 - 1) / (per * 512);
    /* every free cluster is taken, but for `want` of them, far apart */
    for (uint32_t c = g.clusters + 1; c >= 2; c--) {
        if (ex ? bit(c) : fat(0, c) != 0)
            continue;
        if (n < want && (c % 97 == 0 || c < 200)) {
            spare[n++] = c;
            continue;
        }
        if (ex)
            clus(g.bitmap)[(c - 2) / 8] |= (uint8_t)(1 << (c - 2) % 8);
        else
            set_fat(c, 0x0fffffff);
    }
    CHECK(n == want);
    if (!ex)
        put(sec(1) + 488, n, 4);
    check(&before);
    int lost = before.lost;
    fill(4096, 2);
    CHECK(save("baremetal/configs/b.cfg", 4096) == 0);
    check(&after);
    CHECK(!after.errors && !after.differ && !after.wrongfree && after.lost == lost);
    CHECK(others_same(&before, &after, "baremetal/configs/b.cfg"));
    CHECK(read_back("baremetal/configs/b.cfg", 4096));
    refused("baremetal/configs/c.cfg", 1, "full");
    refused("baremetal/configs/a.cfg", 1000, "full");
    fill(0, 0);
    CHECK(save("baremetal/configs/a.cfg", 0) == 0);             /* gives back what it had */
    fill(100, 3);
    CHECK(save("baremetal/configs/c.cfg", 100) == 0);
    (void)spare;
}

static void foreign_fat(void)
{
    make(0, 1, 0, 0);
    volume_out();
    sh("head -c 3000 /dev/urandom >x.bin");
    sh("mcopy -i vol.img x.bin ::/baremetal/configs/SHORT.CFG");
    sh("mcopy -i vol.img x.bin '::/baremetal/configs/MYSETU~1.CFG'");
    sh("mcopy -i vol.img x.bin '::/baremetal/configs/MYSETU~3.CFG'");
    sh("mcopy -i vol.img x.bin '::/baremetal/configs/Read only.cfg' && mattrib -i vol.img +r '::/baremetal/configs/Read only.cfg'");
    for (int i = 0; i < 40; i++)                /* the folder grows over several clusters */
        sh("mcopy -i vol.img other.txt '::/baremetal/configs/Some other file %d.txt'", i);
    for (int i = 0; i < 40; i += 3)
        sh("mdel -i vol.img '::/baremetal/configs/Some other file %d.txt'", i);
    sh("head -c 200000 /dev/urandom >huge.bin && mcopy -i vol.img huge.bin ::/baremetal/configs/huge.cfg");
    load("vol.img");

    good("baremetal/configs/short.cfg", 1200, 1);
    good("baremetal/configs/My setup.cfg", 100, 2);             /* ~1 and ~3 are taken */
    good("baremetal/configs/My setup too.cfg", 100, 3);
    good("baremetal/configs/My setup 3.cfg", 100, 4);
    good("baremetal/configs/Some other file 1.txt", 5, 4);
    refused("baremetal/configs/read ONLY.cfg", 5, "read-only");
    refused("baremetal/configs/huge.cfg", 5, "too large");
    fsck();
    cut("baremetal/configs/short.cfg", 2000, 5, 0);
    cut("baremetal/configs/A new long name.cfg", 900, 6, 0);
    volume_out();
    sh("mcopy -n -i vol.img '::/baremetal/configs/short.cfg' got.bin");
    fill(2000, 5);
    save_file("want.bin", content, 2000);
    sh("cmp got.bin want.bin");
    sh("mdir -i vol.img ::/baremetal/configs >mdir.log");
    sh("grep -q 'MYSETU~2 CFG.*My setup.cfg' mdir.log");
}

/* FAT32: where the second folder made by mmd, configs, has its entries */
static uint8_t *fat_configs(void)
{
    geometry();
    for (uint32_t x = 2; x < 200; x++)
        if (!memcmp(clus(x), ".          ", 11) && !memcmp(clus(x) + 32, "..         ", 11) && le(clus(x) + 32 + 26, 2))
            return clus(x);
    CHECK(0);
    exit(1);
}

/*
 * configs (two sectors, 32 entries) is filled but for entries 14..16, or has its end at entry 14: a file of three
 * entries then has to go across the sectors, or beyond the end with the entries in front marked
 */
static void across(int ex, int at_end)
{
    make(ex, 2, 0, 0);
    if (ex) {
        static const char longer[] = "0123456789012345678901234567890123";    /* five entries */
        x_file(configs, longer, 0x20, 0, 0, 0);
        for (uint32_t k = 5; k < 14; k += 3) {
            char name[2] = { (char)('a' + k), 0 };
            x_file(configs, name, 0x20, 0, 0, k);
        }
        for (uint32_t k = 17; !at_end && k < 32; k += 3) {
            char name[2] = { (char)('a' + k - 17), 0 };
            x_file(configs, name, 0x20, 0, 0, k);
        }
        if (!at_end)
            for (uint32_t k = 14; k < 17; k++)
                x_slot(configs, k)[0] = 0x05;
    } else {
        uint8_t *d = fat_configs();
        for (uint32_t k = 2; k < (at_end ? 14u : 32u); k++) {
            uint8_t *e = d + 32 * k;
            char name[24];
            snprintf(name, sizeof name, "F%07u   ", k);
            memcpy(e, name, 11);
            e[11] = 0x20;
            if (!at_end && k >= 14 && k <= 16)
                e[0] = 0xe5;
        }
    }
    check(&before);
    expect_clean(&before);
    const char *name = ex ? "baremetal/configs/Across.cfg" : "baremetal/configs/Across the sectors.cfg";
    cut(name, 40, 3, 0);
    check(&after);
    expect_clean(&after);
    CHECK(lookup(&after, name));
    fsck();
    uint8_t *e14 = ex ? x_slot(configs, 14) : fat_configs() + 32 * 14;
    if (at_end)
        CHECK(e14[0] == (ex ? 0x05 : 0xe5));
    else
        CHECK(e14[0] == (ex ? 0x85 : 0x42));
}

/* and on exFAT, replacing a file whose first two entries are in different sectors */
static void straddles(int ex)
{
    /* the two sectors neighbours (one cluster), or not (scattered clusters of one sector) */
    for (int scattered = 0; ex && scattered < 2; scattered++) {
        make(ex, scattered ? 1 : 2, 0, scattered ? 2 : 0);
        for (uint32_t k = 0; k < 15; k++)
            x_slot(configs, k)[0] = 0x05;
        x_file(configs, "Over two sectors.cfg", 0x20, 1500, 1, 15);
        cut("baremetal/configs/Over two sectors.cfg", 3000, 1, 1);
        good("baremetal/configs/Over two sectors.cfg", 20, 2);
        CHECK(!(sec(0)[106] & 2));
        fsck();
    }
    across(ex, 0);
    across(ex, 1);
}

static void unsafe(void)
{
    for (int ex = 0; ex < 2; ex++) {
        make(ex, 8, 0, 0);
        good("baremetal/configs/a.cfg", 100, 1);
        geometry();
        if (ex) {
            sec(0)[106] |= 2;
            refused("baremetal/configs/a.cfg", 10, "not ejected");
            delete_refused("baremetal/configs/a.cfg", "not ejected");
            sec(0)[106] = 4;
            refused("baremetal/configs/a.cfg", 10, "not ejected");
            sec(0)[106] = 0;
            sec(0)[200] ^= 1;
            refused("baremetal/configs/a.cfg", 10, "needs checking");       /* the boot checksum */
            sec(0)[200] ^= 1;
            sec(0)[110] = 2;
            refused("baremetal/configs/a.cfg", 10, "two tables");
            sec(0)[110] = 1;
            uint8_t *m = clus(g.bitmap) + (configs.first - 2) / 8, was = *m;
            *m &= (uint8_t)~(1 << (configs.first - 2) % 8);
            refused("baremetal/configs/b.cfg", 10, "needs checking");       /* a folder marked free */
            *m = was;
            x_slot(configs, 0)[2] ^= 1;
            refused("baremetal/configs/b.cfg", 10, "needs checking");       /* a broken set */
            x_slot(configs, 0)[2] ^= 1;
        } else {
            sec(0)[65] = 1;
            refused("baremetal/configs/a.cfg", 10, "not ejected");
            delete_refused("baremetal/configs/a.cfg", "not ejected");
            sec(0)[65] = 0;
            uint32_t was = le(sec(g.fat) + 4, 4);
            set_fat(1, was & ~0x08000000u);
            refused("baremetal/configs/a.cfg", 10, "not ejected");
            set_fat(1, was & ~0x04000000u);
            refused("baremetal/configs/a.cfg", 10, "not ejected");
            set_fat(1, was);
            check(&before);
            const file_t *f = lookup(&before, "baremetal/configs/a.cfg");
            uint32_t c = f->first, link = fat(0, c);
            set_fat(c, 0);
            refused("baremetal/configs/a.cfg", 10, "needs checking");       /* its cluster marked free */
            delete_refused("baremetal/configs/a.cfg", "needs checking");
            set_fat(c, c);
            refused("baremetal/configs/a.cfg", 10, "needs checking");       /* a chain too long */
            set_fat(c, link);
            /* FSInfo that knows nothing stays so */
            put(sec(1) + 488, 0xffffffff, 4);
            good("baremetal/configs/a.cfg", 10, 2);
            CHECK(le(sec(1) + 488, 4) == 0xffffffff);
        }
        good("baremetal/configs/a.cfg", 10, 3);
    }
}

/* the date given is the date the files get; without one a replaced file keeps its own */
static void dates(int ex)
{
    share_entry_t e;
    uint32_t stamp = (uint32_t)(2024 - 1980) << 25 | 3 << 21 | 1 << 16 | 13 << 11 | 45 << 5 | 30 / 2;
    uint32_t days = 46 * 365 + 11 + 60, minutes = 13 * 60 + 45;

    make(ex, 8, 0, 0);
#define DATED(d, m) \
    CHECK(share_open(reader) == 0 && share_lookup(0, "baremetal/configs/d.cfg", &e) == 1 && e.days == (d) && e.mins == (m))
    good("baremetal/configs/d.cfg", 10, 1);
    DATED(730, 0);                              /* 1980-01-01 */
    h6_write_time(stamp);
    good("baremetal/configs/d.cfg", 20, 2);
    DATED(days, minutes);
    h6_write_time(0);
    good("baremetal/configs/d.cfg", 30, 3);
    DATED(days, minutes);
    h6_write_time(stamp);
    good("baremetal/configs/e.cfg", 30, 3);
    h6_write_time(0);
    fsck();
}

/* a volume that says it is bigger than its partition, and no volume at all */
static void partitions(void)
{
    for (int layout = 1; layout <= 2; layout++) {
        make(0, 1, layout, 0);
        put(sec(0) + 32, length + 8, 4);
        length += 8;
        refused("baremetal/configs/a.cfg", 10, "needs checking");
        length -= 8;
    }
    memset(disk, 0, (size_t)disk_sectors * 512);
    refused("baremetal/configs/a.cfg", 10, "no FAT32 or exFAT");
}

/* the stick stops answering part way */
static void failing(int ex)
{
    make(ex, 1, 2, 0);
    good("baremetal/configs/a.cfg", 900, 1);
    size_t bytes = (size_t)disk_sectors * 512;
    uint8_t *start = malloc(bytes);
    memcpy(start, disk, bytes);
    fill(1800, 2);
    CHECK(save("baremetal/configs/a.cfg", 1800) == 0);
    uint32_t total = calls;
    for (uint32_t i = 1; i <= total; i++) {
        memcpy(disk, start, bytes);
        fill(1800, 2);
        calls = 0;
        written = 0;
        limit = ~0u;
        fail_at = i;
        h6_write_file(raw, "baremetal/configs/a.cfg", content, 1800, err, sizeof err);
        fail_at = 0;
        check(&after);
        CHECK(!after.errors && !after.badsets && !outside);
    }
    memcpy(disk, start, bytes);
    calls = 0;
    CHECK(erase("baremetal/configs/a.cfg") == 0);
    total = calls;
    for (uint32_t i = 1; i <= total; i++) {
        memcpy(disk, start, bytes);
        calls = 0;
        written = 0;
        limit = ~0u;
        fail_at = i;
        h6_delete_file(raw, "baremetal/configs/a.cfg", err, sizeof err);
        fail_at = 0;
        check(&after);
        CHECK(!after.errors && !after.badsets && !outside);
    }
    free(start);
}

/* ---- rename, create and copy ---- */

static int renamed_to(const char *path, const char *name)
{
    written = 0;
    limit = ~0u;
    calls = 0;
    err[0] = 0;
    return h6_rename_file(raw, path, name, err, sizeof err);
}

static void join_path(char *to, size_t n, const char *path, const char *name)
{
    const char *slash = strrchr(path, '/');
    snprintf(to, n, "%.*s%s", slash ? (int)(slash - path + 1) : 0, path, name);
}

/* every file but these two is the same */
static int rest_same(const state_t *a, const state_t *b, const char *x, const char *y)
{
    static state_t p, q;
    p.n = q.n = 0;
    for (int i = 0; i < a->n; i++)
        if (strcasecmp(a->f[i].path + 1, x) && strcasecmp(a->f[i].path + 1, y))
            p.f[p.n++] = a->f[i];
    for (int i = 0; i < b->n; i++)
        if (strcasecmp(b->f[i].path + 1, x) && strcasecmp(b->f[i].path + 1, y))
            q.f[q.n++] = b->f[i];
    return others_same(&p, &q, 0);
}

static int same_file(const file_t *a, const file_t *b)
{
    return a && b && a->size == b->size && a->hash == b->hash && a->first == b->first && a->attr == b->attr;
}

/* rename, with the power going after each sector of it too. two_steps: the case that cannot be one write */
static void rename_cut(const char *path, const char *name, int two_steps)
{
    size_t bytes = (size_t)disk_sectors * 512;
    uint8_t *start = malloc(bytes);
    static state_t old, now;
    char to[300];

    join_path(to, sizeof to, path, name);
    memcpy(start, disk, bytes);
    check(&old);
    const file_t *o = lookup(&old, path);
    CHECK(o);
    int r = renamed_to(path, name);
    if (r)
        printf("  [%s] rename %s to %s: %s\n", label, path, name, err);
    CHECK(r == 0);
    CHECK(!outside);
    uint32_t total = written;
    check(&now);
    CHECK(!now.errors && now.lost == old.lost && !now.differ && !now.badsets && !now.wrongfree);
    CHECK(rest_same(&old, &now, path, to));
    CHECK(now.n == old.n && same_file(o, lookup(&now, to)));
    const file_t *t = lookup(&now, to);
    CHECK(t && !strcmp(strrchr(t->path, '/') + 1, name));
    CHECK(!(sec(0)[exfat ? 106 : 65] & (exfat ? 2 : 1)));
    if (!two_steps)
        CHECK(total <= 1);

    for (uint32_t at = 0; at < total; at++) {
        memcpy(disk, start, bytes);
        written = 0;
        limit = at;
        r = h6_rename_file(raw, path, name, err, sizeof err);
        CHECK(r == -1 || at + 1 >= total);
        check(&now);
        CHECK(!now.errors && !now.badsets && rest_same(&old, &now, path, to));
        const file_t *a = lookup(&now, path), *b = lookup(&now, to);
        int marked = sec(0)[exfat ? 106 : 65] & (exfat ? 2 : 1);
        if (strcasecmp(path, to))
            CHECK(!(a && b));
        if (a || b)
            CHECK(same_file(o, a ? a : b));
        else
            CHECK(two_steps && marked && now.lost > old.lost);
    }
    memcpy(disk, start, bytes);
    CHECK(renamed_to(path, name) == 0);
    free(start);
}

static void rename_refused(const char *path, const char *name, const char *reason)
{
    memcpy(kept, disk, (size_t)disk_sectors * 512);
    CHECK(renamed_to(path, name) == -1);
    CHECK(!written);
    if (!strstr(err, reason)) {
        printf("  [%s] wanted \"%s\", got \"%s\" (rename %s to %s)\n", label, reason, err, path, name);
        CHECK(0);
    }
    CHECK(!memcmp(kept, disk, (size_t)disk_sectors * 512));
}

static void renames(int ex)
{
    static const uint32_t per[] = { 8, 64 };
    const char *longer = "A very much longer name for the Workbench 3.1 system.hdf";
    for (int i = 0; i < 2; i++) {
        make(ex, per[i], i, ex ? i + 1 : 0);
        good("baremetal/configs/My setup.cfg", 3000, 1);
        good("baremetal/configs/Second.cfg", 10, 2);
        rename_cut("baremetal/configs/My setup.cfg", "Ours.cfg", 0);
        rename_cut("baremetal/configs/Ours.cfg", longer, 0);
        char path[300];
        snprintf(path, sizeof path, "baremetal/configs/%s", longer);
        rename_cut(path, "A very much longer name for the workbench 3.1 SYSTEM.hdf", 0);
        rename_cut(path, "s.hdf", 0);
        CHECK(share_open(reader) == 0);
        rename_refused("baremetal/configs/s.hdf", "second.CFG", "taken");
        rename_refused("baremetal/configs/s.hdf", "a/b", "not allowed");
        rename_refused("baremetal/configs/s.hdf", "x.", "dot or space");
        rename_refused("baremetal/configs/none.hdf", "x.hdf", "no such file");
        rename_refused("baremetal/configs", "x", "is a folder");
        fsck();
    }

    /* the old entries in one full sector, so the new ones have to go elsewhere */
    make(ex, 8, 0, 0);
    good("baremetal/configs/a.cfg", 100, 1);
    for (int i = 0; i < 12; i++) {
        char path[80];
        snprintf(path, sizeof path, "baremetal/configs/f%d", i);
        good(path, 1, i);
    }
    rename_cut("baremetal/configs/a.cfg", "A name far too long to go where the old one was.cfg", 1);
    fsck();
}

/* ---- jobs ---- */

static h6_job_t job;

static int job_run_quietly(void)
{
    int r, n = 0;
    while ((r = h6_job_step(&job, err, sizeof err)) == 1 && ++n < 5000)
        ;
    return r;
}

static int job_run(int *steps)
{
    int r, n = 0;
    uint32_t before_done = 0;
    while ((r = h6_job_step(&job, err, sizeof err)) == 1) {
        uint32_t done = h6_job_done(&job);
        CHECK(done > before_done && done - before_done <= 1u << 20 && done <= h6_job_size(&job));
        before_done = done;
        if (++n > 100000)
            break;
    }
    if (steps)
        *steps = n + 1;
    return r;
}

static int job_begin(const char *source, const char *name, uint32_t size)
{
    err[0] = 0;
    written = 0;
    limit = ~0u;
    calls = 0;
    return source ? h6_copy_begin(&job, raw, source, name, err, sizeof err)
                  : h6_create_begin(&job, raw, name, size, err, sizeof err);
}

static void job_refused(const char *source, const char *name, uint32_t size, const char *reason)
{
    memcpy(kept, disk, (size_t)disk_sectors * 512);
    CHECK(job_begin(source, name, size) == -1);
    CHECK(!written);
    if (!strstr(err, reason)) {
        printf("  [%s] wanted \"%s\", got \"%s\" (%s)\n", label, reason, err, name);
        CHECK(0);
    }
    CHECK(!memcmp(kept, disk, (size_t)disk_sectors * 512));
}

static uint64_t zeros_hash(uint32_t size)
{
    static const uint8_t zero[4096];
    uint64_t h = 14695981039346656037ull;
    for (uint32_t at = 0; at < size; at += sizeof zero)
        h = hash_more(h, zero, size - at < sizeof zero ? size - at : sizeof zero);
    return h;
}

/*
 * Make (source 0) or copy, and look at everything; then again with the power going at each write, cancelled after each
 * step, and with the stick failing. lost: clusters the volume had lost before
 */
static void job_whole(const char *source, const char *name, uint32_t size, int thorough)
{
    size_t bytes = (size_t)disk_sectors * 512;
    uint8_t *start = malloc(bytes);
    static state_t old, now;
    char to[300];
    int steps;

    if (source)
        join_path(to, sizeof to, source, name);
    else
        snprintf(to, sizeof to, "%s", name);
    memcpy(start, disk, bytes);
    check(&old);
    uint64_t wanted = source ? lookup(&old, source)->hash : zeros_hash(size);
    if (source)
        size = lookup(&old, source)->size;

    CHECK(job_begin(source, name, size) == 0);
    if (err[0])
        printf("  [%s] begin %s: %s\n", label, name, err);
    CHECK(!written);
    CHECK(h6_job_size(&job) == size && h6_job_done(&job) == 0);
    int r = job_run(&steps);
    if (r)
        printf("  [%s] step %s: %s\n", label, name, err);
    CHECK(r == 0 && !outside);
    CHECK(h6_job_done(&job) == size);
    uint32_t total = written;
    check(&now);
    CHECK(!now.errors && !now.differ && !now.wrongfree && !now.badsets && now.lost == old.lost);
    CHECK(others_same(&old, &now, to));
    const file_t *f = lookup(&now, to);
    CHECK(now.n == old.n + 1 && f && f->size == size && f->hash == wanted);
    CHECK(h6_job_step(&job, err, sizeof err) == -1);
    share_entry_t e;
    CHECK(share_open(reader) == 0 && share_lookup(0, to, &e) == 1 && e.size == size && e.valid == size);

    /* the power */
    for (int k = 0; thorough && k < 60; k++) {
        /* the first and last sectors one by one, the middle in strides */
        uint32_t at = k < 16 ? (uint32_t)k : k >= 44 ? total - (60 - k) : 16 + (k - 16) * (total / 29 + 1);
        if (at >= total)
            continue;
        memcpy(disk, start, bytes);
        CHECK(job_begin(source, name, size) == 0);
        limit = at;
        r = job_run(0);
        CHECK(r == -1 || at + 1 >= total);     /* the last write is only the free count */
        h6_job_cancel(&job);
        check(&now);
        CHECK(!now.errors && !now.badsets && others_same(&old, &now, to));
        f = lookup(&now, to);
        CHECK(!f || (f->size == size && f->hash == wanted));
        if (k == 30 && !old.lost) {
            /* what a PC does with it gives a sound volume with the same files */
            volume_out();
            CHECK(system(exfat ? "fsck.exfat -y vol.img >fsck.log 2>&1; fsck.exfat -n vol.img >>fsck.log 2>&1"
                               : "fsck.fat -a vol.img >fsck.log 2>&1; fsck.fat -n vol.img >>fsck.log 2>&1") == 0);
        }
    }

    /* cancel */
    for (int k = 0; k < steps && k < 8; k++) {
        memcpy(disk, start, bytes);
        CHECK(job_begin(source, name, size) == 0);
        for (int i = 0; i < k; i++)
            CHECK(h6_job_step(&job, err, sizeof err) == 1);
        /* meanwhile nothing else writes */
        written = 0;
        CHECK(h6_write_file(raw, "x.cfg", content, 10, err, sizeof err) == -1 && strstr(err, "still being made"));
        CHECK(h6_delete_file(raw, to, err, sizeof err) == -1);
        CHECK(h6_rename_file(raw, to, "y", err, sizeof err) == -1);
        static h6_job_t second;
        CHECK(h6_create_begin(&second, raw, "z.hdf", 10, err, sizeof err) == -1);
        h6_job_cancel(&second);
        CHECK(!written);
        h6_job_cancel(&job);
        CHECK(h6_job_step(&job, err, sizeof err) == -1);
        check(&now);
        CHECK(!now.errors && !now.badsets && !now.differ && !now.wrongfree && now.lost == old.lost);
        CHECK(others_same(&old, &now, 0));
    }

    /* the stick fails */
    for (uint32_t i = 1; thorough && i < 4000; i += i < 40 ? 1 : 37) {
        memcpy(disk, start, bytes);
        if (job_begin(source, name, size))
            break;
        calls = 0;
        fail_at = i;
        r = job_run(0);
        fail_at = 0;
        h6_job_cancel(&job);
        check(&now);
        CHECK(!now.errors && !now.badsets && !outside && others_same(&old, &now, to));
        if (!r)
            break;
    }

    /* another stick put in between two steps: nothing is written to it */
    memcpy(disk, start, bytes);
    if (steps > 1) {
        CHECK(job_begin(source, name, size) == 0);
        CHECK(h6_job_step(&job, err, sizeof err) == 1);
        sec(0)[exfat ? 100 : 67] ^= 1;          /* the serial number */
        written = 0;
        CHECK(h6_job_step(&job, err, sizeof err) == -1 && strstr(err, "changed") && !written);
        sec(0)[exfat ? 100 : 67] ^= 1;
        CHECK(job_begin(source, name, size) == 0 || strstr(err, "space"));       /* what it had is lost */
        h6_job_cancel(&job);
    }

    memcpy(disk, start, bytes);
    CHECK(job_begin(source, name, size) == 0 && job_run(0) == 0);
    free(start);
}

/* every other free cluster of the first `n` taken: no long free run there */
static void fragment(uint32_t n)
{
    geometry();
    uint32_t empty = 0;
    for (uint32_t c = 2; c < g.clusters + 2; c++) {
        if (c < n && c % 2 && !(exfat ? bit(c) : fat(0, c) != 0)) {
            if (exfat)
                clus(g.bitmap)[(c - 2) / 8] |= (uint8_t)(1 << (c - 2) % 8);
            else
                set_fat(c, 0x0fffffff);
        }
        if (!(exfat ? bit(c) : fat(0, c) != 0))
            empty++;
    }
    if (!exfat)
        put(sec(1) + 488, empty, 4);
}

static uint32_t free_clusters(void)
{
    geometry();
    uint32_t n = 0;
    for (uint32_t c = 2; c < g.clusters + 2; c++)
        n += !(exfat ? bit(c) : fat(0, c) != 0);
    return n;
}

/* is the file in one piece? on exFAT also: marked so */
static int one_piece(const char *path)
{
    static state_t s;
    check(&s);
    const file_t *f = lookup(&s, path);
    share_entry_t e;
    if (!f || share_open(reader) || share_lookup(0, path, &e) != 1)
        return 0;
    if (exfat)
        return e.contiguous;
    geometry();
    for (uint32_t c = f->first, i = 1; i < (f->size + g.per * 512 - 1) / (g.per * 512); i++, c++)
        if (fat(0, c) != c + 1)
            return 0;
    return 1;
}

static void jobs(int ex)
{
    static const uint32_t per[] = { 1, 8, 64 };
    for (int i = 0; i < 3; i++) {
        make(ex, per[i], i, ex ? i : 0);
        job_whole(0, "baremetal/configs/New drive.hdf", 5 * 1024 * 1024 + 777, i < 2);
        CHECK(one_piece("baremetal/configs/New drive.hdf"));
        fsck();
        job_whole("baremetal/configs/New drive.hdf", "Copy of it.hdf", 0, i == 2);
        CHECK(one_piece("baremetal/configs/Copy of it.hdf"));
        job_whole("A file in the root.bin", "A copy of the file in the root.bin", 0, i == 1);
        job_whole(0, "baremetal/empty.hdf", 0, 1);
        job_whole("baremetal/empty.hdf", "empty too.hdf", 0, 0);
        job_refused(0, "baremetal/configs/new DRIVE.hdf", 100, "taken");
        job_refused(0, "baremetal/nowhere/a.hdf", 100, "no such folder");
        job_refused(0, "baremetal/configs/a?.hdf", 100, "not allowed");
        job_refused("baremetal/configs/none", "b", 0, "no such file");
        job_refused("baremetal/configs", "b", 0, "is a folder");
        job_refused("baremetal/other.txt", "OTHER.txt", 0, "taken");
        job_refused(0, "baremetal/configs/huge.hdf", 0xffffffffu, "space");
        fsck();
        deleted("baremetal/configs/Copy of it.hdf");
        deleted("baremetal/configs/New drive.hdf");
        fsck();
    }

    /* no long run of free clusters: in pieces */
    for (int i = 0; i < 2; i++) {
        make(ex, i ? 8 : 1, 1, 0);
        uint32_t all = free_clusters();
        fragment(all);
        job_whole(0, "baremetal/configs/Pieces.hdf", 3 * 1024 * 1024 + 5, 1);
        CHECK(!one_piece("baremetal/configs/Pieces.hdf"));
        job_whole("baremetal/configs/Pieces.hdf", "Pieces again.hdf", 0, 1);
        cut_delete("baremetal/configs/Pieces.hdf");
        rename_cut("baremetal/configs/Pieces again.hdf", "Kept.hdf", 0);
    }

    /* exactly what is free, and one byte more */
    make(ex, 8, 0, 0);
    uint32_t all = free_clusters();
    job_refused(0, "baremetal/configs/all.hdf", all * 4096 + 1, "space");
    job_whole(0, "baremetal/configs/all.hdf", all * 4096, 0);
    CHECK(free_clusters() == 0);
    job_refused(0, "baremetal/configs/one.hdf", 1, "space");
    job_refused("baremetal/other.txt", "c.txt", 0, "space");
    fsck();
    deleted("baremetal/configs/all.hdf");
    CHECK(free_clusters() == all);
    fsck();

    if (ex) {
        /* a source of which only the first part was ever written */
        make(1, 8, 0, 0);
        uint32_t c = x_alloc(5, 2, 1), size = 5 * 4096 - 100;
        for (int i = 0; i < 5; i++)
            memset(clus(c + 2 * i), 0xab, 4096);
        x_set(configs, 0, "part.hdf", 0x20, c, size, 0);
        put(x_slot(configs, 1) + 8, 5000, 8);
        uint16_t sum = 0;
        for (int i = 0; i < 96; i++)
            if (i != 2 && i != 3)
                sum = (uint16_t)((sum >> 1 | sum << 15) + x_slot(configs, i / 32)[i % 32]);
        put(x_slot(configs, 0) + 2, sum, 2);
        CHECK(job_begin("baremetal/configs/part.hdf", "whole.hdf", 0) == 0 && job_run(0) == 0);
        share_entry_t e;
        static uint8_t got[5 * 4096];
        CHECK(share_open(reader) == 0 && share_lookup(0, "baremetal/configs/whole.hdf", &e) == 1);
        CHECK(e.size == size && e.valid == size && share_read(&e, 0, got, sizeof got) == (int32_t)size);
        int ok = 1;
        for (uint32_t i = 0; i < size; i++)
            ok &= got[i] == (i < 5000 ? 0xab : 0);
        CHECK(ok);
        fsck();
    }
}

/* the largest file there is, on a volume of 8 GB kept in a sparse file */
static void largest(int ex)
{
    uint64_t bytes = 8ull << 30;
    static state_t big;

    exfat = ex;
    snprintf(label, sizeof label, "%s, 8 GB", ex ? "exFAT" : "FAT32");
    sh("rm -f large.img && truncate -s %llu large.img", (unsigned long long)bytes);
    sh(ex ? "mkfs.exfat -c 32768 large.img >mkfs.log 2>&1" : "mkfs.fat -F 32 -s 64 large.img >mkfs.log 2>&1");
    int fd = open("large.img", O_RDWR);
    uint8_t *small = disk;
    disk = mmap(0, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(disk != MAP_FAILED);
    disk_sectors = length = (uint32_t)(bytes / 512);
    base = 0;
    sparse = 1;
    /*
     * fsck.fat adds up a chain in 32 bits, so a file whose clusters come to 4 GB looks empty to it: for that one we have
     * our own checker, and fsck.fat gets one two clusters shorter
     */
    for (int shorter = 0; shorter < 2; shorter++) {
        uint32_t size = 0xffffffffu - (shorter ? 65536 : 0);
        CHECK(job_begin(0, "big.hdf", size) == 0);
        int steps;
        CHECK(job_run(&steps) == 0 && (shorter || steps == 4096));
        share_entry_t e;
        CHECK(share_open(reader) == 0 && share_lookup(0, "big.hdf", &e) == 1 && e.size == size);
        check(&big);
        expect_clean(&big);
        CHECK(big.n == 1 && big.f[0].size == size);
        if ((ex || shorter) && system(ex ? "fsck.exfat -n large.img >fsck.log 2>&1"
                                         : "fsck.fat -n large.img >fsck.log 2>&1")) {
            sh("cat fsck.log");
            CHECK(0);
        }
        CHECK(erase("big.hdf") == 0 && !outside);
        if (!shorter)
            printf("  %s: 4 GB made and deleted; the delete took %u raw calls\n", label, calls);
        check(&big);
        expect_clean(&big);
        CHECK(!big.n);
    }
    sparse = 0;
    munmap(disk, bytes);
    close(fd);
    disk = small;
    sh("rm -f large.img");
}

static uint32_t seed = 1;

static uint32_t rnd(uint32_t n)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}

/* random damage: whatever happens, nothing outside the volume is written and nothing crashes */
static void fuzz(int ex, int layout, int rounds)
{
    make(ex, ex ? 1 : 4, layout, 2);
    for (int i = 0; i < 6; i++) {
        char path[80];
        snprintf(path, sizeof path, "baremetal/configs/My setup %d.cfg", i);
        fill(700, i);
        CHECK(save(path, 700) == 0);
    }
    geometry();
    size_t bytes = (size_t)disk_sectors * 512;
    memcpy(kept, disk, bytes);
    uint32_t top = g.heap + 1200 * g.per;       /* all that is in use lies below */
    int saved = 0;
    for (int i = 0; i < rounds; i++) {
        /* the part that can have changed */
        memcpy(sec(0), kept + (size_t)base * 512, (size_t)top * 512);
        if (layout)
            memcpy(disk, kept, 64 * 512);
        int hits = 1 + (int)rnd(12);
        for (int h = 0; h < hits; h++) {
            uint32_t where = rnd(12), s;
            uint8_t *p;
            if (where == 0)
                p = sec(rnd(2));
            else if (where == 1)
                p = disk + rnd(layout ? 40 : 2) * 512;
            else if (where < 5)
                p = sec(g.fat + rnd(3) + (rnd(2) ? g.fatsize : 0));
            else {
                s = g.heap + rnd(top - g.heap > 300 && rnd(2) ? 300 : top - g.heap);
                p = sec(s);
            }
            uint32_t o = rnd(512);
            if (rnd(2))
                p[o] = (uint8_t)rnd(256);
            else
                put(p + (o & ~3u), rnd(4) == 0 ? 0xffffffff : rnd(60), rnd(2) ? 4 : 1);
        }
        if (ex && rnd(2))                       /* past the boot checksum, sometimes */
            memcpy(sec(0), kept + (size_t)base * 512, 512);
        char path[80];
        snprintf(path, sizeof path, "baremetal/configs/%s%u.cfg", rnd(2) ? "My setup " : "new ", rnd(8));
        uint32_t size = rnd(H6_WRITE_MOST + 1);
        fill(size, i);
        outside = 0;
        switch (i % 5) {
        case 0:
            saved += !save(path, size);
            break;
        case 1:
            saved += !erase(path);
            break;
        case 2:
            saved += !renamed_to(path, rnd(2) ? "renamed.cfg" : "A much longer name than it had before, renamed.cfg");
            break;
        default:
            if (!job_begin(i % 5 == 3 ? path : 0, i % 5 == 3 ? "copied.cfg" : "baremetal/configs/made.hdf", size * 40)) {
                int r = job_run_quietly();
                saved += !r;
                h6_job_cancel(&job);
            }
        }
        if (outside)
            CHECK(!outside);
        outside = 0;
    }
    printf("  %s: %d damaged volumes, %d changes still accepted\n", label, rounds, saved);
}

/* ---- streams: a file of a size not known in advance, which takes another's place when complete ---- */

static uint8_t stream_data[400000];
static h6_job_t stream;

static void stream_fill(uint32_t size, int k)
{
    for (uint32_t i = 0; i < size; i++)
        stream_data[i] = (uint8_t)(i * 13 + (i >> 9) * 5 + k * 29 + 3);
}

/* the whole of an upload, in pieces of `piece` bytes (0: of all sizes): 0, or -1 */
static int stream_all(const char *path, uint32_t size, uint32_t piece)
{
    if (h6_stream_begin(&stream, raw, path, err, sizeof err))
        return -1;
    for (uint32_t at = 0, i = 0; at < size; i++) {
        static const uint32_t varied[] = { 1, 511, 512, 513, 7, 16384, 65536, 3, 100000, 1460 };
        uint32_t n = piece ? piece : varied[i % 10];
        if (n > size - at)
            n = size - at;
        if (h6_stream_write(&stream, stream_data + at, n, err, sizeof err))
            return -1;
        at += n;
        CHECK(h6_job_done(&stream) <= at && h6_job_size(&stream) == at);
    }
    return h6_stream_end(&stream, err, sizeof err);
}

static void reset_disk_counts(void)
{
    written = 0;
    limit = ~0u;
    calls = 0;
    err[0] = 0;
}

static void stream_good(const char *path, uint32_t size, uint32_t piece, int k)
{
    stream_fill(size, k);
    check(&before);
    reset_disk_counts();
    int r = stream_all(path, size, piece);
    if (r)
        printf("  [%s] stream %s %u: %s\n", label, path, size, err);
    CHECK(r == 0);
    CHECK(!outside && !h6_job_active());
    check(&after);
    expect_clean(&after);
    CHECK(others_same(&before, &after, path));
    CHECK(after.n == before.n + !lookup(&before, path));
    const file_t *f = lookup(&after, path);
    CHECK(f && f->size == size && f->hash == hash_more(14695981039346656037ull, stream_data, size));
}

/* the power goes after sector after sector: old or new (or not there), and nothing else touched */
static void stream_cut(const char *path, uint32_t size, uint32_t piece, int k, uint32_t step)
{
    size_t bytes = (size_t)disk_sectors * 512;
    uint8_t *start = malloc(bytes);
    static state_t old, now;

    memcpy(start, disk, bytes);
    check(&old);
    const file_t *o = lookup(&old, path);
    stream_fill(size, k);
    uint64_t wanted = hash_more(14695981039346656037ull, stream_data, size);
    reset_disk_counts();
    CHECK(stream_all(path, size, piece) == 0);
    uint32_t total = written;
    for (uint32_t at = 0; at < total; at += at < 12 || at + 24 > total ? 1 : step) {
        memcpy(disk, start, bytes);
        reset_disk_counts();
        limit = at;
        int r = stream_all(path, size, piece);
        h6_job_cancel(&stream);                 /* the power is off: this writes nothing */
        CHECK(!h6_job_active() && !outside);
        check(&now);
        CHECK(!now.errors && !now.badsets);
        CHECK(others_same(&old, &now, path));
        const file_t *f = lookup(&now, path);
        int is_new = f && f->size == size && f->hash == wanted;
        int is_old = o ? f && f->size == o->size && f->hash == o->hash : !f;
        CHECK(is_new || is_old);
        CHECK(r == -1 || is_new);
    }
    memcpy(disk, start, bytes);
    free(start);
}

/* cancelled at any point: as before, to the sector outside the free clusters */
static void stream_cancel(const char *path, uint32_t size)
{
    static state_t old, now;

    stream_fill(size, 7);
    check(&old);
    reset_disk_counts();
    CHECK(h6_stream_begin(&stream, raw, path, err, sizeof err) == 0);
    CHECK(h6_job_active());
    CHECK(h6_stream_write(&stream, stream_data, size, err, sizeof err) == 0);
    CHECK(h6_job_step(&stream, err, sizeof err) == -1 && h6_job_active());      /* not for a stream */
    CHECK(h6_write_file(raw, "x.cfg", "x", 1, err, sizeof err) == -1);
    CHECK(h6_delete_file(raw, "baremetal/other.txt", err, sizeof err) == -1);
    check(&now);
    CHECK(others_same(&old, &now, 0));          /* nothing to see until the end */
    h6_job_cancel(&stream);
    CHECK(!h6_job_active() && !outside);
    CHECK(h6_stream_write(&stream, stream_data, 1, err, sizeof err) == -1);
    CHECK(h6_stream_end(&stream, err, sizeof err) == -1);
    check(&now);
    expect_clean(&now);
    CHECK(others_same(&old, &now, 0));
}

static void stream_refused(const char *path, const char *reason)
{
    memcpy(kept, disk, (size_t)disk_sectors * 512);
    reset_disk_counts();
    CHECK(h6_stream_begin(&stream, raw, path, err, sizeof err) == -1);
    if (!strstr(err, reason)) {
        printf("  [%s] wanted \"%s\", got \"%s\" (stream %s)\n", label, reason, err, path);
        CHECK(0);
    }
    CHECK(!written && !h6_job_active());
    CHECK(!memcmp(kept, disk, (size_t)disk_sectors * 512));
}

static void streams(int ex)
{
    static const uint32_t per[] = { 1, 8, 64 };
    for (int i = 0; i < 3; i++) {
        make(ex, per[i], i, ex ? i : 0);
        uint32_t cluster = per[i] * 512;
        const char *a = per[i] == 1 ? "up.bin" : "baremetal/configs/up.bin";
        const uint32_t sizes[] = { 0, 1, 512, 513, cluster - 1, cluster, cluster + 1, 3 * cluster + 5, 100000, 300000, 10, 0 };
        for (int k = 0; k < 12; k++) {
            stream_good(a, sizes[k], k % 3 == 0 ? 0 : k % 3 == 1 ? 16384 : 1000, k);
            fsck();
        }
        stream_good("A file in the root.bin", 5000, 0, 3);      /* one made by others, replaced */
        stream_good("baremetal/other.txt", 40000, 0, 4);
        if (ex && per[i] == 1)          /* a root of one 512 byte cluster: make room for another name */
            deleted("A file in the root.bin");
        stream_cancel(a, 200000);
        stream_cancel("new one.bin", 70000);
        fsck();

        stream_good(a, 3000, 0, 1);
        stream_cut(a, 5000, 1000, 2, per[i] == 1 ? 1 : 3);
        stream_cut(a, 0, 1000, 3, 1);
        stream_cut(a, 150000, 16384, 4, 37);
        stream_cut(per[i] == 1 ? "new.bin" : "baremetal/configs/new.bin", 4000, 0, 5, per[i] == 1 ? 1 : 3);

        stream_refused("baremetal", "is a folder");
        stream_refused("baremetal/nowhere/x", "no such folder");
        stream_refused("a?b", "not allowed");
        if (!ex) {
            stream_good("A long file name.adf", 100, 0, 1);
            stream_refused("ALONGF~1.ADF", "short name");
        }
        fsck();

        /* more than there is room for: nothing is left of it, and the old file is there */
        check(&before);
        reset_disk_counts();
        CHECK(h6_stream_begin(&stream, raw, a, err, sizeof err) == 0);
        int r = 0;
        for (int k = 0; k < 1000 && !r; k++)
            r = h6_stream_write(&stream, stream_data, sizeof stream_data, err, sizeof err);
        CHECK(r == -1 && !h6_job_active() && !outside);
        CHECK(strstr(err, "not enough free space"));
        check(&after);
        expect_clean(&after);
        CHECK(others_same(&before, &after, 0));
        fsck();
    }
}

/* ---- a drive made into a VHD ---- */

static uint8_t *file_bytes(const char *path, uint32_t *size)
{
    share_entry_t e;
    if (share_open(reader) || share_lookup(0, path, &e) != 1)
        return 0;
    uint8_t *got = malloc(e.size + 1);
    *size = (uint32_t)e.size;
    CHECK(share_read(&e, 0, got, (uint32_t)e.size) == (int32_t)e.size);
    return got;
}

/* a file of `size` bytes made by the writer, or on exFAT one a PC wrote in one piece, converted and looked at */
static void one_vhd(int ex, uint32_t per, uint32_t size, int piece)
{
    const char *hdf = piece ? "baremetal/configs/drive.hdf" : "drive.hdf", *vhd = piece ? "baremetal/configs/drive.vhd" : "drive.vhd";
    static h6_job_t job;
    uint32_t n = 0, m = 0;

    make(ex, per, 1, 0);
    if (piece) {
        x_file(configs, "drive.hdf", 0x20, size, 1, x_end(configs));
        if (piece == 2)         /* what follows it is taken: the new cluster is somewhere else */
            x_file(configs, "after it", 0x20, 100, 1, x_end(configs));
    } else {
        limit = ~0u;
        CHECK(!h6_create_begin(&job, raw, "drive.hdf", size, err, sizeof err));
        while (h6_job_step(&job, err, sizeof err) == 1)
            ;
    }
    uint8_t *was = file_bytes(hdf, &n);
    CHECK(was && n == size);
    check(&before);
    expect_clean(&before);
    written = 0;
    limit = ~0u;
    int r = h6_make_vhd(raw, hdf, "drive.vhd", err, sizeof err);
    if (r)
        printf("  [%s] %u bytes, piece %d: %s\n", label, size, piece, err);
    CHECK(!r && !outside);
    check(&after);
    expect_clean(&after);
    CHECK(after.n == before.n && !lookup(&after, hdf));
    uint8_t *now = file_bytes(vhd, &m);
    CHECK(now && m == size + 512 && !memcmp(now, was, size) && !memcmp(now + size, "conectix", 8));
    fsck();
    /* as a power cut before the rename leaves it: converting again only gives it the name */
    CHECK(!h6_rename_file(raw, vhd, "drive.hdf", err, sizeof err));
    CHECK(!h6_make_vhd(raw, hdf, "drive.vhd", err, sizeof err));
    uint32_t k = 0;
    uint8_t *again = file_bytes(vhd, &k);
    CHECK(again && k == m && !memcmp(again, now, m));
    free(again);
    check(&after);
    expect_clean(&after);
    free(was);
    free(now);
}

/* the power goes after each sector: the file stays readable as it was, under one name or the other */
static void vhd_cut(int ex, uint32_t per, int piece)
{
    const char *hdf = piece ? "baremetal/configs/drive.hdf" : "drive.hdf", *vhd = piece ? "baremetal/configs/drive.vhd" : "drive.vhd";
    static h6_job_t job;
    uint32_t size = per * 512 * 3, n = 0;

    make(ex, per, 0, 0);
    if (piece) {
        x_file(configs, "drive.hdf", 0x20, size, 1, x_end(configs));
    } else {
        limit = ~0u;
        CHECK(!h6_create_begin(&job, raw, "drive.hdf", size, err, sizeof err));
        while (h6_job_step(&job, err, sizeof err) == 1)
            ;
    }
    size_t bytes = (size_t)disk_sectors * 512;
    uint8_t *start = malloc(bytes), *was = file_bytes(hdf, &n);
    memcpy(start, disk, bytes);
    written = 0;
    limit = ~0u;
    CHECK(!h6_make_vhd(raw, hdf, "drive.vhd", err, sizeof err));
    uint32_t total = written, refusals = 0;
    for (uint32_t at = 0; at < total; at++) {
        memcpy(disk, start, bytes);
        written = 0;
        limit = at;
        h6_make_vhd(raw, hdf, "drive.vhd", err, sizeof err);
        limit = ~0u;
        uint32_t m = 0;
        uint8_t *now = file_bytes(hdf, &m);
        if (now) {
            /* converting again finishes it, unless the cut left marks for a PC to put right */
            err[0] = 0;
            int r = h6_make_vhd(raw, hdf, "drive.vhd", err, sizeof err);
            if (r && m == size + 512) {
                printf("  [%s] cut at %u, piece %d, footer there: %s\n", label, at, piece, err);
                CHECK(!r);
            }
            if (r) {
                refusals++;
                CHECK(strstr(err, "PC"));
            } else {
                free(now);
                now = file_bytes(vhd, &m);
                CHECK(m == size + 512);
            }
        } else {
            now = file_bytes(vhd, &m);
        }
        CHECK(now && (m == size || m == size + 512) && !memcmp(now, was, size));
        free(now);
    }
    printf("  [%s] piece %d: %u cuts, %u of them need a PC before converting\n", label, piece, total, refusals);
    free(start);
    free(was);
}

static void vhds(int ex)
{
    static const uint32_t per[] = { 1, 8 };
    for (int i = 0; i < 2; i++)
        for (int piece = 0; piece <= (ex ? 2 : 0); piece++) {
            one_vhd(ex, per[i], per[i] * 512 * 40, piece);      /* the last cluster full */
            one_vhd(ex, per[i], per[i] * 512 * 40 + 512, piece);
        }
    vhd_cut(ex, 8, 0);
    if (ex)
        vhd_cut(ex, 8, 1);
    make(ex, 8, 0, 0);
    CHECK(save("odd.hdf", 700) == 0);
    CHECK(h6_make_vhd(raw, "odd.hdf", "odd.vhd", err, sizeof err) == -1 && strstr(err, "whole sectors"));
    CHECK(save("even.hdf", 1024) == 0 && save("even.vhd", 10) == 0);
    CHECK(h6_make_vhd(raw, "even.hdf", "even.vhd", err, sizeof err) == -1 && strstr(err, "taken"));
    CHECK(h6_make_vhd(raw, "none.hdf", "none.vhd", err, sizeof err) == -1 && strstr(err, "no such file"));
    /* one partition with no table: left alone */
    CHECK(save("dos.hdf", 1024) == 0);
    fill(1024, 1);
    memcpy(content, "DOS\3", 4);
    CHECK(!h6_write_file(raw, "dos.hdf", content, 1024, err, sizeof err));
    CHECK(h6_make_vhd(raw, "dos.hdf", "dos.vhd", err, sizeof err) == -1 && strstr(err, "no partition table"));
    /* a footer that is not of what is before it: left alone */
    CHECK(save("odd2.hdf", 1024) == 0);
    fill(1024, 1);
    memcpy(content + 512, "conectix", 8);
    CHECK(!h6_write_file(raw, "odd2.hdf", content, 1024, err, sizeof err));
    CHECK(h6_make_vhd(raw, "odd2.hdf", "odd2.vhd", err, sizeof err) == -1 && strstr(err, "VHD already"));
    printf("  VHDs done\n");
}

int main(int argc, char **argv)
{
    int rounds = argc > 1 ? atoi(argv[1]) : 3000;
    setvbuf(stdout, 0, _IOLBF, 0);
    setenv("MTOOLS_SKIP_CHECK", "1", 1);
    int have_exfat = !system("command -v mkfs.exfat >/dev/null && command -v fsck.exfat >/dev/null");
    if (!have_exfat)
        printf("mkfs.exfat or fsck.exfat is missing: exFAT is NOT tested\n");

    for (int ex = 0; ex <= have_exfat; ex++) {
        static const uint32_t per[] = { 1, 8, 64 };
        for (int i = 0; i < 3; i++)
            for (int layout = 0; layout < 3; layout++)
                basics(ex, per[i], layout, ex ? (i + layout) % 3 : 0);
        printf("%s: basics done\n", ex ? "exFAT" : "FAT32");
        full_folder(ex, 1, ex ? 2 : 0);
        full_folder(ex, 8, ex ? 1 : 0);
        full_volume(ex, 1);
        full_volume(ex, 8);
        straddles(ex);
        dates(ex);
        deletes(ex);
        printf("  deletes done\n");
        vhds(ex);
        renames(ex);
        jobs(ex);
        streams(ex);
        printf("  renames, create and copy done\n");
        largest(ex);
        failing(ex);
        for (int layout = 0; layout < 3; layout++)
            fuzz(ex, layout, rounds);
    }
    foreign_fat();
    delete_foreign(have_exfat);
    if (have_exfat) {
        unsafe();
        partitions();
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
