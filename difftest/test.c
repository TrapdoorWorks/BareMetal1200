/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Test h6/diffvhd_h6.c on a PC against a model of what the drive should hold.
 *   test [seed]                   all the tests
 *   test make parent.vhd side.avhd expected.raw    files for windows.ps1: parent.vhd must be a fixed VHD already
 *   test fixed parent.vhd sectors                  such a VHD, blank, as write_h6.c makes it
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "diffvhd_h6.h"

#define DISK    (4u * H6_DIFF_BLOCK + 1000u)    /* sectors: four blocks and part of a fifth */
#define WHOLE   (H6_DIFF_BLOCK + 1u)
#define SIDE    (8u + 5u * WHOLE + 1u)          /* room for all five */
#define SMALL   (8u + 3u * WHOLE + 1u)          /* room for three */

static unsigned long long rng = 1;

static uint32_t rnd(uint32_t n)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng % n;
}

#define check(ok, ...)                                              \
    do {                                                            \
        if (!(ok)) {                                                \
            printf("FAILED at line %d (seed state %llu): ", __LINE__, rng); \
            printf(__VA_ARGS__);                                    \
            printf("\n");                                           \
            exit(1);                                                \
        }                                                           \
    } while (0)

/* ---- the two files, in memory, with faults ---- */

struct file {
    uint8_t *data;
    uint32_t sectors;
    uint32_t writes;        /* sectors written since the counting began */
};

static struct file parent, side;
static long budget = -1;    /* sector writes left before the power goes; -1: it stays */
static int dead;            /* the power is off */
static int backwards;       /* a write of several sectors reaches the medium last one first */
static int fail_write = -1, fail_landed, fail_read = -1;   /* one call fails, this many calls from now */
static int parent_allowed;  /* the parent may be written: a merge */

static int rw(void *context, uint32_t lba, uint32_t count, void *data, int write)
{
    struct file *f = context;

    check(count && lba < f->sectors && count <= f->sectors - lba, "out of the file: %u + %u", lba, count);
    if (dead)
        return -1;
    if (!write) {
        if (fail_read == 0) {
            fail_read = -1;
            memset(data, 0xa5, (size_t)count * 512);
            return -1;
        }
        if (fail_read > 0)
            fail_read--;
        memcpy(data, f->data + (size_t)lba * 512, (size_t)count * 512);
        return 0;
    }
    if (f == &parent) {
        check(parent_allowed, "the parent written outside a merge, sector %u", lba);
        check(lba + count < f->sectors, "the parent's footer written");
    }
    int fails = fail_write == 0;
    if (fail_write >= 0)
        fail_write--;
    if (fails && !fail_landed)
        return -1;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t s = backwards ? count - 1 - i : i;
        if (budget == 0) {
            dead = 1;
            return -1;
        }
        if (budget > 0)
            budget--;
        memcpy(f->data + (size_t)(lba + s) * 512, (uint8_t *)data + (size_t)s * 512, 512);
        f->writes++;
    }
    return fails ? -1 : 0;
}

static h6_diff_file_t as_file(struct file *f)
{
    h6_diff_file_t r = { rw, f, f->sectors };
    return r;
}

static void big(uint8_t *p, uint64_t v, int n)
{
    while (n--) {
        p[n] = v;
        v >>= 8;
    }
}

static void sum_at(uint8_t *p, int n, int at)
{
    uint32_t sum = 0;
    big(p + at, 0, 4);
    for (int i = 0; i < n; i++)
        sum += p[i];
    big(p + at, ~sum, 4);
}

/* a fixed VHD's footer, as write_h6.c makes it */
static void fixed_footer(uint8_t *f, uint32_t disk)
{
    memset(f, 0, 512);
    memcpy(f, "conectix", 8);
    big(f + 8, 2, 4);
    big(f + 12, 0x00010000, 4);
    big(f + 16, ~0ull, 8);
    memcpy(f + 28, "bm12", 4);
    memcpy(f + 36, "Wi2k", 4);
    big(f + 40, (uint64_t)disk * 512, 8);
    big(f + 48, (uint64_t)disk * 512, 8);
    big(f + 60, 2, 4);
    for (int i = 0; i < 16; i++)
        f[68 + i] = (uint8_t)(disk >> (8 * (i & 3)) ^ (i * 37 + 0x5a));
    sum_at(f, 512, 64);
}

/* a sector whose contents say which sector and which writing of it */
static void pattern(uint8_t *to, uint32_t lba, uint32_t stamp)
{
    for (int i = 0; i < 128; i++) {
        uint32_t v = (lba * 2654435761u) ^ (stamp * 40503u) ^ i;
        memcpy(to + 4 * i, &v, 4);
    }
}

