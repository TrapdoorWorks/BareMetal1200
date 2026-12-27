/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * What joins a checkpoint (diffvhd_h6.c) to the files on the stick (stick_h6.c, share_h6.c, write_h6.c): which drive has
 * one, taking a drive with its side file, and taking, reverting and merging with the Amiga off.
 *
 * The rule that everything here serves: a drive with a checkpoint is its two files together. The drive's own file alone
 * is never attached, deleted, renamed, copied or written by anything but a merge, and a half merged one is used for
 * nothing but finishing the merge. Where it cannot be told whether there is a checkpoint, there is taken to be one.
 *
 * Order on the medium: the layer relies on writes arriving in the order made. The stick is also asked to store what it
 * holds before and after every write of the side file's first four sectors and its last (the footers, the header and
 * the note of what is under way), and before the side file is written after the drive's own file was (a merge: the data
 * must be there before the table forgets it). A stick that does not know the command is taken to keep the order.
 *
 * Nothing here touches the H6, so the file also builds on a PC (cptest/).
 */
#include <stddef.h>
#include <stdint.h>

#include "checkpoint_h6.h"
#include "diffvhd_h6.h"
#include "write_h6.h"

#define SECTOR          512u
#define FULL_MAX        (sizeof "baremetal/" + H6_CP_PATH_MAX)
#define DEPTH_MOST      8       /* folders looked through */
#define STEPS_A_TURN    16      /* of a merge: half a megabyte */
#define WORK            0       /* the unit whose slots an action uses */

extern void *calloc(size_t n, size_t size);

static stick_raw_t drives;              /* for stick_h6.c's slots */
static stick_raw_t raw;                 /* for everything else */
static int (*flush_stick)(void);
static int unsynced;                    /* the drive's own file has been written since the last flush */

/* one of a pair of files, as the layer reads and writes it */
struct end {
    int slot, side;
    uint32_t sectors;
};
struct pair {
    h6_diff_t *d;
    struct end side, parent;
};
static struct pair live[H6_STICK_DRIVES], work;
static uint8_t taken[H6_STICK_DRIVES];  /* h6_cp_attach() took the unit */
static uint8_t layered[H6_STICK_DRIVES];/* with a checkpoint */
static h6_diff_t *looking;              /* for h6_cp_info() */

static int job;
static h6_job_t create;
static char job_path[H6_CP_PATH_MAX + 1];
static uint8_t job_id[16];
static uint32_t job_seconds;

void h6_cp_init(stick_raw_t drive, stick_raw_t files, int (*flush)(void))
{
    drives = drive;
    raw = files;
    flush_stick = flush;
}

/* ---- text ---- */

static uint32_t length_of(const char *s)
{
    uint32_t n = 0;

    while (s[n])
        n++;
    return n;
}

static void copy(void *to, const void *from, uint32_t n)
{
    uint8_t *t = to;
    const uint8_t *f = from;

    while (n--)
        *t++ = *f++;
}

static int say(char *err, uint32_t errlen, const char *why)
{
    uint32_t i = 0;

    for (; why[i] && i + 1 < errlen; i++)
        err[i] = why[i];
    if (errlen)
        err[i] = 0;
    return -1;
}

static int ends(const char *s, const char *end)
{
    uint32_t n = length_of(s), m = length_of(end);

    if (n < m)
        return 0;
    for (uint32_t i = 0; i < m; i++) {
        char c = s[n - m + i];
        if (c >= 'A' && c <= 'Z')
            c += 32;
        if (c != end[i])
            return 0;
    }
    return 1;
}

/* path with its last `drop` characters replaced by end: 1, or 0 if it does not fit */
static int ending(const char *path, uint32_t drop, const char *end, char *out, uint32_t room)
{
    uint32_t n = length_of(path) - drop, m = length_of(end);

    if (n + m + 1 > room)
        return 0;
    copy(out, path, n);
    copy(out + n, end, m + 1);
    return 1;
}

int h6_cp_side_path(const char *path, char *out, uint32_t room)
{
    return ends(path, ".vhd") && ending(path, 4, ".avhd", out, room);
}

/* "baremetal/" and path, in Latin-1 as the stick's names are matched: 1, or 0 if it cannot be */
static int full_path(const char *path, char out[FULL_MAX])
{
    const uint8_t *p = (const uint8_t *)path;
    uint32_t n = sizeof "baremetal/" - 1;

    copy(out, "baremetal/", n);
    while (*p == '/')
        p++;
    while (*p) {
        uint32_t c = *p++;
        if (c >= 0x80) {
            if ((c != 0xc2 && c != 0xc3) || (*p & 0xc0) != 0x80)
                return 0;
            c = (c & 3) << 6 | (*p++ & 0x3f);
        }
        if (n + 1 >= FULL_MAX)
            return 0;
        out[n++] = (char)c;
    }
    out[n] = 0;
    return 1;
}

