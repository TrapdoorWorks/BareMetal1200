/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * h6/store_h6.c's free count in FSInfo, on an image made by mkfs.fat and checked by fsck.fat: written at the flush when
 * the writer is told of all writes, never written wrong when someone else has written meanwhile.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "store_h6.h"

static FILE *disk;
static uint32_t writes;
static int checks, failures;

#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static int raw(uint32_t lba, uint32_t count, void *data, int write)
{
    if (fseek(disk, (long)lba * 512, SEEK_SET))
        return -1;
    if (write)
        writes++;
    size_t n = write ? fwrite(data, 512, count, disk) : fread(data, 512, count, disk);
    return n == count && !fflush(disk) ? 0 : -1;
}

static uint32_t counted(void)
{
    return writes;
}

/* FSInfo's count of free clusters (sector 1 of the volume) */
static uint32_t fsinfo_free(void)
{
    uint8_t b[512];
    CHECK(!raw(1, 1, b, 0));
    return b[488] | b[489] << 8 | (uint32_t)b[490] << 16 | (uint32_t)b[491] << 24;
}

/* fsck.fat finds nothing wrong, the free count included ("uninitialized", for unknown, is not wrong) */
static int sound(void)
{
    return !system("fsck.fat -n stick.img > fsck.log 2>&1 && ! grep -qi 'summary wrong' fsck.log");
}

static const h6_store_t *fresh(int told)
{
    if (disk)
        fclose(disk);
    CHECK(!system("rm -f stick.img && truncate -s 64M stick.img && mkfs.fat -F 32 -s 1 stick.img > /dev/null"));
    disk = fopen("stick.img", "r+b");
    CHECK(disk != 0);
    const h6_store_t *s = h6_store(raw, 0, 0);
    if (told)
        h6_store_writes(counted);
    return s;
}

/* files and folders made, grown, cut and removed */
static void work(const h6_store_t *s, int from)
{
    static uint8_t data[32768];
    char name[64];

    memset(data, 'x', sizeof data);
    for (int i = from; i < from + 20; i++) {
        snprintf(name, sizeof name, "file number %d", i);
        CHECK(!s->create(name));
        CHECK(!s->write(name, 0, data, 100 + (i % 20) * 700));
    }
    snprintf(name, sizeof name, "folder %d", from);
    CHECK(!s->make_dir(name));
    snprintf(name, sizeof name, "file number %d", from);
    CHECK(!s->resize(name, 30000) && !s->resize(name, 10));
    snprintf(name, sizeof name, "file number %d", from + 1);
    CHECK(!s->remove(name));
}

int main(void)
{
    /* told of all writes: unknown while the work goes on, right after the flush */
    const h6_store_t *s = fresh(1);
    uint32_t at_first = fsinfo_free();
    work(s, 0);
    CHECK(fsinfo_free() == 0xffffffffu);
    CHECK(!s->flush());
    CHECK(fsinfo_free() != 0xffffffffu && fsinfo_free() < at_first);
    CHECK(sound());
    /* and again from there, with the count asked in between */
    uint64_t size, room, room_after;
    work(s, 100);
    CHECK(!s->space(&size, &room));
    CHECK(!s->flush());
    CHECK(sound());
    CHECK(!s->space(&size, &room_after) && room_after == room && room == (uint64_t)fsinfo_free() * 512);

    /* someone else writes before the flush: the count stays unknown, which is allowed */
    s = fresh(1);
    work(s, 0);
    uint8_t b[512];
    CHECK(!raw(1, 1, b, 0) && !raw(1, 1, b, 1));
    CHECK(!s->flush());
    CHECK(fsinfo_free() == 0xffffffffu);
    CHECK(sound());
    /* and between two changes */
    s = fresh(1);
    work(s, 0);
    CHECK(!raw(1, 1, b, 0) && !raw(1, 1, b, 1));
    work(s, 100);
    CHECK(!s->flush());
    CHECK(fsinfo_free() == 0xffffffffu);
    CHECK(sound());

    /* held for another writer: the count is written first */
    s = fresh(1);
    work(s, 0);
    h6_store_hold(1);
    CHECK(fsinfo_free() != 0xffffffffu);
    CHECK(sound());
    h6_store_hold(0);

    /* another stick by the time of the flush: nothing of the first goes to it */
    s = fresh(1);
    work(s, 0);
    CHECK(!system("rm -f other.img && truncate -s 32M other.img && mkfs.fat -F 32 -s 1 other.img > /dev/null"));
    fclose(disk);
    CHECK(!system("mv other.img stick.img"));
    disk = fopen("stick.img", "r+b");
    uint32_t its = fsinfo_free();
    CHECK(!s->flush());
    CHECK(fsinfo_free() == its && sound());

    /* not told: written at once, as before */
    s = fresh(0);
    work(s, 0);
    CHECK(fsinfo_free() != 0xffffffffu);
    CHECK(sound());

    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
