/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A folder drive changes a file with several writes, each some milliseconds, and the Amiga cannot run during one. So the
 * writes of a change are queued here and done one at a time, the Amiga running in between. The stick gets them in the
 * order they were made, so a power cut leaves what one would have left without the queue. Reads are given what waits,
 * and usb_h6.c empties the queue before anyone else writes, so nobody sees a change half made.
 */
#include "queue_h6.h"

#define ENTRIES     256
#define SECTORS     512             /* 256 KB */

static struct entry {
    uint32_t lba, count, at;        /* count 0: a flush */
} entry[ENTRIES];
static uint8_t data_queued[SECTORS * 512];
static uint32_t first, last, filled;       /* entries first..last-1 wait; sectors used of data_queued */
static uint32_t losses, moves;
static int held;
static int (*writer)(uint32_t, uint32_t, void *);
static int (*flusher)(void);

static void copy(uint8_t *to, const uint8_t *from, uint32_t bytes)
{
    for (uint32_t i = 0; i < bytes; i++)
        to[i] = from[i];
}

static void empty(void)
{
    first = last = filled = 0;
}

void h6_queue_init(int (*write)(uint32_t lba, uint32_t count, void *data), int (*flush)(void))
{
    writer = write;
    flusher = flush;
    empty();
}

void h6_queue_hold(int hold)
{
    held = hold;
}

int h6_queue_held(void)
{
    return held;
}

int h6_queue_add(uint32_t lba, uint32_t count, const void *data)
{
    if (last == ENTRIES || !count || count > SECTORS - filled)
        return -1;
    entry[last].lba = lba;
    entry[last].count = count;
    entry[last].at = filled;
    last++;
    copy(data_queued + filled * 512, data, count * 512);
    filled += count;
    return 0;
}

int h6_queue_add_flush(void)
{
    if (last == ENTRIES)
        return -1;
    entry[last].lba = entry[last].count = entry[last].at = 0;
    last++;
    return 0;
}

void h6_queue_over(uint32_t lba, uint32_t count, void *data)
{
    for (uint32_t i = first; i < last; i++) {       /* oldest first: the newest has the last word */
        const struct entry *e = &entry[i];
        uint32_t from = e->lba > lba ? e->lba : lba;
        uint32_t to = e->lba + e->count < lba + count ? e->lba + e->count : lba + count;
        if (from < to)
            copy((uint8_t *)data + (from - lba) * 512, data_queued + (e->at + from - e->lba) * 512, (to - from) * 512);
    }
}

int h6_queue_step(void)
{
    if (first == last)
        return 0;
    const struct entry *e = &entry[first];
    int failed = e->count ? writer(e->lba, e->count, data_queued + e->at * 512) : flusher();
    moves++;
    if (failed) {
        /* a stick that does not take a flush stays in use */
        if (e->count) {
            losses++;
            empty();
            return -1;
        }
    }
    if (++first == last)
        empty();
    return 0;
}

int h6_queue_drain(void)
{
    while (first != last)
        if (h6_queue_step())
            return -1;
    return 0;
}

int h6_queue_pending(void)
{
    return (int)(last - first);
}

void h6_queue_discard(void)
{
    if (first != last)
        losses++;
    empty();
}

uint32_t h6_queue_losses(void)
{
    return losses;
}

uint32_t h6_queue_moves(void)
{
    return moves;
}
