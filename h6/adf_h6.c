/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * What the Amiga writes to a floppy, saved in the .adf file on the USB stick, on exFAT or FAT32. The rules are those of
 * stick_h6.c: the file system is only read, once, to find where the file's sectors are. After that writes go to those
 * sectors and nowhere else, so nothing of the file system is ever written and the file keeps its size, place and date.
 *
 * On top of that, nothing is written on trust:
 *  - a file is only writable if its mapped sectors, read back, hold exactly what share_h6.c read from it;
 *  - before each save the volume's boot sector, and every sector about to be overwritten, must still hold what they held.
 *    A stick that was changed, or a file that moved, is left alone.
 * A save that is cut short (power, stick pulled) leaves some sectors new and some old, as a real floppy would.
 *
 * Nothing here touches the H6 or the chip core, so the file also builds on a PC (adftest/).
 */

#include <stddef.h>
#include <stdint.h>

#include "adf_h6.h"

#define SECTOR      512
#define SECTORS     (ADF_H6_HD / SECTOR)
#define RUN         32                  /* sectors moved at a time */

#define QUIET_MS    500                 /* after a write, with the motor off */
#define LONGEST_MS  4000                /* after a write, with a motor left running */
#define RETRY_MS    5000                /* after the stick failed */

extern void *calloc(size_t n, size_t size);
extern void free(void *p);

static struct drive {
    adf_raw_t raw;
    uint8_t *shadow;                    /* what the file holds; 0: not writable */
    uint32_t sectors;
    uint32_t volume;                    /* where the volume starts */
    uint8_t boot[SECTOR];               /* its first sector */
    uint32_t lba[SECTORS];              /* where each sector of the file is */
    uint8_t unsure[SECTORS];            /* a write to it failed: the stick may hold anything there */
    uint32_t writes, written_at, failed_at;
    int seen, failed;
} drives[ADF_H6_DRIVES];

static uint8_t buffer[RUN * SECTOR];

static struct {
    int exfat;
    uint32_t base, fat, heap, per, clusters;
} fs;

static uint32_t le(const uint8_t *p, int n)
{
    uint32_t v = 0;
    while (n--)
        v = v << 8 | p[n];
    return v;
}

static int equal(const uint8_t *a, const uint8_t *b, uint32_t n)
{
    while (n--)
        if (*a++ != *b++)
            return 0;
    return 1;
}

static void copy(uint8_t *to, const uint8_t *from, uint32_t n)
{
    while (n--)
        *to++ = *from++;
}

/* ---- the volume: chosen exactly as share_h6.c chooses it ---- */

static int sound(uint32_t base, uint64_t length, uint64_t fat, uint64_t fat_size, uint64_t heap, uint32_t clusters)
{
    if (length > 0xffffffffu || base + length > 0xffffffffu)
        return 0;
    if (!fat || !fat_size || fat >= length || fat_size > length - fat || heap >= length || heap < fat + fat_size)
        return 0;
    if (!clusters || clusters >= 0x0ffffff0 || (uint64_t)clusters * fs.per > length - heap)
        return 0;
    if (clusters + (uint64_t)2 > fat_size * (SECTOR / 4))
        return 0;
    fs.base = base;
    fs.fat = base + (uint32_t)fat;
    fs.heap = base + (uint32_t)heap;
    fs.clusters = clusters;
    return 1;
}

static int volume(adf_raw_t raw, uint32_t base)
{
    uint8_t *b = buffer;

    if (raw(base, 1, b, 0) || le(b + 510, 2) != 0xaa55)
        return 0;
    if (equal(b + 3, (const uint8_t *)"EXFAT   ", 8)) {
        uint32_t fat = le(b + 80, 4), size = le(b + 84, 4);
        if (b[108] != 9 || b[109] > 16 || b[110] < 1 || b[110] > 2 || le(b + 76, 4))
            return 0;
        fs.exfat = 1;
        fs.per = 1u << b[109];
        uint64_t used = fat + (uint64_t)(b[110] == 2 && (b[106] & 1) ? size : 0);
        return sound(base, le(b + 72, 4), used, size, le(b + 88, 4), le(b + 92, 4));
    }
    if (equal(b + 82, (const uint8_t *)"FAT32   ", 8) && le(b + 11, 2) == SECTOR) {
        uint32_t per = b[13], reserved = le(b + 14, 2), fats = b[16];
        uint32_t size = le(b + 36, 4), total = le(b + 32, 4);
        if (!per || (per & (per - 1)) || !reserved || !fats || fats > 4 || !size)
            return 0;
        fs.exfat = 0;
        fs.per = per;
        uint64_t heap = reserved + (uint64_t)fats * size;
        if (heap >= total)
            return 0;
        uint64_t fat = reserved;
        if (b[40] & 0x80) {
            if ((b[40] & 15u) >= fats)
                return 0;
            fat += (uint64_t)(b[40] & 15) * size;
        }
        return sound(base, total, fat, size, heap, (uint32_t)((total - heap) / per));
    }
    return 0;
}

