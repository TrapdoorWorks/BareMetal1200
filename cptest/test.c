/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * h6/checkpoint_h6.c on a PC, with the real stick_h6.c, share_h6.c, write_h6.c and diffvhd_h6.c, over an image of a
 * whole stick kept in memory: see run.sh.   usage: cptest empty.img stick-after.img
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "checkpoint_h6.h"
#include "store_h6.h"
#include "write_h6.h"

#define SECTOR      512u
#define DRIVE_MB    8u
#define SECTORS     (DRIVE_MB * 2048u)

static uint8_t *image, *saved;
static size_t bytes;
static long writes, cut_at = -1;        /* sector writes done, and after how many the power goes */
static int flushes;

static int failures, checks;
#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("%s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define NEED(x) do { if (!(x)) { printf("%s:%d: cannot go on: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static int raw(uint32_t lba, uint32_t count, void *data, int write)
{
    if (lba >= bytes / SECTOR || count > bytes / SECTOR - lba)
        return -1;
    if (!write) {
        memcpy(data, image + (size_t)lba * SECTOR, (size_t)count * SECTOR);
        return 0;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (cut_at >= 0 && writes >= cut_at)
            return -1;
        memcpy(image + (size_t)(lba + i) * SECTOR, (uint8_t *)data + (size_t)i * SECTOR, SECTOR);
        writes++;
    }
    return 0;
}

static int flush(void)
{
    flushes++;
    return 0;
}

static int reader(uint32_t lba, uint32_t count, void *data)
{
    return raw(lba, count, data, 0);
}

static int find(const char *path, share_entry_t *out)
{
    NEED(!share_open(reader));
    return share_lookup(0, path, out) == 1;
}

static int there(const char *path)
{
    share_entry_t e;
    return find(path, &e);
}

#define WORK    "harddrives/Work.vhd"
#define SIDE    "harddrives/Work.avhd"

static uint8_t original[SECTORS * SECTOR], model[SECTORS * SECTOR], got[SECTORS * SECTOR];

/* the drive's own file, as the stick has it */
static void parent_now(uint8_t *to)
{
    share_entry_t e;
    NEED(find("baremetal/" WORK, &e));
    NEED(e.size == (SECTORS + 1ull) * SECTOR);
    NEED(share_read(&e, 0, to, SECTORS * SECTOR) == (int32_t)(SECTORS * SECTOR));
}

static uint32_t attach(int unit, const char *path)
{
    share_entry_t e;
    char full[300];

    h6_cp_close();
    snprintf(full, sizeof full, "baremetal/%s", path);
    if (!find(full, &e))
        return 0;
    return h6_cp_attach(unit, path, &e);
}

static void drive_now(uint8_t *to)
{
    for (uint32_t at = 0; at < SECTORS; at += 64)
        NEED(!h6_cp_rw(0, at, SECTORS - at < 64 ? SECTORS - at : 64, to + (size_t)at * SECTOR, 0));
}

static void put(uint32_t lba, uint32_t count, unsigned seed)
{
    static uint8_t data[256 * SECTOR];

    for (uint32_t i = 0; i < count * SECTOR; i++)
        data[i] = (uint8_t)(i * 7 + seed * 31 + (i >> 9) + lba);
    NEED(!h6_cp_rw(0, lba, count, data, 1));
    memcpy(model + (size_t)lba * SECTOR, data, (size_t)count * SECTOR);
}

static int run_job(char *err, uint32_t n)
{
    int r;
    while ((r = h6_cp_step(err, n)) == 1)
        ;
    return r;
}

/* each of the three: 0, or -1 with why in err (so "if (take(...))" is "was refused") */
static int take(const char *path, uint32_t mb, char *err)
{
    static uint8_t id[16];

    id[0]++;
    err[0] = 0;
    h6_cp_close();
    return h6_cp_take(path, mb, id, 1234, err, 200) ? -1 : run_job(err, 200);
}

static int merge(const char *path, char *err)
{
    err[0] = 0;
    h6_cp_close();
    return h6_cp_merge(path, err, 200) ? -1 : run_job(err, 200);
}

static int revert(const char *path, char *err)
{
    err[0] = 0;
    h6_cp_close();
    return h6_cp_revert(path, err, 200);
}

static h6_cp_info_t info(const char *path)
{
    h6_cp_info_t i;
    h6_cp_info(path, &i);
    return i;
}

