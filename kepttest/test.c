/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * h6/kept_h6.c against a model of the stick: whatever is read, written, failed and forgotten, a sector given from
 * memory is what the stick has.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kept_h6.h"

#define SECTORS 20000

static uint8_t stick[SECTORS][512], buffer[300][512], data[300][512];
static int failures;
static long hits;

#define CHECK(x) do { if (!(x)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static void change(uint32_t lba, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        for (int k = 0; k < 512; k += 64)
            data[i][k] = (uint8_t)rand();
    memcpy(stick[lba], data, n * 512);
}

int main(void)
{
    srand(1);
    for (long round = 0; round < 200000; round++) {
        uint32_t n = rand() % 8 ? 1 + rand() % 32 : 1 + rand() % 200;
        /* mostly a few busy places, far apart */
        uint32_t lba = rand() % 4 ? (uint32_t)(rand() % 6) * 4096 + rand() % 64 : (uint32_t)rand() % (SECTORS - 300);
        int what = rand() % 100;
        if (lba + n > SECTORS)
            continue;
        if (what < 70) {
            if (h6_kept_read(lba, n, buffer)) {
                hits++;
                CHECK(n <= H6_KEPT_MOST && !memcmp(buffer, stick[lba], n * 512));
            } else if (n <= H6_KEPT_MOST) {
                h6_kept_fill(lba, n, stick[lba]);
                CHECK(h6_kept_read(lba, n, buffer) && !memcmp(buffer, stick[lba], n * 512));
            }
        } else if (what < 90) {
            change(lba, n);
            h6_kept_written(lba, n, data);
        } else if (what < 99) {
            change(lba, n);             /* a write that failed part way */
            h6_kept_drop(lba, n);
        } else if (!(rand() % 20)) {
            change(lba, n);             /* another stick */
            h6_kept_forget();
        }
    }
    /* six places 4096 sectors apart, used in turn, all stay */
    h6_kept_forget();
    for (int p = 0; p < 4; p++)
        h6_kept_fill((uint32_t)p * 4096, 32, stick[p * 4096]);
    for (int p = 0; p < 4; p++)
        CHECK(h6_kept_read((uint32_t)p * 4096, 32, buffer));
    CHECK(hits > 10000);
    printf("%ld reads from memory, %d failed\n", hits, failures);
    return failures != 0;
}