static int find_volume(adf_raw_t raw)
{
    static uint8_t table[SECTOR];

    if (volume(raw, 0))
        return 1;
    if (raw(0, 1, table, 0) || le(table + 510, 2) != 0xaa55)
        return 0;
    for (int i = 0; i < 4; i++) {
        const uint8_t *p = table + 446 + 16 * i;
        if (p[4] == 0xee) {
            if (raw(1, 1, table, 0) || !equal(table, (const uint8_t *)"EFI PART", 8))
                return 0;
            uint32_t at = le(table + 72, 4), count = le(table + 80, 4), size = le(table + 84, 4);
            if (le(table + 76, 4) || at < 2 || at > 0x7fffffff || size < 128 || size > SECTOR || (size & (size - 1)))
                return 0;
            if (count > 128)
                count = 128;
            uint32_t per = SECTOR / size;
            for (uint32_t n = 0; n < count; n++) {
                if (!(n % per) && raw(at + n / per, 1, table, 0))
                    return 0;
                const uint8_t *e = table + size * (n % per);
                if (le(e + 32, 4) && !le(e + 36, 4) && volume(raw, le(e + 32, 4)))
                    return 1;
            }
            return 0;
        }
        if (p[4] && le(p + 8, 4) && volume(raw, le(p + 8, 4)))
            return 1;
    }
    return 0;
}

/* where each of the file's sectors is: 1, or 0 */
static int map(adf_raw_t raw, const share_entry_t *file, uint32_t sectors, uint32_t *lba)
{
    static uint8_t table[SECTOR];
    uint32_t c = file->cluster, at = 0, done = 0, next = 0;

    while (done < sectors) {
        if (c < 2 || c - 2 >= fs.clusters)
            return 0;
        uint32_t first = fs.heap + (c - 2) * fs.per;
        for (uint32_t s = 0; s < fs.per && done < sectors; s++)
            lba[done++] = first + s;
        if (file->contiguous) {
            c++;
            continue;
        }
        uint32_t want = fs.fat + c / (SECTOR / 4);
        if (want != at) {
            if (raw(want, 1, table, 0))
                return 0;
            at = want;
        }
        next = le(table + 4 * (c % (SECTOR / 4)), 4);
        if (!fs.exfat)
            next &= 0x0fffffff;
        c = next;
    }
    /* a chain that goes on past the file's end is not this file's, or runs in a circle */
    return file->contiguous || next >= (fs.exfat ? 0xfffffff8 : 0x0ffffff8);
}

/* ---- the drives ---- */

/* sectors from first that follow each other on the stick, at most RUN */
static uint32_t run_from(const struct drive *d, uint32_t first, uint32_t end)
{
    uint32_t n = 1;

    while (n < RUN && first + n < end && d->lba[first + n] == d->lba[first] + n)
        n++;
    return n;
}

void h6_adf_close(int drive)
{
    if (drive < 0 || drive >= ADF_H6_DRIVES)
        return;
    struct drive *d = &drives[drive];
    free(d->shadow);
    d->shadow = 0;
    d->seen = d->failed = 0;
}

int h6_adf_writable(int drive)
{
    return drive >= 0 && drive < ADF_H6_DRIVES && drives[drive].shadow != 0;
}

