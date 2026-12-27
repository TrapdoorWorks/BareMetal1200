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

static struct {
    uint32_t kind, requests, reads, writes;
} packets[H6_PERF_KINDS];
static int kinds;

uint32_t h6_perf_runs(int job)
{
    return jobs[job].runs;
}

void h6_perf_packet(uint32_t kind, uint32_t reads, uint32_t writes)
{
    int i = 0;

    while (i < kinds && packets[i].kind != kind)
        i++;
    if (i == H6_PERF_KINDS)
        return;
    if (i == kinds)
        packets[kinds++].kind = kind;
    packets[i].requests++;
    packets[i].reads += reads;
    packets[i].writes += writes;
}

int h6_perf_packets(int i, uint32_t *kind, uint32_t *requests, uint32_t *reads, uint32_t *writes)
{
    if (i < 0 || i >= kinds)
        return 0;
    *kind = packets[i].kind;
    *requests = packets[i].requests;
    *reads = packets[i].reads;
    *writes = packets[i].writes;
    return 1;
}

void h6_perf_reset(void)
{
    kinds = 0;
    for (int i = 0; i < H6_PERF_KINDS; i++)
        packets[i].requests = packets[i].reads = packets[i].writes = 0;
    for (int i = 0; i < H6_PERF_JOBS; i++) {
        jobs[i].total = jobs[i].worst = 0;
        jobs[i].runs = 0;
    }
}