static uint8_t *model;      /* what the drive should read */
static uint8_t *original;   /* what the parent held */
static uint32_t stamp = 1;
static h6_diff_t d;
static const uint8_t ID[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };

static void power_on(void)
{
    budget = -1;
    dead = 0;
    fail_write = fail_read = -1;
}

static void setup(uint32_t side_sectors)
{
    power_on();
    backwards = 0;
    parent_allowed = 0;
    parent.sectors = DISK + 1;
    side.sectors = side_sectors;
    parent.data = realloc(parent.data, (size_t)parent.sectors * 512);
    side.data = realloc(side.data, (size_t)side.sectors * 512);
    model = realloc(model, (size_t)DISK * 512);
    original = realloc(original, (size_t)parent.sectors * 512);
    check(parent.data && side.data && model && original, "memory");
    for (uint32_t i = 0; i < DISK; i++)
        pattern(parent.data + (size_t)i * 512, i, 0);
    fixed_footer(parent.data + (size_t)DISK * 512, DISK);
    memcpy(model, parent.data, (size_t)DISK * 512);
    memcpy(original, parent.data, (size_t)parent.sectors * 512);
    memset(side.data, 0x5c, (size_t)side.sectors * 512);    /* whatever was there */
}

static void create(void)
{
    h6_diff_file_t s = as_file(&side), p = as_file(&parent);
    int err = h6_diff_create(&d, &s, &p, "drive.vhd", ID, 1000);
    check(!err, "create: %d", err);
}

static int try_open(void)
{
    h6_diff_file_t s = as_file(&side), p = as_file(&parent);
    memset(&d, 0xee, sizeof d);
    return h6_diff_open(&d, &s, &p);
}

static void open_ok(void)
{
    int err = try_open();
    check(!err, "open: %d", err);
    check(h6_diff_sectors(&d) == DISK, "size");
}

static uint8_t buffer[(2 * H6_DIFF_BLOCK + 16) * 512];

/* the whole drive against the model */
static void verify(const char *when)
{
    for (uint32_t lba = 0; lba < DISK;) {
        uint32_t n = DISK - lba < H6_DIFF_BLOCK + 7 ? DISK - lba : H6_DIFF_BLOCK + 7;
        int err = h6_diff_read(&d, lba, n, buffer);
        check(!err, "%s: read %u + %u: %d", when, lba, n, err);
        for (uint32_t i = 0; i < n; i++)
            check(!memcmp(buffer + (size_t)i * 512, model + (size_t)(lba + i) * 512, 512), "%s: sector %u is wrong",
                  when, lba + i);
        lba += n;
    }
}

static void parent_untouched(void)
{
    check(!memcmp(parent.data, original, (size_t)parent.sectors * 512), "the parent changed");
}

/* anywhere, with a liking for the edges of blocks and of the drive */
static void somewhere(uint32_t *lba, uint32_t *count, uint32_t most)
{
    uint32_t n = 1 + rnd(rnd(4) ? 16 : most), at;
    switch (rnd(4)) {
    case 0: at = (1 + rnd(4)) * H6_DIFF_BLOCK - rnd(n + 1); break;
    case 1: at = rnd(2) ? rnd(8) : DISK - 1 - rnd(40); break;
    case 2: at = rnd(64) * 3; break;
    default: at = rnd(DISK); break;
    }
    if (at >= DISK)
        at = DISK - 1;
    if (n > DISK - at)
        n = DISK - at;
    *lba = at;
    *count = n;
}

static uint8_t data[(2 * H6_DIFF_BLOCK + 16) * 512];

static void make_data(uint32_t lba, uint32_t count)
{
    stamp++;
    for (uint32_t i = 0; i < count; i++)
        pattern(data + (size_t)i * 512, lba + i, stamp);
}

static int write_at(uint32_t lba, uint32_t count)
{
    make_data(lba, count);
    int err = h6_diff_write(&d, lba, count, data);
    if (!err)
        memcpy(model + (size_t)lba * 512, data, (size_t)count * 512);
    return err;
}

static void finish_merge(void)
{
    int more, steps = 0;
    parent_allowed = 1;
    while ((more = h6_diff_merge_step(&d)) == 1) {
        check(++steps < 100000, "merge does not end");
        if (steps % 7 == 3) {
            uint32_t lba, n, used, total;
            somewhere(&lba, &n, 100);
            check(!h6_diff_read(&d, lba, n, buffer) && !memcmp(buffer, model + (size_t)lba * 512, (size_t)n * 512),
                  "reading during a merge");
            check(h6_diff_merging(&d), "not merging");
            check(h6_diff_write(&d, lba, 1, data) == H6_DIFF_MERGING, "written during a merge");
            check(h6_diff_revert(&d) == H6_DIFF_MERGING, "reverted during a merge");
            h6_diff_usage(&d, &used, &total);
        }
    }
    parent_allowed = 0;
    check(!more, "merge: %d", more);
    check(!h6_diff_merging(&d), "still merging");
    check(!memcmp(parent.data, model, (size_t)DISK * 512), "the parent after the merge");
    check(!memcmp(parent.data + (size_t)DISK * 512, original + (size_t)DISK * 512, 512), "the parent's footer");
    memcpy(original, parent.data, (size_t)parent.sectors * 512);
    uint32_t used, total;
    h6_diff_usage(&d, &used, &total);
    check(!used, "not empty after the merge");
}