int h6_adf_open(int drive, adf_raw_t raw, const share_entry_t *file, const void *image, uint32_t size)
{
    if (drive < 0 || drive >= ADF_H6_DRIVES)
        return -1;
    h6_adf_close(drive);
    if (!raw || file->directory || (size != ADF_H6_DD && size != ADF_H6_HD) || file->size != size ||
        file->valid != size)            /* beyond what was written exFAT counts the content as zeros */
        return -1;

    struct drive *d = &drives[drive];
    d->raw = raw;
    d->sectors = size / SECTOR;
    if (!find_volume(raw) || raw(fs.base, 1, d->boot, 0) || !map(raw, file, d->sectors, d->lba))
        return -1;
    d->volume = fs.base;

    /* one file in two drives: two copies of it in memory would undo each other's saves. The second is protected */
    for (int i = 0; i < ADF_H6_DRIVES; i++)
        if (i != drive && drives[i].shadow && drives[i].lba[0] == d->lba[0])
            return -1;

    for (uint32_t s = 0; s < d->sectors;) {
        uint32_t n = run_from(d, s, d->sectors);
        if (raw(d->lba[s], n, buffer, 0) || !equal(buffer, (const uint8_t *)image + s * SECTOR, n * SECTOR))
            return -1;
        s += n;
    }

    uint8_t *shadow = calloc(1, size);
    if (!shadow)
        return -1;
    copy(shadow, image, size);
    for (uint32_t s = 0; s < d->sectors; s++)
        d->unsure[s] = 0;
    d->shadow = shadow;
    return 0;
}

static int changed(const struct drive *d, const uint8_t *image, uint32_t s)
{
    return d->unsure[s] || !equal(d->shadow + s * SECTOR, image + s * SECTOR, SECTOR);
}

/* one pass over the sectors to be written. write 0: they still hold what we think; 1: write them */
static int pass(struct drive *d, const uint8_t *image, int write)
{
    for (uint32_t s = 0; s < d->sectors;) {
        if (!changed(d, image, s)) {
            s++;
            continue;
        }
        uint32_t most = run_from(d, s, d->sectors), n = 1;
        while (n < most && changed(d, image, s + n))
            n++;

        if (!write) {
            if (d->raw(d->lba[s], n, buffer, 0))
                return -1;
            for (uint32_t i = 0; i < n; i++)
                if (!d->unsure[s + i] && !equal(buffer + i * SECTOR, d->shadow + (s + i) * SECTOR, SECTOR))
                    return -2;
        } else {
            copy(buffer, image + s * SECTOR, n * SECTOR);
            if (d->raw(d->lba[s], n, buffer, 1)) {
                for (uint32_t i = 0; i < n; i++)
                    d->unsure[s + i] = 1;
                return -1;
            }
            copy(d->shadow + s * SECTOR, image + s * SECTOR, n * SECTOR);
            for (uint32_t i = 0; i < n; i++)
                d->unsure[s + i] = 0;
        }
        s += n;
    }
    return 0;
}

int h6_adf_save(int drive, const void *image)
{
    if (!h6_adf_writable(drive))
        return -2;
    struct drive *d = &drives[drive];

    uint32_t s = 0;
    while (s < d->sectors && !changed(d, image, s))
        s++;
    if (s == d->sectors)
        return 0;

    if (d->raw(d->volume, 1, buffer, 0))
        return -1;
    int result = equal(buffer, d->boot, SECTOR) ? pass(d, image, 0) : -2;
    if (!result)
        result = pass(d, image, 1);
    if (result == -2)
        h6_adf_close(drive);
    return result;
}

int h6_adf_poll(int drive, const adf_h6_state_t *state, const void *image, uint32_t now_ms)
{
    if (!h6_adf_writable(drive) || !state->dirty)
        return 0;
    struct drive *d = &drives[drive];

    if (!d->seen || state->writes != d->writes) {
        d->seen = 1;
        d->writes = state->writes;
        d->written_at = now_ms;
    }
    if (state->writing)
        return 0;
    if (d->failed && now_ms - d->failed_at < RETRY_MS)
        return 0;
    if (now_ms - d->written_at < (state->motor ? LONGEST_MS : QUIET_MS))
        return 0;

    int result = h6_adf_save(drive, image);
    d->failed = result == -1;
    d->failed_at = now_ms;
    if (result)
        return result;
    d->seen = 0;
    return 1;
}
