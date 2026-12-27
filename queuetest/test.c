/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * h6/queue_h6.c against a model of the stick: reads show all that has been written, waiting or not, the stick gets the
 * writes in the order they were made, and after a failure none of those behind it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "queue_h6.h"

#define SECTORS 2000
#define LOG     100000

static uint8_t stick[SECTORS][512], wanted[SECTORS][512], data[600][512], got[600][512];
static struct { uint32_t lba, count; uint8_t mark; } made[LOG];
static int added, written, fail, failures;

#define CHECK(x) do { if (!(x)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static int stick_write(uint32_t lba, uint32_t count, void *from)
{
    if (fail)
        return -1;
    CHECK(written < added && made[written].lba == lba && made[written].count == count &&
          ((uint8_t *)from)[0] == made[written].mark);
    written++;
    memcpy(stick[lba], from, count * 512);
    return 0;
}

static int stick_flush(void)
{
    return 0;
}

int main(void)
{
    srand(1);
    h6_queue_init(stick_write, stick_flush);
    uint32_t reads = 0, losses = 0;
    for (long round = 0; round < 60000 && added < LOG; round++) {
        uint32_t n = rand() % 20 ? 1 + rand() % 8 : 1 + rand() % 600;
        uint32_t lba = rand() % (rand() % 2 ? 40 : SECTORS - 600);
        int what = rand() % 100;
        if (what < 30) {
            memset(data, 0, n * 512);
            for (uint32_t i = 0; i < n; i++)
                data[i][0] = data[i][511] = (uint8_t)rand();
            if (!h6_queue_add(lba, n, data)) {
                made[added].lba = lba;
                made[added].count = n;
                made[added].mark = data[0][0];
                added++;
                memcpy(wanted[lba], data, n * 512);
            } else {
                CHECK(n > 512 || h6_queue_pending());
            }
        } else if (what < 35) {
            (void)h6_queue_add_flush();
        } else if (what < 65) {
            memcpy(got, stick[lba], n * 512);
            h6_queue_over(lba, n, got);
            CHECK(!memcmp(got, wanted[lba], n * 512));
            reads++;
        } else if (what < 90) {
            CHECK(!h6_queue_step());
        } else if (what < 96) {
            CHECK(!h6_queue_drain() && !h6_queue_pending() && written == added);
            CHECK(!memcmp(stick, wanted, sizeof stick));
        } else if (what < 98 && h6_queue_pending()) {
            /* the stick fails: what waits is lost, and said to be */
            fail = 1;
            uint32_t before = h6_queue_losses();
            while (h6_queue_pending() && !h6_queue_step())
                ;
            fail = 0;
            CHECK(!h6_queue_pending());
            losses += h6_queue_losses() - before;
            written = added;
            memcpy(wanted, stick, sizeof stick);
        }
    }
    CHECK(reads > 10000 && losses > 100);
    printf("%d writes, %u reads, %u losses, %d failed\n", added, reads, losses, failures);
    return failures != 0;
}