static void make_drive(const char *full, unsigned seed)
{
    static h6_job_t job;
    static uint8_t data[64 * SECTOR];
    char err[100];
    share_entry_t e;

    NEED(!h6_create_vhd_begin(&job, raw, full, DRIVE_MB << 20, err, sizeof err));
    while (h6_job_step(&job, err, sizeof err) == 1)
        ;
    /* a rigid disk block and something to see, written straight into the file */
    NEED(find(full, &e));
    NEED(h6_stick_file_open(0, raw, &e));
    for (uint32_t at = 0; at < SECTORS; at += 64) {
        for (uint32_t i = 0; i < sizeof data; i++)
            data[i] = at < 2048 ? (uint8_t)(i + at + seed) : 0;
        if (!at)
            memcpy(data, "RDSK", 4);
        NEED(!h6_stick_file_rw(0, at, 64, data, 1));
    }
    h6_stick_close();
}

int main(int argc, char **argv)
{
    static uint8_t one[SECTOR], changed[SECTORS * SECTOR], before[SECTORS * SECTOR];
    static h6_job_t job;
    char err[200], side[300], why[100];
    uint32_t percent;
    share_entry_t e;

    NEED(argc == 3);
    FILE *f = fopen(argv[1], "rb");
    NEED(f);
    fseek(f, 0, SEEK_END);
    bytes = (size_t)ftell(f);
    rewind(f);
    image = malloc(bytes);
    saved = malloc(bytes);
    NEED(fread(image, 1, bytes, f) == bytes);
    fclose(f);

    const h6_store_t *store = h6_store(raw, flush, 0);
    NEED(!store->make_dir("baremetal"));
    NEED(!store->make_dir("baremetal/harddrives"));
    h6_store_changed();
    h6_cp_init(raw, raw, flush);
    make_drive("baremetal/" WORK, 1);
    make_drive("baremetal/harddrives/Other.vhd", 2);
    parent_now(original);
    memcpy(model, original, sizeof model);

    /* names */
    CHECK(h6_cp_side_path("a/B.VHD", side, sizeof side) && !strcmp(side, "a/B.avhd"));
    CHECK(!h6_cp_side_path("a/B.hdf", side, sizeof side) && !h6_cp_side_path("a/B.avhd", side, sizeof side));

    /* without a checkpoint: the plain drive, written in place */
    CHECK(info(WORK).state == H6_CP_NONE);
    CHECK(!h6_cp_protected(WORK) && !h6_cp_protected("harddrives") && !h6_cp_protected(""));
    CHECK(attach(0, WORK) == SECTORS);
    CHECK(!h6_cp_attached(0, &percent));
    put(3000, 5, 1);
    parent_now(got);
    CHECK(!memcmp(got, model, sizeof got));
    memcpy(original, model, sizeof model);
    CHECK(h6_cp_take(WORK, 8, one, 0, err, sizeof err) && strstr(err, "attached"));

    /* what is refused */
    CHECK(take("harddrives/none.vhd", 8, err) && strstr(err, "not there"));
    CHECK(take("harddrives/Work.hdf", 8, err) && strstr(err, ".vhd"));
    CHECK(take(WORK, 3, err) && strstr(err, "4 to 4095"));
    CHECK(take(WORK, 4096, err) && strstr(err, "4 to 4095"));
    CHECK(revert(WORK, err) && strstr(err, "no checkpoint"));
    CHECK(merge(WORK, err) && strstr(err, "no checkpoint"));
    CHECK(take(WORK, 4000, err));                       /* no room on the stick */
    CHECK(!there("baremetal/" SIDE));

    /* take */
    CHECK(!take(WORK, 8, err));
    CHECK(info(WORK).state == H6_CP_ACTIVE && info(WORK).percent == 0 && info(WORK).mb == 8);
    CHECK(info("HARDDRIVES/work.VHD").state == H6_CP_ACTIVE);
    CHECK(take(WORK, 8, err) && strstr(err, "already"));
    CHECK(h6_cp_protected(WORK) && h6_cp_protected(SIDE) && h6_cp_protected("Harddrives/WORK.avhd"));
    CHECK(h6_cp_protected("harddrives") && h6_cp_protected("harddrives/") && h6_cp_protected(""));
    CHECK(h6_cp_protected("/BareMetal/harddrives/Work.vhd") && h6_cp_protected("/baremetal/harddrives"));
    CHECK(!h6_cp_protected("/harddrives") && info("/baremetal/" WORK).state == H6_CP_ACTIVE);
    CHECK(!h6_cp_protected("harddrives/Other.vhd") && !h6_cp_protected("harddrives/none.vhd"));
    parent_now(got);
    CHECK(!memcmp(got, original, sizeof got));

    /* writes go beside, reads see them, the drive's file is as it was */
    CHECK(attach(0, WORK) == SECTORS);
    CHECK(h6_cp_attached(0, &percent));
    put(10, 3, 2);
    put(4090, 100, 3);                                  /* over a block's edge */
    put(SECTORS - 1, 1, 4);
    drive_now(got);
    CHECK(!memcmp(got, model, sizeof got));
    parent_now(got);
    CHECK(!memcmp(got, original, sizeof got));
    CHECK(info(WORK).percent > 0);
    CHECK(h6_cp_rw(0, SECTORS, 1, one, 1) && h6_cp_rw(0, SECTORS - 1, 2, got, 0));

    /* and again after a start */
    CHECK(attach(0, WORK) == SECTORS);
    drive_now(got);
    CHECK(!memcmp(got, model, sizeof got));

    /* two drives, one of them with the checkpoint; the same drive twice is refused */
    NEED(find("baremetal/harddrives/Other.vhd", &e));
    CHECK(h6_cp_attach(1, "harddrives/Other.vhd", &e) == SECTORS);
    NEED(find("baremetal/" WORK, &e));
    CHECK(h6_cp_attach(1, WORK, &e) == 0);
    drive_now(got);
    CHECK(!memcmp(got, model, sizeof got));
    /* the side file as a drive: not one */
    NEED(find("baremetal/" SIDE, &e));
    CHECK(h6_cp_attach(1, SIDE, &e) == 0);

    /* revert */
    CHECK(!revert(WORK, err));
    CHECK(info(WORK).state == H6_CP_ACTIVE && info(WORK).percent == 0);
    CHECK(attach(0, WORK) == SECTORS);
    drive_now(got);
    CHECK(!memcmp(got, original, sizeof got));
    memcpy(model, original, sizeof model);

    /* merge */
    put(10, 3, 5);
    put(8000, 200, 6);
    CHECK(!merge(WORK, err));
    CHECK(!there("baremetal/" SIDE));
    CHECK(info(WORK).state == H6_CP_NONE && !h6_cp_protected(WORK) && !h6_cp_protected("harddrives"));
    parent_now(got);
    CHECK(!memcmp(got, model, sizeof got));
    memcpy(original, model, sizeof model);
    CHECK(attach(0, WORK) == SECTORS && !h6_cp_attached(0, &percent));

    /* full: a side file of 4 MB holds one block */
    CHECK(!take(WORK, 4, err));
    CHECK(attach(0, WORK) == SECTORS);
    put(20, 4, 7);
    CHECK(h6_cp_attached(0, &percent) && percent == 100);
    CHECK(info(WORK).percent == 100);
    CHECK(h6_cp_rw(0, 6000, 1, one, 1));
    drive_now(got);
    CHECK(!memcmp(got, model, sizeof got));

    /* a merge begun and left is finished by the next start */
    h6_cp_close();
    CHECK(!h6_cp_merge(WORK, err, sizeof err));
    CHECK(h6_cp_step(err, sizeof err) >= 0);
    h6_cp_cancel();
    CHECK(attach(0, WORK) == SECTORS);
    CHECK(!there("baremetal/" SIDE) && !h6_cp_attached(0, &percent));
    drive_now(got);
    CHECK(!memcmp(got, model, sizeof got));
    memcpy(original, model, sizeof model);

    /* a side file that never became one counts as none, and may be replaced */
    NEED(!h6_create_begin(&job, raw, "baremetal/" SIDE, 8u << 20, err, sizeof err));
    while (h6_job_step(&job, err, sizeof err) == 1)
        ;
    CHECK(info(WORK).state == H6_CP_NONE && !h6_cp_protected(WORK) && !h6_cp_protected(SIDE));
    CHECK(attach(0, WORK) == SECTORS && !h6_cp_attached(0, &percent));
    CHECK(!take(WORK, 8, err));
    CHECK(info(WORK).state == H6_CP_ACTIVE);

    /* a checkpoint of another disk: nothing is attached, nothing merged */
    CHECK(!h6_rename_file(raw, "baremetal/" WORK, "Keep.vhd", why, sizeof why));
    CHECK(info(WORK).state == H6_CP_UNUSABLE);             /* its drive is gone */
    CHECK(!h6_cp_protected(SIDE));                          /* and it may be cleared away */
    make_drive("baremetal/" WORK, 9);                      /* a new disk under the old name */
    parent_now(before);
    h6_cp_info_t i = info(WORK);
    CHECK(i.state == H6_CP_UNUSABLE && i.why[0]);
    CHECK(attach(0, WORK) == 0);
    CHECK(merge(WORK, err));
    CHECK(revert(WORK, err));
    CHECK(h6_cp_protected(WORK) && h6_cp_protected(SIDE));
    parent_now(got);
    CHECK(!memcmp(got, before, sizeof got));
    CHECK(!h6_delete_file(raw, "baremetal/" WORK, why, sizeof why));
    CHECK(!h6_rename_file(raw, "baremetal/harddrives/Keep.vhd", "Work.vhd", why, sizeof why));
    CHECK(info(WORK).state == H6_CP_ACTIVE);

    /* ---- the power cut after every sector written ---- */
    CHECK(attach(0, WORK) == SECTORS);
    drive_now(original);
    CHECK(!merge(WORK, err));                               /* begin from a drive with nothing beside it */
    CHECK(!take(WORK, 8, err));
    CHECK(attach(0, WORK) == SECTORS);
    memcpy(model, original, sizeof model);
    put(10, 9, 11);
    put(5000, 70, 12);
    put(9000, 3, 13);
    h6_cp_close();
    memcpy(changed, model, sizeof changed);
    memcpy(saved, image, bytes);

    for (int what = 0; what < 2; what++) {      /* revert, then merge */
        long total;
        memcpy(image, saved, bytes);
        h6_store_changed();
        writes = 0;
        CHECK(!(what ? merge(WORK, err) : revert(WORK, err)));
        total = writes;
        for (long cut = 0; cut < total; cut++) {
            memcpy(image, saved, bytes);
            writes = 0;
            cut_at = cut;
            if (what)
                merge(WORK, err);
            else
                revert(WORK, err);
            cut_at = -1;
            h6_cp_cancel();
            /* the machine starts again */
            h6_store_changed();
            uint32_t n = attach(0, WORK);
            CHECK(n == SECTORS);
            if (n != SECTORS)
                break;
            drive_now(got);
            if (what)
                CHECK(!memcmp(got, changed, sizeof got));
            else
                CHECK(!memcmp(got, changed, sizeof got) || !memcmp(got, original, sizeof got));
            h6_cp_info_t now = info(WORK);
            CHECK(now.state == H6_CP_NONE || now.state == H6_CP_ACTIVE);
        }
        printf("%s: cut after each of %ld sector writes\n", what ? "merge" : "revert", total);
    }

    /* a take cut short: the drive is what it was, and a checkpoint can be taken afterwards */
    memcpy(image, saved, bytes);
    h6_store_changed();
    CHECK(!merge(WORK, err));
    parent_now(original);
    memcpy(saved, image, bytes);
    writes = 0;
    CHECK(!take(WORK, 4, err));
    long total = writes, tried = 0;
    for (long cut = 0; cut < total; cut += cut < total - 120 && cut > 40 ? 97 : 1, tried++) {
        memcpy(image, saved, bytes);
        h6_store_changed();
        writes = 0;
        cut_at = cut;
        take(WORK, 4, err);
        cut_at = -1;
        h6_cp_cancel();
        h6_store_changed();
        uint32_t n = attach(0, WORK);
        CHECK(n == SECTORS);
        if (n != SECTORS)
            break;
        drive_now(got);
        CHECK(!memcmp(got, original, sizeof got));
        h6_cp_close();
        if (info(WORK).state == H6_CP_NONE)
            CHECK(!take(WORK, 4, err));
    }
    printf("take: cut at %ld of %ld sector writes\n", tried, total);

    /* the stick as it is left, for the file system's checker */
    memcpy(image, saved, bytes);
    h6_store_changed();
    CHECK(!take(WORK, 8, err));
    CHECK(attach(0, WORK) == SECTORS);
    memcpy(model, original, sizeof model);
    put(100, 20, 21);
    CHECK(!merge(WORK, err));
    CHECK(!take("harddrives/Other.vhd", 8, err));
    f = fopen(argv[2], "wb");
    NEED(f && fwrite(image, 1, bytes, f) == bytes);
    fclose(f);

    CHECK(flushes > 0);
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
