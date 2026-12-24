/*
    Copyright © 2019 Michal Schulz <michal.schulz@gmx.de>
    https://github.com/michalsc

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/
/* What Emu68 has to map for the Allwinner H6 (THE A1200). Modelled on src/pine64/start_pbpro.c. */

#include <stdint.h>
#include "A64.h"
#include "config.h"
#include "support.h"
#include "mmu.h"

void platform_init()
{
    /* the serial port; memory is mapped from the device tree */
    mmu_map(0x05000000, 0x05000000, 0x00001000,
        MMU_ACCESS | MMU_NS | MMU_ALLOW_EL0 | MMU_ATTR_DEVICE, 0);
}

void platform_post_init()
{

}

/* The screen Emu68 passes to the program it runs. Only the Raspberry Pi code defines these; there is no picture on the
 * H6 yet, so they are zero. */
uint16_t *framebuffer;
uint32_t pitch;
uint32_t fb_width;
uint32_t fb_height;
