/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A folder drive reads the same few sectors (boot sector, tables, folders) over and over for each file it changes. Short
 * reads are kept here. Every write to the stick goes through usb_h6_disk(), which tells of it, so what is kept stays
 * right. A sector has four places it can be in, so that busy parts of the stick that lie a multiple of the same distance
 * apart do not push each other out; the one longest unused makes way.
 */
#include "kept_h6.h"

#define SETS    1024
#define WAYS    4               /* 2 MB in all */

static uint8_t data_kept[SETS][WAYS][512];
static uint32_t name[SETS][WAYS];       /* the sector's number + 1, 0 for none */
static uint32_t used[SETS][WAYS], turn;

static void copy(uint8_t *to, const uint8_t *from)
{
    for (int k = 0; k < 512; k++)
        to[k] = from[k];
}

/* the way the sector is in, or -1 */
static int where(uint32_t lba)
{
    for (int w = 0; w < WAYS; w++)
        if (name[lba % SETS][w] == lba + 1)
            return w;
    return -1;
}

int h6_kept_read(uint32_t lba, uint32_t count, void *to)
{
    if (count > H6_KEPT_MOST)
        return 0;
    for (uint32_t i = 0; i < count; i++)
        if (where(lba + i) < 0)
            return 0;
    turn++;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t set = (lba + i) % SETS;
        int w = where(lba + i);
        used[set][w] = turn;
        copy((uint8_t *)to + i * 512, data_kept[set][w]);
    }
    return 1;
}

void h6_kept_fill(uint32_t lba, uint32_t count, const void *data)
{
    turn++;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t set = (lba + i) % SETS;
        int w = where(lba + i);
        if (w < 0) {
            w = 0;
            for (int other = 0; other < WAYS; other++) {
                if (!name[set][other]) {
                    w = other;
                    break;
                }
                if (turn - used[set][other] > turn - used[set][w])
                    w = other;
            }
        }
        name[set][w] = lba + i + 1;
        used[set][w] = turn;
        copy(data_kept[set][w], (const uint8_t *)data + i * 512);
    }
}

void h6_kept_written(uint32_t lba, uint32_t count, const void *data)
{
    for (uint32_t i = 0; i < count; i++) {
        int w = where(lba + i);
        if (w >= 0)
            copy(data_kept[(lba + i) % SETS][w], (const uint8_t *)data + i * 512);
    }
}

void h6_kept_drop(uint32_t lba, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        int w = where(lba + i);
        if (w >= 0)
            name[(lba + i) % SETS][w] = 0;
    }
}

void h6_kept_forget(void)
{
    for (int set = 0; set < SETS; set++)
        for (int w = 0; w < WAYS; w++)
            name[set][w] = 0;
}