/* ---- random reads and writes ---- */

static void test_random(int rounds)
{
    setup(SIDE);
    create();
    open_ok();
    verify("new");
    int writes = 0, merges = 0, reverts = 0;
    for (int i = 0; i < rounds; i++) {
        uint32_t lba, n, what = rnd(1000);
        somewhere(&lba, &n, what < 5 ? H6_DIFF_BLOCK + 500 : 200);
        if (what < 600) {
            int err = write_at(lba, n);
            check(!err, "write %u + %u: %d", lba, n, err);
            writes++;
        } else if (what < 970) {
            check(!h6_diff_read(&d, lba, n, buffer), "read");
            check(!memcmp(buffer, model + (size_t)lba * 512, (size_t)n * 512), "read %u + %u is wrong", lba, n);
        } else if (what < 990) {
            open_ok();
        } else if (what < 995) {
            check(!h6_diff_revert(&d), "revert");
            memcpy(model, parent.data, (size_t)DISK * 512);
            reverts++;
            verify("reverted");
        } else {
            finish_merge();
            merges++;
            verify("merged");
        }
        parent_untouched();
        if (i % 500 == 499)
            verify("now and then");
    }
    open_ok();
    verify("at the end");
    check(h6_diff_read(&d, DISK - 1, 2, buffer) == H6_DIFF_RANGE, "range");
    check(h6_diff_write(&d, DISK, 1, data) == H6_DIFF_RANGE, "range");
    check(h6_diff_read(&d, 0xffffffffu, 2, buffer) == H6_DIFF_RANGE, "range");
    printf("random: %d operations, %d writes, %d reverts, %d merges\n", rounds, writes, reverts, merges);
}

static void test_full(void)
{
    setup(SMALL);
    create();
    open_ok();
    uint32_t used, total;
    h6_diff_usage(&d, &used, &total);
    check(used == 0 && total == 3 && h6_diff_percent(&d) == 0, "usage %u of %u", used, total);
    check(!write_at(10, 1) && !write_at(H6_DIFF_BLOCK, 1), "writes");
    h6_diff_usage(&d, &used, &total);
    check(used == 2 && total == 3 && h6_diff_percent(&d) == 66, "usage %u of %u", used, total);
    /* two new blocks wanted and one free: nothing of it may be done */
    uint32_t before = side.writes;
    check(write_at(3 * H6_DIFF_BLOCK - 4, 8) == H6_DIFF_FULL, "not full");
    check(side.writes == before, "a refused write wrote");
    check(!write_at(2 * H6_DIFF_BLOCK, 5), "the last block");
    check(h6_diff_percent(&d) == 100, "percent");
    check(write_at(3 * H6_DIFF_BLOCK, 1) == H6_DIFF_FULL, "not full");
    check(!write_at(11, 3), "a block that is there still takes writes");
    verify("full");
    open_ok();
    verify("full, opened again");
    finish_merge();
    verify("full, merged");
    check(!write_at(3 * H6_DIFF_BLOCK, 9), "room again");
    verify("after");
    printf("full: ok\n");
}

/* ---- power cuts ---- */

static uint8_t *saved_side, *saved_parent, *old_model;

static void snapshot(void)
{
    saved_side = realloc(saved_side, (size_t)side.sectors * 512);
    saved_parent = realloc(saved_parent, (size_t)parent.sectors * 512);
    old_model = realloc(old_model, (size_t)DISK * 512);
    memcpy(saved_side, side.data, (size_t)side.sectors * 512);
    memcpy(saved_parent, parent.data, (size_t)parent.sectors * 512);
    memcpy(old_model, model, (size_t)DISK * 512);
}

static void restore(void)
{
    memcpy(side.data, saved_side, (size_t)side.sectors * 512);
    memcpy(parent.data, saved_parent, (size_t)parent.sectors * 512);
    memcpy(original, saved_parent, (size_t)parent.sectors * 512);
    memcpy(model, old_model, (size_t)DISK * 512);
}

