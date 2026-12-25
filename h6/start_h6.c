/*
    Copyright © 2020 Michal Schulz <michal.schulz@gmx.de>
    https://github.com/michalsc

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* What Emu68 has to map for the Allwinner H6 (THE A1200). Modelled on src/pine64/start_pbpro.c. */

#include <stdint.h>
#include "chip_h6.h"
#include "usb_h6.h"
#include "devicetree.h"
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

/* in src/aarch64/mmu.c; mmu.h does not declare it */
void mmu_unmap(uintptr_t virt, uintptr_t length);

static void map_device(uintptr_t addr)
{
    mmu_map(addr & ~0xfffUL, addr & ~0xfffUL, 0x1000, MMU_ACCESS | MMU_NS | MMU_ALLOW_EL0 | MMU_ATTR_DEVICE, 0);
}

static uintptr_t screen_addr;
static uintptr_t chip_phys;
static uintptr_t rom_phys;

#define ROM_ADDR        0x00f80000UL
#define ROM_SIZE        0x00080000UL
#define ADF_SIZE        901120          /* a double density disk */

/*
 * The boot loader put the picture near the top of memory, where Emu68 puts its MMU tables, JIT cache and itself.
 * mmu_init() calls this first, while the low 4 GB are still mapped one to one: it returns how much of the block Emu68
 * may use, which ends below the picture.
 */
uintptr_t h6_memory_size(uintptr_t base, uintptr_t size)
{
    /* with the display engine off, do not touch its registers */
    if ((rd32le(CCU_DE_BGR) & 0x10001) != 0x10001)
        return size;

    uintptr_t addr = rd32le(DE_FB_ADDR);

    if (addr <= base || addr >= base + size)
        return size;

    screen_addr = addr;

    /* below the picture, the Amiga's chip memory */
    chip_phys = base + ((addr - base) & ~0x1fffffUL) - H6_CHIP_SIZE;

    /* and below that, a place for a ROM */
    rom_phys = chip_phys - 0x200000;
    return rom_phys - base;
}

static void find_screen(void)
{
    if (!screen_addr)
        return;

    uintptr_t size = (SCREEN_W * SCREEN_H * 4 + 0xfff) & ~0xfffUL;
    mmu_map(screen_addr, screen_addr, size, MMU_ACCESS | MMU_NS | MMU_ALLOW_EL0 | MMU_ATTR_UNCACHED, 0);

    framebuffer = (uint16_t *)screen_addr;
    pitch = SCREEN_W * 4;
    fb_width = SCREEN_W;
    fb_height = SCREEN_H;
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

/* a megabyte for the USB controller, uncached, in the block below the chip memory that also holds the ROM */
static uintptr_t usb_memory(void)
{
    uintptr_t dma = rom_phys + 0x100000;
    mmu_map(dma, dma, 0x100000, MMU_ACCESS | MMU_NS | MMU_ALLOW_EL0 | MMU_ATTR_UNCACHED, 0);
    return dma;
}

static void map_registers(uintptr_t addr, uintptr_t size)
{
    mmu_map(addr, addr, size, MMU_ACCESS | MMU_NS | MMU_ALLOW_EL0 | MMU_ATTR_DEVICE, 0);
}

static void usb_start_h6(void)
{
    map_device(0x03001000);                     /* clocks */
    map_device(0x05210000);                     /* PHY */
    map_registers(0x05200000, 0x10000);         /* the controller */
    usb_h6_power_on();
    usb_h6_init(0x05200000, usb_memory(), 0x100000);
}

/* QEMU's virt machine, started with highmem=off and an xHCI controller on its PCI bus */
static void usb_start_qemu(void)
{
    of_node_t *pcie = dt_find_node("/pcie@10000000");
    of_property_t *reg = pcie ? dt_find_property(pcie, "reg") : NULL;
    const uint8_t *r = reg ? reg->op_value : NULL;

    /* the configuration space must be where it is with highmem=off: address 0x3f000000, as two big-endian words */
    if (!r || r[3] != 0 || r[4] != 0x3f || r[5] != 0 || r[6] != 0 || r[7] != 0)
        return;

    for (int dev = 0; dev < 32; dev++) {
        uintptr_t config = 0x3f000000 + (dev << 15);
        map_device(config);
        if ((rd32le(config + 8) >> 8) != 0x0c0330)
            continue;
        wr32le(config + 0x10, 0x10000000);      /* give the controller an address */
        wr32le(config + 0x14, 0);
        wr32le(config + 4, rd32le(config + 4) | 6);
        map_registers(0x10000000, 0x10000);
        usb_h6_init(0x10000000, usb_memory(), 0x100000);
        return;
    }
}

void platform_post_init()
{
    if (!chip_phys)
        return;

    /* Emu68 leaves the low 16 MB mapped straight through to the H6. Above the chip memory, everything must fault:
     * h6_chip_*() then answers for the chips, and for the places where an A1200 has nothing */
    mmu_unmap(H6_CHIP_SIZE, 0x01000000 - H6_CHIP_SIZE);

    mmu_map(chip_phys, 0, H6_CHIP_SIZE, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_CACHED, 0);
    h6_chip_init(chip_phys, framebuffer);

    /* the interrupt controller: on the H6, or on QEMU's virt machine, where this is tested */
    int qemu = dt_find_node("/intc@8000000") != NULL;
    uintptr_t gicd = qemu ? 0x08000000 : 0x03021000;
    uintptr_t gicc = qemu ? 0x08010000 : 0x03022000;
    map_device(gicd);
    map_device(gicc);
    h6_irq_init(gicd, gicc);

    if (qemu)
        usb_start_qemu();
    else
        usb_start_h6();
}

/*
 * A ROM image starts with 0x1111 or 0x1114 (256 or 512 KB) and a jump; the first long word is also the first stack
 * pointer and the second the first program counter. A 256 KB one is seen twice.
 */
int h6_rom_install(const void *image, uint32_t size)
{
    const uint8_t *p = image;

    uint32_t adf = 0;

    if (size == ROM_SIZE + ADF_SIZE) {
        adf = ADF_SIZE;
        size = ROM_SIZE;
    }
    if (!rom_phys || (size != ROM_SIZE && size != ROM_SIZE / 2))
        return 0;
    if (p[0] != 0x11 || (p[1] != 0x11 && p[1] != 0x14) || p[2] != 0x4e || p[3] != 0xf9)
        return 0;

    uint8_t *rom = (uint8_t *)(0xffffff9000000000UL + rom_phys);
    for (uint32_t i = 0; i < ROM_SIZE; i++)
        rom[i] = p[i % size];

    mmu_map(rom_phys, ROM_ADDR, ROM_SIZE, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED, 0);
    kprintf("[H6] %d KB ROM at 0xF80000\n", (int)(size >> 10));
    if (adf)
        h6_disk_insert(p + ROM_SIZE, adf);
    return 1;
}
