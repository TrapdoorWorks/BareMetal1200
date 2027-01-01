/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * How long each job around the 68000 takes, average and worst: see perf_h6.c
 */
#ifndef PERF_H6_H
#define PERF_H6_H

#include <stdint.h>

enum {
    H6_PERF_USB, H6_PERF_CHIPS, H6_PERF_DISKS, H6_PERF_SOUND, H6_PERF_NETWORK, H6_PERF_API, H6_PERF_MENU,
    H6_PERF_SCREEN,
    H6_PERF_STICK_READ, H6_PERF_STICK_WRITE, H6_PERF_STICK_FLUSH,   /* one command to the stick each */
    H6_PERF_JOBS
};

/* one run of a job, in timer ticks. With the chips held */
void h6_perf_add(int job, uint64_t ticks);
/* the job's name, and since the last reset: how often, the average and the worst in microseconds */
const char *h6_perf_get(int job, uint32_t ticks_per_second, uint32_t *runs, uint32_t *average, uint32_t *worst);
void h6_perf_reset(void);

/*
 * What the folder drive's packets cost the stick: one request of a packet of this kind (a dp_Type, 0 for the delayed
 * save) made so many read and write commands. With the chips held
 */
#define H6_PERF_KINDS 32
uint32_t h6_perf_runs(int job);
void h6_perf_packet(uint32_t kind, uint32_t reads, uint32_t writes);
/* the i-th kind seen: 1, or 0 when there are no more */
int h6_perf_packets(int i, uint32_t *kind, uint32_t *requests, uint32_t *reads, uint32_t *writes);

#endif
