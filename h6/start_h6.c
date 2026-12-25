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
#include "audio_h6.h"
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
#define PL_CFG          0x07022000UL
#define PL_DATA         0x07022010UL    /* lights: PL6 hard drive, PL7 floppy */
#define PL_BUTTON       (1u << 3)       /* the power button, pulling its bit low */

/* in src/aarch64/mmu.c; mmu.h does not declare it */
void mmu_unmap(uintptr_t virt, uintptr_t length);

static void map_device(uintptr_t addr)
{
    mmu_map(addr & ~0xfffUL, addr & ~0xfffUL, 0x1000, MMU_ACCESS | MMU_NS | MMU_ALLOW_EL0 | MMU_ATTR_DEVICE, 0);
}

static uintptr_t screen_addr;
static uintptr_t chip_phys;
static uintptr_t rom_phys;
static uintptr_t fast_phys;

#define FAST_SIZE       0x00800000UL    /* 8 MB, all that Zorro II has room for */
#define FAST_ADDR       0x00200000UL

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

    /* and below that, the Amiga's fast memory */
    fast_phys = rom_phys - FAST_SIZE;
    return fast_phys - base;
}

/*
 * The fast memory is a Zorro II board, which Kickstart finds and places itself (autoconfig): it reads what the board is
 * from 0xE80000, a nibble in the top half of every other byte, then writes the address the board is to answer at. There
 * is only one place for 8 MB, 0x200000. The identity is that of Emu68's own memory board (src/boards/z2ram.c).
 */
static const uint8_t board_nibbles[0x30] = {
    /* 00 */ 0xe, 0x0,                             /* Zorro II, add to the free memory; 8 MB */
    /* 04 */ 0xe, 0xf,                             /* product 0x10 */
    /* 08 */ 0x7, 0xf, 0xf, 0xf,                   /* memory, in the Zorro II area */
    /* 10 */ 0x9, 0x2, 0x8, 0xc,                   /* manufacturer 0x6d73 */
    /* 18 */ 0xe, 0x1, 0xf, 0x5, 0x1, 0x4, 0x9, 0x7,  /* serial number 0x1e0aeb68 */
    /* 28 */ 0xf, 0xf, 0xf, 0xf, 0xf, 0xf, 0xf, 0xf,
};
static int board_done;

/* 1 if the address was the board's */
int h6_board_read(uint64_t *value, int size, uint64_t far)
{
    if (board_done || !fast_phys || far < 0xe80000 || far > 0xe8ffff)
        return 0;

    uint64_t v = 0;
    for (int i = 0; i < size && i < 8; i++) {
        uint32_t at = (far + i) & 0xffff;
        uint8_t byte = at < 0x40 ? 0xff : 0;
        if (!(at & 1))
            byte = at / 2 < sizeof board_nibbles ? board_nibbles[at / 2] << 4 : (at < 0x40 ? 0xf0 : 0);
        v = v << 8 | byte;
    }
    *value = v;
    return 1;
}

int h6_board_write(uint64_t far)
{
    if (board_done || !fast_phys || far < 0xe80000 || far > 0xe8ffff)
        return 0;

    if (far == 0xe80048) {
        mmu_map(fast_phys, FAST_ADDR, FAST_SIZE, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_CACHED, 0);
        board_done = 1;
        kprintf("[H6] 8 MB of fast memory\n");
    } else if (far == 0xe8004c) {
        board_done = 1;             /* told to keep quiet */
    }
    return 1;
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

/* sound goes out with the picture: only where the boot loader started HDMI */
static void audio_start_h6(void)
{
    if (!framebuffer)
        return;

    uintptr_t memory = rom_phys + 0x80000;          /* above the ROM, below the USB controller's megabyte */
    mmu_map(memory, memory, 0x10000, MMU_ACCESS | MMU_NS | MMU_ALLOW_EL0 | MMU_ATTR_UNCACHED, 0);
    map_device(0x03001000);                         /* clocks */
    map_device(0x03002000);                         /* DMA */
    map_device(0x05091000);                         /* I2S1 */
    map_registers(0x06000000, 0x10000);             /* HDMI */
    h6_audio_init(memory);
}

static int has_button;

/*
 * The floppy light shows DF0's motor, as on an A1200: the drive takes over the motor line (bit 7, low is on) at the
 * moment it is selected (bit 3 going low). Called on every write to CIA-B, with the chips' lock held.
 */
void h6_drive_light(uint8_t prb)
{
    static uint8_t last = 0xff;
    int selected = (last & 0x08) && !(prb & 0x08);

    last = prb;
    if (!has_button || !selected)          /* has_button: this is the real machine, with its lights */
        return;
    if (prb & 0x80)
        wr32le(PL_DATA, rd32le(PL_DATA) & ~(1 << 7));
    else
        wr32le(PL_DATA, rd32le(PL_DATA) | (1 << 7));
}

/*
 * The power button restarts the machine, into the boot loader, which then waits for the button as after a shutdown: one
 * press for Linux, two for the Amiga. It acts when the button is let go: the boot loader would take a button still held
 * for a press of its own.
 */
void h6_power_poll(void)
{
    static uint64_t since;
    static int up_seen, down;
    uint64_t now, hz;

    if (!has_button)
        return;
    __asm__ volatile("mrs %0, CNTVCT_EL0; mrs %1, CNTFRQ_EL0" : "=r"(now), "=r"(hz));

    int low = !(rd32le(PL_DATA) & PL_BUTTON);
    if (low == down) {
        since = now;
        return;
    }
    if (now - since < hz / 33)          /* 30 ms, for the contacts to settle */
        return;
    down = low;
    since = now;
    if (!down && up_seen) {
        kprintf("[H6] power button: restarting\n");
        register uint64_t x0 __asm__("x0") = 0x84000009;     /* PSCI SYSTEM_RESET */
        __asm__ volatile("smc #0" : "+r"(x0) : : "x1", "x2", "x3", "memory");
    }
    if (!down)
        up_seen = 1;                    /* a button held since before the start counts for nothing */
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

    if (qemu) {
        usb_start_qemu();
    } else {
        usb_start_h6();
        audio_start_h6();
        wr32le(PL_CFG, rd32le(PL_CFG) & ~(7u << 12));   /* PL3 an input */
        has_button = 1;
    }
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