/* ---- what is on the stick ---- */

static int reader(uint32_t lba, uint32_t count, void *data)
{
    return raw(lba, count, data, 0);
}

static int opened(void)
{
    return raw && !share_open(reader);
}

/* 1 found, 0 not there, -1 trouble. share_open() done */
static int lookup(const char *path, share_entry_t *out)
{
    char full[FULL_MAX];

    return full_path(path, full) ? share_lookup(0, full, out) : 0;
}

static int all_zero(const share_entry_t *file, uint64_t at)
{
    uint8_t sector[SECTOR];

    if (share_read(file, at, sector, SECTOR) != (int32_t)SECTOR)
        return 0;
    for (uint32_t i = 0; i < SECTOR; i++)
        if (sector[i])
            return 0;
    return 1;
}

/* a side file that was never finished, and holds nothing: neither end has a footer, as diffvhd_h6.c judges it */
static int blank(const share_entry_t *file)
{
    return file->size < 2 * SECTOR || (all_zero(file, 0) && all_zero(file, file->size - SECTOR));
}

/* the checkpoint beside the drive at path: 1 and out, 0 none, -1 cannot tell */
static int side_of(const char *path, share_entry_t *out)
{
    char side[H6_CP_PATH_MAX + 2];

    if (!ends(path, ".vhd"))
        return 0;
    if (!h6_cp_side_path(path, side, sizeof side))
        return -1;
    int r = lookup(side, out);
    if (r != 1)
        return r;
    return !out->directory && !blank(out);
}

/* share_h6.c as the layer's reader, for looking: nothing can be written */
static int share_rw(void *context, uint32_t lba, uint32_t count, void *data, int write)
{
    if (write)
        return -1;
    return share_read(context, (uint64_t)lba * SECTOR, data, count * SECTOR) == (int32_t)(count * SECTOR) ? 0 : -1;
}

static const char *why_of(int err)
{
    switch (err) {
    case H6_DIFF_BAD:
        return "the checkpoint file is damaged";
    case H6_DIFF_FOREIGN:
        return "the checkpoint file was not made by this machine";
    case H6_DIFF_PARENT:
        return "the drive is not a fixed VHD";
    case H6_DIFF_PARENT_ID:
        return "the checkpoint belongs to another drive";
    case H6_DIFF_PARENT_SIZE:
        return "the drive's size has changed since the checkpoint";
    case H6_DIFF_SMALL:
        return "the checkpoint file is too small";
    case H6_DIFF_FULL:
        return "the checkpoint is full";
    case H6_DIFF_MERGING:
        return "a merge has begun: it can only be finished";
    default:
        return "the stick cannot be read or written";
    }
}

static h6_diff_t *room_for(h6_diff_t **d)
{
    if (!*d)
        *d = calloc(1, sizeof **d);
    return *d;
}

void h6_cp_info(const char *path, h6_cp_info_t *out)
{
    share_entry_t side, parent;

    out->state = H6_CP_NONE;
    out->percent = 0;
    out->mb = 0;
    out->why = "";
    if (!ends(path, ".vhd") || !opened())
        return;
    int r = side_of(path, &side);
    if (!r)
        return;
    out->state = H6_CP_UNUSABLE;
    out->why = why_of(H6_DIFF_IO);
    if (r < 0)
        return;
    out->mb = (uint32_t)(side.size >> 20);
    r = lookup(path, &parent);
    if (r != 1 || parent.directory) {
        out->why = "its drive is not there";
        return;
    }
    if (side.size % SECTOR || side.valid != side.size || side.size >= 0xffffffffu || parent.size % SECTOR ||
        parent.size >= 0xffffffffu) {
        out->why = why_of(H6_DIFF_BAD);
        return;
    }
    if (!room_for(&looking))
        return;
    h6_diff_file_t s = { share_rw, &side, (uint32_t)(side.size / SECTOR) };
    h6_diff_file_t p = { share_rw, &parent, (uint32_t)(parent.size / SECTOR) };
    r = h6_diff_peek(looking, &s, &p);
    if (r) {
        out->why = why_of(r);
        return;
    }
    out->state = h6_diff_merging(looking) ? H6_CP_MERGING : H6_CP_ACTIVE;
    out->percent = h6_diff_reverting(looking) ? 0 : (uint8_t)h6_diff_percent(looking);
    out->why = "";
}