/* every sector of the drive is what it was, or (within the write) what was being written; the model takes what is there */
static void old_or_new(uint32_t lba, uint32_t count)
{
    for (uint32_t at = 0; at < DISK;) {
        uint32_t n = DISK - at < H6_DIFF_BLOCK ? DISK - at : H6_DIFF_BLOCK;
        check(!h6_diff_read(&d, at, n, buffer), "read after a cut");
        for (uint32_t i = 0; i < n; i++) {
            const uint8_t *got = buffer + (size_t)i * 512;
            uint32_t s = at + i;
            if (!memcmp(got, model + (size_t)s * 512, 512))
                continue;
            check(s >= lba && s - lba < count && !memcmp(got, data + (size_t)(s - lba) * 512, 512),
                  "after a cut, sector %u is neither old nor new (write %u + %u)", s, lba, count);
            memcpy(model + (size_t)s * 512, got, 512);
        }
        at += n;
    }
}

static long cuts;

/* one write, with the power going after each of its sector writes in turn */
static void cut_write(uint32_t lba, uint32_t count)
{
    open_ok();
    snapshot();
    for (long k = 0;; k++) {
        restore();
        open_ok();
        make_data(lba, count);
        budget = k;
        int err = h6_diff_write(&d, lba, count, data);
        int cut = dead;
        power_on();
        open_ok();
        old_or_new(lba, count);
        parent_untouched();
        if (!cut) {
            check(!err && !memcmp(model + (size_t)lba * 512, data, (size_t)count * 512), "a whole write");
            break;
        }
        cuts++;
        /* and the drive still works */
        uint32_t other, n;
        somewhere(&other, &n, 40);
        err = write_at(other, n);
        check(!err || err == H6_DIFF_FULL, "writing after a cut: %d", err);
        verify("written after a cut");
    }
}

static void test_cut_writes(void)
{
    for (backwards = 0; backwards < 2; backwards++) {
        int way = backwards;
        setup(SIDE);
        backwards = way;
        create();
        cut_write(5, 9);                            /* a new block */
        cut_write(8, 12);                           /* bits there and bits not */
        cut_write(5, 3);                            /* all bits there: in place */
        cut_write(H6_DIFF_BLOCK - 6, 13);           /* over an edge, two new blocks */
        cut_write(DISK - 7, 7);                     /* the drive's end */
        cut_write(H6_DIFF_BLOCK + 4000, 200);
        for (int i = 0; i < 12; i++) {
            uint32_t lba, n;
            somewhere(&lba, &n, 60);
            cut_write(lba, n);
        }
        /* and on blocks used once before, with their old bitmaps and data still there */
        open_ok();
        check(!h6_diff_revert(&d), "revert");
        memcpy(model, parent.data, (size_t)DISK * 512);
        cut_write(3 * H6_DIFF_BLOCK + 8, 10);
        cut_write(9, 4);
    }
    printf("power cuts in writes: ok (%ld cuts so far)\n", cuts);
}

static void several_writes(void)
{
    static const uint32_t where[][2] = { { 0, 3 }, { 20, 130 }, { H6_DIFF_BLOCK - 2, 5 }, { 2 * H6_DIFF_BLOCK + 77, 1 },
                                         { DISK - 70, 70 }, { 400, 1 }, { 402, 1 } };
    for (unsigned i = 0; i < sizeof where / sizeof where[0]; i++)
        check(!write_at(where[i][0], where[i][1]), "write");
}

static void test_cut_revert(void)
{
    setup(SIDE);
    create();
    open_ok();
    several_writes();
    snapshot();
    uint8_t *changed = malloc((size_t)DISK * 512);
    memcpy(changed, model, (size_t)DISK * 512);
    long half = 0;
    for (long k = 0;; k++) {
        restore();
        open_ok();
        budget = k;
        int err = h6_diff_revert(&d);
        int cut = dead;
        power_on();
        /* a look at what is there writes nothing and says whether a revert is half done */
        if (cut) {
            uint32_t before = side.writes, of_parent = parent.writes;
            h6_diff_file_t s = as_file(&side), p = as_file(&parent);
            check(!h6_diff_peek(&d, &s, &p), "peek after a cut revert");
            check(side.writes == before && parent.writes == of_parent, "peek wrote");
            if (h6_diff_reverting(&d)) {
                check(h6_diff_write(&d, 0, 1, buffer) != 0, "written though a revert is half done");
                half++;
            }
        }
        /* cut again while the open carries it through */
        for (long j = 0; cut && j < 4; j++) {
            budget = j;
            try_open();
            int again = dead;
            power_on();
            if (!again)
                break;
        }
        open_ok();
        parent_untouched();
        /* all reverted or none of it, never some */
        check(!h6_diff_read(&d, 0, 1, buffer), "read");
        int reverted = !memcmp(buffer, parent.data, 512);
        memcpy(model, reverted ? parent.data : changed, (size_t)DISK * 512);
        verify("after a cut revert");
        if (!cut) {
            check(!err && reverted, "a whole revert");
            break;
        }
        cuts++;
    }
    free(changed);
    check(half > 0, "no cut left a revert half done");
    printf("power cuts in revert: ok (%ld looked at half done)\n", half);
}

