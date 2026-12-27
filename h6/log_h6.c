/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The log ring. No lock: a writer takes its place with one atomic step, so two cores writing at once interleave their
 * characters as they do on the serial port. A reader may see the newest few characters before they are filled in.
 */
#include "log_h6.h"

static char ring[H6_LOG_SIZE];
static uint32_t count;

void h6_log_put(char c)
{
    ring[__atomic_fetch_add(&count, 1, __ATOMIC_RELAXED) % H6_LOG_SIZE] = c;
}

uint32_t h6_log_read(uint32_t from, char *out, uint32_t max, uint32_t *first)
{
    uint32_t end = __atomic_load_n(&count, __ATOMIC_RELAXED);
    uint32_t have = end - from;

    /* too old, or from a position that has not been reached: from the oldest there is */
    if (have > H6_LOG_SIZE) {
        have = end < H6_LOG_SIZE ? end : H6_LOG_SIZE;
        from = end - have;
    }
    if (have > max)
        have = max;
    for (uint32_t i = 0; i < have; i++)
        out[i] = ring[(from + i) % H6_LOG_SIZE];
    *first = from;
    return have;
}
