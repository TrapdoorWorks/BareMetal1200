/* SPDX-License-Identifier: GPL-2.0-only
 * Test aga/machine/core/src/disk.c on a PC: the head reaches cylinder 82,
 * a DD image ends after cylinder 79.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"

#define DD_SIZE    901120u
#define GUARD      (6 * 11 * 512)        /* tracks 160..165 */
#define TRACK      6334                  /* MFM words */

void aga_logf(aga_t *a, const char *fmt, ...) { (void)a; (void)fmt; }
void aga_intreq_set(aga_t *a, uint16_t bits) { (void)a; (void)bits; }
int aga_dma_enabled(const aga_t *a, uint16_t mask) { (void)a; (void)mask; return 1; }

static int failed;
static void check(int ok, const char *what, int track)
{
    if (!ok) { printf("FAIL: track %d: %s\n", track, what); failed = 1; }
}

static void seek(aga_t *a, int track)
{
    int side = (track & 1) ? 0x04 : 0;               /* SIDE is active low */
    disk_drive_t *dr = &a->dsk->drv[0];
    aga_disk_cia_prb(a, 0xFF);
    aga_disk_cia_prb(a, (uint8_t)(0x77 ^ side));     /* motor on, DF0 */
    while (dr->cyl != track / 2) {
        int out = dr->cyl > track / 2 ? 0x02 : 0;
        uint8_t prb = (uint8_t)((0x75 | out) ^ side);
        aga_disk_cia_prb(a, prb);
        aga_disk_cia_prb(a, prb & 0xFE);             /* STEP */
        aga_disk_cia_prb(a, prb);
    }
    dr->mfm_valid = 0;
    dsk_line_tick(a);
}

static void dma_write_track(aga_t *a)
{
    dsk_write(a, DSKPTH, 0);
    dsk_write(a, DSKPTL, 0);
    dsk_write(a, DSKLEN, 0xC000 | TRACK);
    dsk_write(a, DSKLEN, 0xC000 | TRACK);
    for (int i = 0; i < TRACK && a->dsk->dma_active; i++) dsk_line_tick(a);
}

int main(void)
{
    static uint8_t adf[DD_SIZE], chip[0x10000];
    static const int tracks[] = { 159, 160, 161, 164, 165 };
    aga_t *a = calloc(1, sizeof(aga_t));
    if (!a) return 2;
    a->chip = chip;
    a->chipmask = sizeof(chip) - 1;
    dsk_create(a);

    for (int t = 0; t < (int)(sizeof(tracks) / sizeof(tracks[0])); t++) {
        int track = tracks[t], past = track >= 160;
        if (aga_disk_insert(a, 0, adf, DD_SIZE, 0)) return 2;
        disk_drive_t *dr = &a->dsk->drv[0];
        /* the same image with guard tracks behind it */
        uint8_t *image = malloc(DD_SIZE + GUARD);
        if (!image) return 2;
        memset(image, 0, DD_SIZE);
        memset(image + DD_SIZE, 0x5A, GUARD);
        free(dr->image);
        dr->image = image;

        /* a well-formed MFM track with this number, taken with the image
           declared long enough to hold it */
        dr->size = DD_SIZE + GUARD;
        seek(a, track);
        for (int i = 0; i < TRACK; i++) chip_wr16(a, 2 * i, dr->mfm[i]);
        dr->size = DD_SIZE;

        memset(image + DD_SIZE, 0xC3, GUARD);
        seek(a, track);
        check(dr->mfm_words == TRACK, "track length", track);
        int syncs = 0;
        for (int i = 0; i < dr->mfm_words; i++) syncs += dr->mfm[i] == 0x4489;
        check(syncs == (past ? 0 : 22), "sync words", track);

        if (!past) memset(image + (uint32_t)track * 11 * 512, 0xEE, 11 * 512);
        dma_write_track(a);
        check(!a->dsk->dma_active, "write DMA did not finish", track);
        int touched = 0;
        for (int i = 0; i < GUARD; i++) touched += image[DD_SIZE + i] != 0xC3;
        check(!touched, "wrote past the image", track);
        check(dr->dirty == !past, "dirty flag", track);
        if (!past) check(image[(uint32_t)track * 11 * 512] == 0, "write lost", track);
        else {
            dsk_line_tick(a);
            syncs = 0;
            for (int i = 0; i < dr->mfm_words; i++) syncs += dr->mfm[i] == 0x4489;
            check(!syncs, "dropped write reads back", track);
        }
    }

    dsk_destroy(a);
    free(a);
    puts(failed ? "floppytest: FAILED" : "floppytest: OK");
    return failed;
}