/* is there a checkpoint in this folder, or in one below it */
static int holds_one(const share_entry_t *folder, int depth)
{
    share_dir_t at;
    share_entry_t entry, parent;
    char name[SHARE_NAME_MAX + 2];
    int r;

    if (share_dir_open(folder, &at))
        return 1;
    while ((r = share_dir_next(&at, &entry)) == 1) {
        if (entry.directory) {
            if (depth < DEPTH_MOST && holds_one(&entry, depth + 1))
                return 1;
        } else if (ends(entry.name, ".avhd") && !blank(&entry)) {
            if (!ending(entry.name, 5, ".vhd", name, sizeof name) || share_lookup(folder, name, &parent))
                return 1;           /* its drive is there, or it cannot be told */
        }
    }
    return r < 0;
}

int h6_cp_protected(const char *path)
{
    share_entry_t entry, other;
    char name[H6_CP_PATH_MAX + 2];

    if (!opened())
        return 1;
    int r = lookup(path, &entry);
    if (r != 1)
        return r < 0;
    if (entry.directory)
        return holds_one(&entry, 0);
    if (ends(path, ".vhd"))
        return side_of(path, &other) != 0;
    if (ends(path, ".avhd") && !blank(&entry)) {
        /* a checkpoint whose drive is gone holds nothing that can be got at here: it may be cleared away */
        if (!ending(path, 5, ".vhd", name, sizeof name))
            return 1;
        return lookup(name, &other) != 0;
    }
    return 0;
}

/* ---- the two files as the layer's ---- */

static void flush(void)
{
    if (flush_stick)
        flush_stick();          /* many sticks do not know the command: nothing to do about that */
    unsynced = 0;
}

static int slot_rw(void *context, uint32_t lba, uint32_t count, void *data, int write)
{
    const struct end *e = context;
    int edge = e->side && write && (lba < 4 || lba + count >= e->sectors);

    if (write && e->side && (edge || unsynced))
        flush();
    int r = h6_stick_file_rw(e->slot, lba, count, data, write);
    if (write && !e->side)
        unsynced = 1;
    if (edge)
        flush();
    return r;
}

/* both files into the unit's two slots: 0, or -1 */
static int map_pair(struct pair *pair, int unit, const share_entry_t *parent, const share_entry_t *side,
                    h6_diff_file_t *s, h6_diff_file_t *p)
{
    pair->parent = (struct end){ unit, 0, h6_stick_file_open(unit, drives, parent) };
    pair->side = (struct end){ H6_STICK_SIDE(unit), 1, h6_stick_file_open(H6_STICK_SIDE(unit), drives, side) };
    if (!pair->parent.sectors || !pair->side.sectors)
        return -1;
    *s = (h6_diff_file_t){ slot_rw, &pair->side, pair->side.sectors };
    *p = (h6_diff_file_t){ slot_rw, &pair->parent, pair->parent.sectors };
    return 0;
}

static void unmap(int unit)
{
    h6_stick_file_close(unit);
    h6_stick_file_close(H6_STICK_SIDE(unit));
}

/* take away the side file at path: 0, or -1. share_open() again after */
static int delete_side(const char *path, char *err, uint32_t errlen)
{
    char side[H6_CP_PATH_MAX + 2], full[FULL_MAX];

    if (!h6_cp_side_path(path, side, sizeof side) || !full_path(side, full))
        return say(err, errlen, "the name is too long");
    int r = h6_delete_file(raw, full, err, errlen);
    flush();
    return r;
}

/* ---- the drives ---- */

/* both files of a unit, ready for reading and writing: 0, or an H6_DIFF_* */
static int layer(int unit, const share_entry_t *file, const share_entry_t *side)
{
    h6_diff_file_t s, p;

    if (!room_for(&live[unit].d) || map_pair(&live[unit], unit, file, side, &s, &p))
        return H6_DIFF_IO;
    return h6_diff_open(live[unit].d, &s, &p);
}

