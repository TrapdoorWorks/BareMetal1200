/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The timing report. The worst case is what is heard as a stutter.
 */
#include "perf_h6.h"

static struct {
    uint64_t total, worst;
    uint32_t runs;
} jobs[H6_PERF_JOBS];

static const char *const names[H6_PERF_JOBS] = {
    "usb", "chips", "disks", "sound", "network", "api", "menu", "screen",
    "stick-read", "stick-write", "stick-save"
};

void h6_perf_add(int job, uint64_t ticks)
{
    jobs[job].total += ticks;
    jobs[job].runs++;
    if (ticks > jobs[job].worst)
        jobs[job].worst = ticks;
}

const char *h6_perf_get(int job, uint32_t ticks_per_second, uint32_t *runs, uint32_t *average, uint32_t *worst)
{
    if (job < 0 || job >= H6_PERF_JOBS || !ticks_per_second)
        return 0;
    *runs = jobs[job].runs;
    *average = jobs[job].runs ? (uint32_t)(jobs[job].total / jobs[job].runs * 1000000u / ticks_per_second) : 0;
    *worst = (uint32_t)(jobs[job].worst * 1000000u / ticks_per_second);
    return names[job];
}

void h6_perf_reset(void)
{
    for (int i = 0; i < H6_PERF_JOBS; i++) {
        jobs[i].total = jobs[i].worst = 0;
        jobs[i].runs = 0;
    }
}
