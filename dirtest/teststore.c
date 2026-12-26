/* SPDX-License-Identifier: GPL-2.0-only */
/* dirtest with the real writer in the place of its own: put over dirtest/teststore.c */
#include "teststore.h"

const h6_store_t *teststore(teststore_raw_t raw)
{
    /*
     * The images of sharetest/test.c leave FAT entry 1 at zero, which on a real stick says "not shut down cleanly" and
     * which the writer refuses. Put it as a formatter does
     */
    static uint8_t b[512] __attribute__((aligned(64)));
    uint32_t base = 0;

    if (!raw(0, 1, b, 0)) {
        if (b[11] != 0 || b[12] != 2)
            base = b[454] | b[455] << 8 | (uint32_t)b[456] << 16 | (uint32_t)b[457] << 24;
        if (!raw(base, 1, b, 0) && b[82] == 'F') {
            uint32_t fat = base + (b[14] | b[15] << 8);
            if (!raw(fat, 1, b, 0)) {
                b[4] = b[5] = b[6] = 0xff;
                b[7] = 0x0f;
                raw(fat, 1, b, 1);
            }
        }
    }
    return h6_store(raw, 0, 0);
}