uint32_t h6_cp_attach(int unit, const char *path, const share_entry_t *file)
{
    share_entry_t parent, side;
    char err[8];

    /* not while an action has files in the slots */
    if (unit < 0 || unit >= H6_STICK_DRIVES || job)
        return 0;
    taken[unit] = layered[unit] = 0;
    parent = *file;
    int r = side_of(path, &side);
    if (r < 0)
        return 0;
    if (!r) {
        uint32_t sectors = h6_stick_open_entry(unit, drives, &parent);
        taken[unit] = sectors != 0;
        return sectors;
    }
    if (layer(unit, &parent, &side)) {
        unmap(unit);
        return 0;
    }
    if (h6_diff_merging(live[unit].d)) {
        /* the Amiga is not to have a half merged drive: finish it now */
        while ((r = h6_diff_merge_step(live[unit].d)) == 1)
            ;
        flush();
        unmap(unit);
        if (r)
            return 0;
        int gone = !delete_side(path, err, sizeof err);
        if (!opened())
            return 0;
        if (gone) {
            uint32_t sectors = h6_stick_open_entry(unit, drives, &parent);
            taken[unit] = sectors != 0;
            return sectors;
        }
        /* the empty checkpoint would not go: the drive is had through it */
        if (side_of(path, &side) != 1 || layer(unit, &parent, &side)) {
            unmap(unit);
            return 0;
        }
    }
    taken[unit] = layered[unit] = 1;
    return h6_diff_sectors(live[unit].d);
}

int h6_cp_rw(int unit, uint32_t lba, uint32_t count, uint8_t *data, int write)
{
    if (unit < 0 || unit >= H6_STICK_DRIVES)
        return -1;
    if (!layered[unit])
        return h6_stick_rw(unit, lba, count, data, write);
    int r = write ? h6_diff_write(live[unit].d, lba, count, data) : h6_diff_read(live[unit].d, lba, count, data);
    return r ? -1 : 0;
}

void h6_cp_close(void)
{
    for (int u = 0; u < H6_STICK_DRIVES; u++)
        taken[u] = layered[u] = 0;
    h6_stick_close();
}

int h6_cp_attached(int unit, uint32_t *percent)
{
    if (unit < 0 || unit >= H6_STICK_DRIVES || !layered[unit])
        return 0;
    *percent = h6_diff_percent(live[unit].d);
    return 1;
}

/* ---- the actions ---- */

/* may an action begin? and the side file's path */
static int may_act(const char *path, char *err, uint32_t errlen)
{
    char side[H6_CP_PATH_MAX + 2];

    if (job)
        return say(err, errlen, "another checkpoint action is under way");
    for (int u = 0; u < H6_STICK_DRIVES; u++)
        if (taken[u])
            return say(err, errlen, "the drives are still attached");
    if (h6_job_active())
        return say(err, errlen, "a file is still being made");
    if (length_of(path) > H6_CP_PATH_MAX || !h6_cp_side_path(path, side, sizeof side))
        return say(err, errlen, "only a fixed .vhd drive can have a checkpoint");
    if (!opened())
        return say(err, errlen, "there is no stick");
    return 0;
}

static int room_for_work(char *err, uint32_t errlen)
{
    return room_for(&work.d) ? 0 : say(err, errlen, "there is no memory for it");
}

/* the checkpoint of the drive at path opened in the working slots: 0, or -1 */
static int open_work(const char *path, char *err, uint32_t errlen)
{
    share_entry_t parent, side;
    h6_diff_file_t s, p;

    if (may_act(path, err, errlen) || room_for_work(err, errlen))
        return -1;
    if (side_of(path, &side) != 1)
        return say(err, errlen, "it has no checkpoint");
    if (lookup(path, &parent) != 1 || parent.directory)
        return say(err, errlen, "the drive is not there");
    if (map_pair(&work, WORK, &parent, &side, &s, &p)) {
        unmap(WORK);
        return say(err, errlen, "the files cannot be used where they are");
    }
    int r = h6_diff_open(work.d, &s, &p);
    if (r) {
        unmap(WORK);
        return say(err, errlen, why_of(r));
    }
    return 0;
}

int h6_cp_take(const char *path, uint32_t mb, const uint8_t id[16], uint32_t seconds, char *err, uint32_t errlen)
{
    share_entry_t parent, side;
    uint8_t footer[SECTOR];
    char beside[H6_CP_PATH_MAX + 2], full[FULL_MAX];

    if (may_act(path, err, errlen) || room_for_work(err, errlen))
        return -1;
    if (mb < H6_CP_MB_LEAST || mb > H6_CP_MB_MOST)
        return say(err, errlen, "the size must be 4 to 4095 MB");
    if (lookup(path, &parent) != 1 || parent.directory)
        return say(err, errlen, "the drive is not there");
    if (parent.size < 2 * SECTOR || share_read(&parent, parent.size - SECTOR, footer, SECTOR) != (int32_t)SECTOR ||
        footer[0] != 'c' || footer[1] != 'o' || footer[2] != 'n' || footer[3] != 'e' || footer[60] || footer[61] ||
        footer[62] || footer[63] != 2)
        return say(err, errlen, "only a fixed .vhd drive can have a checkpoint");
    /* only of a drive the machine takes as it is */
    uint32_t sectors = h6_stick_open_entry(WORK, drives, &parent);
    h6_stick_close();
    if (!sectors)
        return say(err, errlen, "this drive cannot be used by the machine");

    int r = side_of(path, &side);
    if (r < 0)
        return say(err, errlen, "the stick cannot be read");
    if (r)
        return say(err, errlen, "it has a checkpoint already");
    h6_cp_side_path(path, beside, sizeof beside);
    if (lookup(beside, &side) == 1) {           /* one never finished */
        if (side.directory)
            return say(err, errlen, "a folder has the checkpoint's name");
        if (delete_side(path, err, errlen))
            return -1;
    }
    if (!full_path(beside, full))
        return say(err, errlen, "the name is too long");
    if (h6_create_begin(&create, raw, full, mb << 20, err, errlen))
        return -1;
    copy(job_path, path, length_of(path) + 1);
    copy(job_id, id, 16);
    job_seconds = seconds;
    job = H6_CP_TAKING;
    return 0;
}