static void test_cut_merge(void)
{
    for (backwards = 0; backwards < 2; backwards++) {
        int way = backwards;
        setup(SIDE);
        backwards = way;
        create();
        open_ok();
        several_writes();
        snapshot();
        for (long k = 0;; k++) {
            restore();
            open_ok();
            budget = k;
            parent_allowed = 1;
            int more;
            while ((more = h6_diff_merge_step(&d)) == 1)
                ;
            int cut = dead;
            power_on();
            parent_allowed = 0;
            open_ok();
            verify("after a cut merge");
            check(!memcmp(parent.data + (size_t)DISK * 512, original + (size_t)DISK * 512, 512), "parent footer");
            if (!cut) {
                check(!more, "a whole merge");
                check(!memcmp(parent.data, model, (size_t)DISK * 512), "merged");
                break;
            }
            cuts++;
            if (h6_diff_merging(&d)) {
                check(h6_diff_write(&d, 0, 1, data) == H6_DIFF_MERGING, "written during a merge");
                check(h6_diff_revert(&d) == H6_DIFF_MERGING, "reverted during a merge");
                if (k % 5 == 0) {           /* and cut once more */
                    budget = rnd(80);
                    parent_allowed = 1;
                    while (h6_diff_merge_step(&d) == 1)
                        ;
                    power_on();
                    parent_allowed = 0;
                    open_ok();
                    verify("after a second cut");
                }
                finish_merge();
                verify("merge finished later");
            } else {
                /* cut before the merge began, or after it ended: parent as it was, or wholly merged */
                if (memcmp(parent.data, original, (size_t)parent.sectors * 512)) {
                    check(!memcmp(parent.data, model, (size_t)DISK * 512), "neither merged nor not");
                    memcpy(original, parent.data, (size_t)parent.sectors * 512);
                }
            }
        }
    }
    printf("power cuts in merge: ok (%ld cuts in all)\n", cuts);
}

static void test_cut_create(void)
{
    for (int over = 0; over < 2; over++) {      /* over a file never used, and over an earlier checkpoint */
        setup(SIDE);
        if (over) {
            create();
            open_ok();
            several_writes();
        } else {
            memset(side.data, 0, (size_t)side.sectors * 512);
        }
        uint8_t *changed = malloc((size_t)DISK * 512);
        memcpy(changed, model, (size_t)DISK * 512);
        memcpy(model, parent.data, (size_t)DISK * 512);
        snapshot();
        for (long k = 0;; k++) {
            restore();
            h6_diff_file_t s = as_file(&side), p = as_file(&parent);
            budget = k;
            int err = h6_diff_create(&d, &s, &p, "drive.vhd", ID, 0);
            int cut = dead;
            power_on();
            int got = try_open();
            parent_untouched();
            if (!cut) {
                check(!err && !got, "create");
                verify("created");
                break;
            }
            cuts++;
            if (got == H6_DIFF_BLANK)
                continue;
            check(!got, "after a cut create, open says %d (k %ld, over %d)", got, k, over);
            /* the old one whole, or the new one whole */
            check(!h6_diff_read(&d, 0, 1, buffer), "read");
            memcpy(model, memcmp(buffer, parent.data, 512) ? changed : parent.data, (size_t)DISK * 512);
            verify("after a cut create");
        }
        free(changed);
    }
    printf("power cuts in create: ok\n");
}

/* ---- calls that fail while the power stays on ---- */

static void test_errors(int rounds)
{
    setup(SIDE);
    create();
    open_ok();
    int failed = 0;
    for (int i = 0; i < rounds; i++) {
        uint32_t lba, n;
        somewhere(&lba, &n, 100);
        if (rnd(100) == 0) {
            check(!h6_diff_revert(&d), "revert");
            memcpy(model, parent.data, (size_t)DISK * 512);
        }
        if (rnd(3) == 0)
            open_ok();                      /* an empty cache, so that bitmaps are read again */
        if (rnd(2)) {
            fail_write = rnd(4);
            fail_landed = rnd(2);
        } else {
            fail_read = rnd(3);
        }
        make_data(lba, n);
        int err = h6_diff_write(&d, lba, n, data);
        fail_write = fail_read = -1;
        if (!err) {
            memcpy(model + (size_t)lba * 512, data, (size_t)n * 512);
        } else {
            check(err == H6_DIFF_IO, "error %d", err);
            failed++;
            if (!h6_diff_sectors(&d))
                open_ok();
            old_or_new(lba, n);             /* with the same handle */
        }
        uint32_t other, m;
        somewhere(&other, &m, 100);
        fail_read = rnd(10) ? -1 : (int)rnd(3);
        if (!h6_diff_read(&d, other, m, buffer))
            check(!memcmp(buffer, model + (size_t)other * 512, (size_t)m * 512), "read after errors");
        fail_read = -1;
        if (i % 100 == 99) {
            verify("errors");
            open_ok();
            verify("errors, opened again");
        }
        if (i % 400 == 399) {
            parent_allowed = 1;
            int more;
            do {
                if (!rnd(5)) {
                    fail_write = rnd(2);
                    fail_landed = rnd(2);
                }
                if (!rnd(9))
                    fail_read = rnd(2);
                more = h6_diff_merge_step(&d);
                fail_write = fail_read = -1;
            } while (more);
            parent_allowed = 0;
            check(!memcmp(parent.data, model, (size_t)DISK * 512), "merged despite errors");
            memcpy(original, parent.data, (size_t)parent.sectors * 512);
            verify("merged despite errors");
        }
        parent_untouched();
    }
    printf("failed calls: ok (%d writes failed of %d)\n", failed, rounds);
}

