/*
    Copyright © 2020 Michal Schulz <michal.schulz@gmx.de>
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

/* The screen: set up by the boot loader, and passed by Emu68 to the program it runs. Zero without a picture. */
uint16_t *framebuffer;
uint32_t pitch;
uint32_t fb_width;
uint32_t fb_height;

#define SCREEN_W        1280
#define SCREEN_H        720

#define CCU_DE_BGR      0x0300160cUL    /* display engine bus gate (bit 0) and reset (bit 16) */
#define DE_FB_ADDR      0x01101810UL    /* mixer 0, first UI channel: the address it is showing */
#define PL_DATA         0x07022010UL    /* lights: PL6 hard drive, PL7 floppy */

static void map_device(uintptr_t addr)
{
    mmu_map(addr & ~0xfffUL, addr & ~0xfffUL, 0x1000, MMU_ACCESS | MMU_NS | MMU_ALLOW_EL0 | MMU_ATTR_DEVICE, 0);
}

/* The boot loader put the picture in memory near the top. Find it there and keep Emu68 from using that memory. */
static void find_screen(void)
{
    uintptr_t addr;

    map_device(CCU_DE_BGR);
    /* with the display engine off, do not touch its registers */
    if ((rd32le(CCU_DE_BGR) & 0x10001) != 0x10001)
        return;
    map_device(DE_FB_ADDR);
    addr = rd32le(DE_FB_ADDR);

    for (int b = 0; sys_memory[b].mb_Size; b++)
    {
        uintptr_t base = sys_memory[b].mb_Base;

        /* Emu68 takes the top of memory for itself, in 2 MB steps: end this block below the picture */
        if (addr > base && addr < base + sys_memory[b].mb_Size)
        {
            sys_memory[b].mb_Size = (addr - base) & ~0x1fffffUL;

            uintptr_t size = (SCREEN_W * SCREEN_H * 4 + 0xfff) & ~0xfffUL;
            mmu_map(addr, addr, size, MMU_ACCESS | MMU_NS | MMU_ALLOW_EL0 | MMU_ATTR_UNCACHED, 0);

            framebuffer = (uint16_t *)addr;
            pitch = SCREEN_W * 4;
            fb_width = SCREEN_W;
            fb_height = SCREEN_H;
        }
    }
}

void platform_init()
{
    /* the serial port; memory is mapped from the device tree */
    map_device(0x05000000);

    /* the boot loader leaves both drive lights on. Hard drive off: Emu68 got this far */
    map_device(PL_DATA);
    wr32le(PL_DATA, rd32le(PL_DATA) & ~(1 << 6));

    find_screen();

    /* floppy off too: the picture was found */
    if (framebuffer)
        wr32le(PL_DATA, rd32le(PL_DATA) & ~(1 << 7));
}

void platform_post_init()
{

}