/* the side file is there, all zeros: make it the checkpoint */
static int finish_take(char *err, uint32_t errlen)
{
    share_entry_t parent, side;
    h6_diff_file_t s, p;
    char leaf[2 * SHARE_NAME_MAX + 1];
    int r = H6_DIFF_IO, n = 0;

    flush();
    if (!opened() || lookup(job_path, &parent) != 1)
        return say(err, errlen, "the stick cannot be read");
    char beside[H6_CP_PATH_MAX + 2];
    h6_cp_side_path(job_path, beside, sizeof beside);
    if (lookup(beside, &side) != 1)
        return say(err, errlen, "the stick cannot be read");
    /* the drive's name as the stick has it: Windows looks for that file beside the checkpoint */
    for (const uint8_t *c = (const uint8_t *)parent.name; *c; c++) {
        if (*c < 0x80)
            leaf[n++] = (char)*c;
        else {
            leaf[n++] = (char)(0xc0 | *c >> 6);
            leaf[n++] = (char)(0x80 | (*c & 0x3f));
        }
    }
    leaf[n] = 0;
    if (!map_pair(&work, WORK, &parent, &side, &s, &p)) {
        r = h6_diff_create(work.d, &s, &p, leaf, job_id, job_seconds);
        flush();
        if (!r)
            r = h6_diff_open(work.d, &s, &p);
    }
    unmap(WORK);
    return r ? say(err, errlen, why_of(r)) : 0;
}

int h6_cp_revert(const char *path, char *err, uint32_t errlen)
{
    if (open_work(path, err, errlen))
        return -1;
    int r = h6_diff_revert(work.d);
    flush();
    unmap(WORK);
    return r ? say(err, errlen, why_of(r)) : 0;
}

int h6_cp_merge(const char *path, char *err, uint32_t errlen)
{
    if (open_work(path, err, errlen))
        return -1;
    copy(job_path, path, length_of(path) + 1);
    job = H6_CP_IN_MERGE;
    return 0;
}

int h6_cp_job(void)
{
    return job;
}

int h6_cp_step(char *err, uint32_t errlen)
{
    if (job == H6_CP_TAKING) {
        int r = h6_job_step(&create, err, errlen);
        if (r == 1)
            return 1;
        job = H6_CP_IDLE;
        if (r)
            return -1;
        if (finish_take(err, errlen)) {
            char why[8];
            if (opened())
                delete_side(job_path, why, sizeof why);
            return -1;
        }
        return 0;
    }
    if (job != H6_CP_IN_MERGE)
        return 0;
    int r = 1;
    for (int i = 0; i < STEPS_A_TURN && r == 1; i++)
        r = h6_diff_merge_step(work.d);
    if (r == 1)
        return 1;
    job = H6_CP_IDLE;
    flush();
    unmap(WORK);
    if (r)
        return say(err, errlen, "the merge stopped: the stick cannot be read or written. Merge again to finish it");
    if (!opened() || delete_side(job_path, err, errlen))
        return say(err, errlen, "merged, but the empty checkpoint file could not be deleted");
    return 0;
}

void h6_cp_cancel(void)
{
    if (job == H6_CP_TAKING)
        h6_job_cancel(&create);
    else if (job == H6_CP_IN_MERGE)
        unmap(WORK);
    job = H6_CP_IDLE;
}

void h6_cp_progress(uint32_t *done, uint32_t *total)
{
    *done = *total = 0;
    if (job == H6_CP_TAKING) {
        *done = h6_job_done(&create) >> 10;
        *total = h6_job_size(&create) >> 10;
    } else if (job == H6_CP_IN_MERGE) {
        h6_diff_merge_progress(work.d, done, total);
    }
}