/* ---- wrong and damaged files ---- */

static void restore_files(void)
{
    restore();
    parent.sectors = DISK + 1;
    side.sectors = SIDE;
}

static void expect(int want, const char *what)
{
    int got = try_open();
    check(got == want, "%s: %d, wanted %d", what, got, want);
    if (got)
        check(!h6_diff_sectors(&d) && h6_diff_read(&d, 0, 1, buffer) && h6_diff_write(&d, 0, 1, data) &&
              h6_diff_revert(&d) && h6_diff_merge_step(&d) < 0, "%s: usable though refused", what);
    restore_files();
}

/* change a field of the footers or the header and put the checksum right */
static void alter_footer(int at, uint64_t v, int n)
{
    uint8_t *ends[2] = { side.data, side.data + (size_t)(side.sectors - 1) * 512 };
    for (int i = 0; i < 2; i++) {
        big(ends[i] + at, v, n);
        sum_at(ends[i], 512, 64);
    }
}

static void alter_header(int at, uint64_t v, int n)
{
    big(side.data + 512 + at, v, n);
    sum_at(side.data + 512, 1024, 36);
}

static void test_damage(int rounds)
{
    setup(SIDE);
    create();
    open_ok();
    several_writes();
    snapshot();
    uint8_t *end = side.data + (size_t)(SIDE - 1) * 512;
    uint8_t *pfoot = parent.data + (size_t)DISK * 512;

    side.data[100] ^= 1;
    expect(0, "the footer copy damaged");
    end[100] ^= 1;
    expect(0, "the last footer damaged");
    side.data[100] ^= 1;
    end[100] ^= 1;
    expect(H6_DIFF_BAD, "both footers damaged");
    memset(side.data, 0, 512);
    memset(end, 0, 512);
    expect(H6_DIFF_BLANK, "no footers");
    memset(side.data, 0, 512);
    end[0] ^= 1;
    expect(H6_DIFF_BAD, "one gone, one damaged");
    side.data[512 + 100] ^= 1;
    expect(H6_DIFF_BAD, "header damaged");
    side.data[3 * 512 + 9] ^= 1;
    expect(H6_DIFF_BAD, "mark damaged");
    memset(side.data + 3 * 512, 0, 512);
    expect(H6_DIFF_BAD, "mark gone");

    alter_footer(60, 3, 4);
    expect(H6_DIFF_BAD, "not differencing");
    alter_footer(28, 0x77696e20, 4);
    expect(H6_DIFF_FOREIGN, "made by Windows");
    alter_footer(48, (uint64_t)(DISK - 1) * 512, 8);
    expect(H6_DIFF_PARENT_SIZE, "size");
    alter_footer(68, 99, 1);
    expect(H6_DIFF_BAD, "another checkpoint's mark");
    alter_footer(16, 1024, 8);
    expect(H6_DIFF_BAD, "header elsewhere");

    alter_header(32, 512 * 1024, 4);
    expect(H6_DIFF_BAD, "block size");
    alter_header(28, 2, 4);
    expect(H6_DIFF_BAD, "too few entries");
    alter_header(28, 0x7fffffff, 4);
    expect(H6_DIFF_BAD, "too many entries");
    alter_header(16, 1536, 8);
    expect(H6_DIFF_BAD, "table over the mark");
    alter_header(16, ~0ull - 511, 8);
    expect(H6_DIFF_BAD, "table far away");
    alter_header(16, (uint64_t)SIDE * 512, 8);
    expect(H6_DIFF_BAD, "table past the end");
    alter_header(576 + 16, ~0ull, 8);
    expect(H6_DIFF_BAD, "locator far away");
    alter_header(40, 0, 4);
    expect(H6_DIFF_PARENT_ID, "parent ID in the header");

    pfoot[70] ^= 1;
    sum_at(pfoot, 512, 64);
    expect(H6_DIFF_PARENT_ID, "another parent");
    pfoot[70] ^= 1;
    expect(H6_DIFF_PARENT, "parent footer damaged");
    big(pfoot + 60, 3, 4);
    sum_at(pfoot, 512, 64);
    expect(H6_DIFF_PARENT, "parent not fixed");
    parent.sectors = DISK;
    expect(H6_DIFF_PARENT, "parent cut short");
    side.sectors = 100;
    expect(H6_DIFF_SMALL, "side file tiny");
    side.sectors = SIDE - 2 * WHOLE;        /* cut short: the last footer is gone and a block is outside */
    expect(H6_DIFF_BAD, "side file cut short");

    uint8_t *bat = side.data + 4 * 512;
    big(bat, 0, 4);
    expect(H6_DIFF_BAD, "a block over the headers");
    big(bat, 4, 4);
    expect(H6_DIFF_BAD, "a block over the table");
    big(bat, SIDE - 5, 4);
    expect(H6_DIFF_BAD, "a block past the end");
    big(bat, 0xfffffff0u, 4);
    expect(H6_DIFF_BAD, "a block far away");
    memcpy(bat, bat + 4, 4);
    expect(H6_DIFF_BAD, "two blocks in one place");
    big(bat + 4 * 3, 6, 4);
    expect(H6_DIFF_BAD, "a block over another");
    alter_header(28, 6, 4);
    big(bat + 4 * 5, 6 + 4 * WHOLE, 4);
    expect(H6_DIFF_BAD, "a block beyond the drive");

    /* at random: it may open or not, but it never reaches outside the files nor writes the parent */
    int opened = 0;
    for (int i = 0; i < rounds; i++) {
        int where = rnd(5), many = 1 + rnd(4);
        for (int j = 0; j < many; j++) {
            size_t at = where == 0 ? rnd(512) : where == 1 ? 512 + rnd(1024) : where == 2 ? 3 * 512 + rnd(512)
                        : where == 3 ? 4 * 512 + rnd(24) : (size_t)(SIDE - 1) * 512 + rnd(512);
            side.data[at] = rnd(3) ? (uint8_t)(side.data[at] ^ (1u << rnd(8))) : (uint8_t)rnd(256);
        }
        if (rnd(3)) {                       /* with the checksums made to agree */
            if (where == 0 || where == 4) {
                sum_at(side.data, 512, 64);
                sum_at(end, 512, 64);
            }
            if (where == 1)
                sum_at(side.data + 512, 1024, 36);
            if (where == 2)
                sum_at(side.data + 3 * 512, 512, 12);
        }
        parent_allowed = 0;
        if (!try_open()) {
            uint32_t lba, n;
            opened++;
            somewhere(&lba, &n, 50);
            h6_diff_read(&d, lba, n, buffer);
            h6_diff_write(&d, lba, n, data);
            h6_diff_read(&d, 0, H6_DIFF_BLOCK, buffer);
            h6_diff_percent(&d);
            if (!rnd(10))
                h6_diff_revert(&d);
            if (!rnd(10)) {
                parent_allowed = 1;
                for (int s = 0; s < 200 && h6_diff_merge_step(&d) == 1; s++)
                    ;
            }
        }
        restore_files();
    }
    printf("damaged files: ok (%d of %d random ones still opened)\n", opened, rounds);
}

/* ---- names and limits ---- */

static int huge_rw(void *context, uint32_t lba, uint32_t count, void *to, int write)
{
    uint32_t sectors = *(uint32_t *)context;
    if (write || lba != sectors - 1 || count != 1)
        return -1;
    fixed_footer(to, sectors - 1);
    return 0;
}

static void test_limits(void)
{
    setup(SIDE);
    h6_diff_file_t s = as_file(&side), p = as_file(&parent);
    check(h6_diff_create(&d, &s, &p, "", ID, 0) == H6_DIFF_NAME, "no name");
    check(h6_diff_create(&d, &s, &p, "a\\b.vhd", ID, 0) == H6_DIFF_NAME, "a path");
    check(h6_diff_create(&d, &s, &p, "\xc0\xaf.vhd", ID, 0) == H6_DIFF_NAME, "bad UTF-8");
    check(h6_diff_create(&d, &s, &p, "\xe2\x82", ID, 0) == H6_DIFF_NAME, "cut UTF-8");
    char longest[202];
    memset(longest, 'x', 201);
    longest[201] = 0;
    check(h6_diff_create(&d, &s, &p, longest, ID, 0) == H6_DIFF_NAME, "too long");
    check(!h6_diff_create(&d, &s, &p, longest + 1, ID, 0), "the longest");
    check(!h6_diff_create(&d, &s, &p, "Dr\xc3\xaev\xe2\x82\xac\xf0\x9f\x92\xbe.vhd", ID, 0), "not ASCII");
    open_ok();
    s.sectors = 4 + 2 + WHOLE;              /* one short of one block and the footer */
    check(h6_diff_create(&d, &s, &p, "a.vhd", ID, 0) == H6_DIFF_SMALL, "small");
    s.sectors++;
    check(!h6_diff_create(&d, &s, &p, "a.vhd", ID, 0), "smallest");
    check(!h6_diff_open(&d, &s, &p), "open smallest");
    check(!write_at(1, 1) && write_at(H6_DIFF_BLOCK, 1) == H6_DIFF_FULL, "one block");

    uint32_t sectors = H6_DIFF_DISK_MOST + 2;
    h6_diff_file_t huge = { huge_rw, &sectors, sectors };
    s = as_file(&side);
    check(h6_diff_create(&d, &s, &huge, "a.vhd", ID, 0) == H6_DIFF_BIG, "too big");
    sectors--;
    huge.sectors--;
    /* the largest: 512 sectors of table */
    side.sectors = 4 + H6_DIFF_BAT_SECTORS + 1 + WHOLE + 1;
    side.data = realloc(side.data, (size_t)side.sectors * 512);
    s = as_file(&side);
    check(!h6_diff_create(&d, &s, &huge, "a.vhd", ID, 0) && !h6_diff_open(&d, &s, &huge), "the largest");
    printf("names and limits: ok\n");
}

/* ---- files for windows.ps1 ---- */

static void make(const char *parent_path, const char *side_path, const char *expected_path)
{
    FILE *f = fopen(parent_path, "rb");
    check(f, "%s", parent_path);
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    parent.sectors = size / 512;
    parent.data = malloc(size);
    check(fread(parent.data, 1, size, f) == (size_t)size, "read");
    fclose(f);
    uint32_t disk = parent.sectors - 1;
    model = malloc((size_t)disk * 512);
    memcpy(model, parent.data, (size_t)disk * 512);
    uint32_t blocks = (disk + H6_DIFF_BLOCK - 1) / H6_DIFF_BLOCK;
    side.sectors = 8 + (blocks + 1) * WHOLE + 1;
    side.data = calloc(side.sectors, 512);

    h6_diff_file_t s = as_file(&side), p = as_file(&parent);
    const char *name = strrchr(parent_path, '/');
    name = name ? name + 1 : parent_path;
    int err = h6_diff_create(&d, &s, &p, name, ID, 0x32000000);
    check(!err, "create: %d", err);
    check(!h6_diff_open(&d, &s, &p), "open");
    for (int i = 0; i < 600; i++) {
        uint32_t lba = rnd(8) ? rnd(disk) : (1 + rnd(blocks - 1)) * H6_DIFF_BLOCK - 5;
        if (!rnd(10))
            lba = disk - 1 - rnd(20);
        uint32_t n = 1 + rnd(i % 50 ? 12 : 300);
        if (n > disk - lba)
            n = disk - lba;
        check(!write_at(lba, n), "write");
    }
    f = fopen(side_path, "wb");
    check(f && fwrite(side.data, 512, side.sectors, f) == side.sectors && !fclose(f), "%s", side_path);
    f = fopen(expected_path, "wb");
    check(f && fwrite(model, 512, disk, f) == disk && !fclose(f), "%s", expected_path);
    uint32_t used, total;
    h6_diff_usage(&d, &used, &total);
    printf("made: %u sectors, %u of %u blocks used\n", disk, used, total);
}

int main(int argc, char **argv)
{
    if (argc == 5 && !strcmp(argv[1], "make")) {
        make(argv[2], argv[3], argv[4]);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "fixed")) {   /* a blank fixed VHD with a footer like write_h6.c's */
        uint32_t disk = strtoul(argv[3], 0, 0);
        uint8_t footer[512];
        FILE *f = fopen(argv[2], "wb");
        fixed_footer(footer, disk);
        check(f && !fseek(f, (long)disk * 512, SEEK_SET) && fwrite(footer, 1, 512, f) == 512 && !fclose(f), "fixed");
        return 0;
    }
    unsigned long long seed = argc > 1 ? strtoull(argv[1], 0, 0) : 1;
    rng = seed * 0x9e3779b97f4a7c15ull + 1;
    printf("seed %llu\n", seed);
    test_random(6000);
    test_full();
    test_limits();
    test_cut_writes();
    test_cut_revert();
    test_cut_merge();
    test_cut_create();
    test_errors(1500);
    test_damage(6000);
    printf("ALL PASSED\n");
    return 0;
}
