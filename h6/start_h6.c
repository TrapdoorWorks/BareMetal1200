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
#include "clock_h6.h"
#include "net_host.h"
#include "usb_h6.h"
#include "wifi_h6.h"

int net_present(void);
#include "ecm_h6.h"
#include "net_lwip.h"
#include "audio_h6.h"
#include "devicetree.h"
#include "A64.h"
#include "config.h"
#include "support.h"
#include "mmu.h"
#include "ide_h6.h"
#include "floppy_h6.h"
#include "write_h6.h"
#include "ftp_h6.h"
#include "stick_h6.h"
#include "rtg_h6.h"
#include "setup_h6.h"
#include "share_h6.h"
#include "access_h6.h"
#include "netfile_h6.h"
#include "dosdir_h6.h"
#include "store_h6.h"
#include "bsd_h6.h"
#include "api_h6.h"
#include "checkpoint_h6.h"

/* The screen: set up by the boot loader, and passed by Emu68 to the program it runs. Zero without a picture. */
uint16_t *framebuffer;
uint32_t pitch;
uint32_t fb_width;
uint32_t fb_height;

#define SCREEN_W        1280
#define SCREEN_H        720

#define CCU_DE_BGR      0x0300160cUL    /* display engine bus gate (bit 0) and reset (bit 16) */
#define DE_FB_ADDR      0x01101810UL    /* mixer 0, first UI channel: the address it is showing */
#define DE_DBUFF        0x01100008UL    /* mixer 0: what was written to its registers counts from the next refresh */
#define SCREEN_ROOM     0x00400000UL    /* a 1280x720 picture, rounded up */
#define PL_CFG          0x07022000UL
#define PL_DATA         0x07022010UL    /* lights: PL6 hard drive, PL7 floppy */
#define PL_BUTTON       (1u << 3)       /* the power button, pulling its bit low */
#define PL_FLOPPY       (1u << 7)

/* a note for the boot loader, in an RTC register that survives the reset: wait for the button, or go straight on */
#define THEA_NOTE       0x0700011cUL
#define NOTE_OFF        0x54484f46u
#define NOTE_REBOOT     0x54484541u
#define NOTE_AMIGA      0x5448454du     /* restart, and into this again, not Linux */
/* left at each start by a boot loader that knows NOTE_AMIGA. An older one would take that note for none and wait */
#define THEA_CAN        0x07000118UL
#define CAN_AMIGA       0x54484d31u

/* in src/aarch64/mmu.c; mmu.h does not declare it */
void mmu_unmap(uintptr_t virt, uintptr_t length);

static void map_device(uintptr_t addr)
{
    mmu_map(addr & ~0xfffUL, addr & ~0xfffUL, 0x1000, MMU_ACCESS | MMU_NS | MMU_ALLOW_EL0 | MMU_ATTR_DEVICE, 0);
}

static uintptr_t screen_addr, spare_addr;   /* spare_addr: two more pictures, to draw while one is shown */
static uintptr_t chip_phys;
static uint32_t chip_size = H6_CHIP_SIZE;  /* of this start's configuration */
static uint32_t fast_size;                  /* the same: boards_list() */
static uintptr_t rom_phys;
static uintptr_t ext_phys;                 /* the extended ROM, when there is one */
static uintptr_t fast_phys;
static uintptr_t drive_phys;
static uintptr_t vram_phys;
static uintptr_t z3_phys;                   /* room for the most Zorro III memory there can be */
static uint32_t z3_at, z3_size;             /* where Kickstart has put it, 0 for not yet; and this start's amount */
static uint32_t vram_size;                  /* the card's, as the configuration of this start has it */

#define FAST_SIZE       0x00800000UL    /* 8 MB, all that Zorro II has room for: the most there can be */
#define FAST_ADDR       0x00200000UL

#define Z3_MOST         0x08000000UL    /* 128 MB */
#define EMU68_NEEDS     0x08000000UL    /* more than Emu68 takes at the top of what it is left: itself, tables, JIT cache */

#define ROM_ADDR        0x00f80000UL
#define ROM_SIZE        0x00080000UL
#define EXT_ADDR        0x00e00000UL    /* an extended ROM is seen at both, as Emu68 has it: some are made for the one, */
#define EXT_ADDR2       0x00f00000UL    /* some for the other */
#define ADF_SIZE        901120          /* a double density disk */
#define DRIVE_ROOM      0x04000000UL    /* 64 MB for the hard drive's image, which may grow as it is written */

/*
 * The boot loader put the picture near the top of memory, where Emu68 puts its MMU tables, JIT cache and itself.
 * mmu_init() calls this first, while the low 4 GB are still mapped one to one: it returns how much of the block Emu68
 * may use, which ends below the picture.
 */
/*
 * trapdoor leaves the time here, when it knows it, for the app it starts: a mark, the seconds since 1970 (UTC), the
 * processor's counter at that moment (low, high), and the four added up. Taken away at once, so that it counts only once
 */
#define TIME_LEFT       0x43301000UL
#define TIME_MARK       0x54494d45u     /* "TIME" */
static uint32_t time_left;              /* 0: none */
static uint64_t time_left_at;

static void time_look(void)
{
    uint32_t w[5], sum = 0;
    uint64_t now, hz;

    for (int i = 0; i < 5; i++)
        w[i] = rd32le(TIME_LEFT + 4 * i);
    wr32le(TIME_LEFT, 0);
    for (int i = 0; i < 4; i++)
        sum += w[i];
    __asm__ volatile("mrs %0, CNTPCT_EL0; mrs %1, CNTFRQ_EL0" : "=r"(now), "=r"(hz));
    time_left_at = (uint64_t)w[3] << 32 | w[2];
    /* the counter starts afresh with the processor: one from before a restart is later than now, or long ago */
    if (w[0] == TIME_MARK && w[4] == sum && time_left_at <= now && now - time_left_at < 120 * hz)
        time_left = w[1];
}

uintptr_t h6_memory_size(uintptr_t base, uintptr_t size)
{
    if (base <= TIME_LEFT && TIME_LEFT + 0x1000 <= base + size)
        time_look();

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

    /* and below that, one for an extended ROM */
    ext_phys = rom_phys - 0x200000;

    /* and below that, the Amiga's fast memory */
    fast_phys = ext_phys - FAST_SIZE;

    /* and below that, the hard drive */
    drive_phys = fast_phys - DRIVE_ROOM;

    /* and below that, the graphics card's memory */
    vram_phys = drive_phys - H6_VRAM_MOST;

    /* and below that, the two spare pictures */
    spare_addr = vram_phys - 2 * SCREEN_ROOM;

    /* the Zorro III memory is at the other end: what the boot loader put there is no longer needed once Kickstart runs,
     * and Emu68 only uses the top of the block */
    if (spare_addr - base >= Z3_MOST + EMU68_NEEDS)
        z3_phys = base;
    return spare_addr - base;
}

/*
 * The fast memory is a Zorro II board, which Kickstart finds and places itself (autoconfig): it reads what the board is
 * from 0xE80000, a nibble in the top half of every other byte, then writes the address the board is to answer at. That
 * is 0x200000: the only place for 8 MB, and the first one Kickstart gives a smaller board, as this is the first of them.
 * boards_list() fills in the size. The identity is that of Emu68's own memory board (src/boards/z2ram.c).
 */
static uint8_t board_nibbles[0x30] = {
    /* 00 */ 0xe, 0x0,                             /* Zorro II, add to the free memory; the size */
    /* 04 */ 0xe, 0xf,                             /* product 0x10 */
    /* 08 */ 0x7, 0xf, 0xf, 0xf,                   /* memory, in the Zorro II area */
    /* 10 */ 0x9, 0x2, 0x8, 0xc,                   /* manufacturer 0x6d73 */
    /* 18 */ 0xe, 0x1, 0xf, 0x5, 0x1, 0x4, 0x9, 0x7,  /* serial number 0x1e0aeb68 */
    /* 28 */ 0xf, 0xf, 0xf, 0xf, 0xf, 0xf, 0xf, 0xf,
};
/* more of it, as a Zorro III board: 1 to 128 MB. z3_board() fills in the size */
static uint8_t z3_nibbles[0x30] = {
    /* 00 */ 0xa, 0x0,                             /* Zorro III, add to the free memory; the size */
    /* 04 */ 0xe, 0xa,                             /* product 0x15 */
    /* 08 */ 0x4, 0xf, 0xf, 0xf,                   /* memory, sizes from 16 MB up; how much of it is filled */
    /* 10 */ 0x9, 0x2, 0x8, 0xc,                   /* manufacturer 0x6d73 */
    /* 18 */ 0xe, 0x1, 0xf, 0x5, 0x1, 0x4, 0x9, 0x7,
    /* 28 */ 0xf, 0xf, 0xf, 0xf, 0xf, 0xf, 0xf, 0xf,
};

/*
 * The place a board takes is at least 16 MB. A smaller one says so in a field of its own, how much of its place it fills:
 * by the size codes Zorro II has for 1 to 8 MB, Kickstart 3.1 would take all 16 MB for memory
 */
static void z3_board(uint32_t megabytes)
{
    int step = 0;                                   /* 1, 2, 4 ... 128 MB: 0 to 7 */

    while (1u << step < megabytes)
        step++;
    z3_nibbles[1] = step < 4 ? 0 : step - 4;        /* 16, 32, 64 or 128 MB */
    z3_nibbles[5] = step > 3 ? 0xf : 0xf ^ (step == 3 ? 0xa : 6 + step);    /* all of it, or 1, 2, 4 or 8 MB */
}

/* the boards there are, in the order Kickstart is shown them, and how many it has placed */
enum { BOARD_FAST, BOARD_Z3, BOARD_RTG, BOARD_DIR, BOARD_NET };
static uint8_t boards[5];
static int board_count, board_done;

/* who may be given addresses in it: it is where the 68000 sees it, for this processor too */
static void z3_known(uint32_t at)
{
    z3_at = at;
    h6_rtg_fast32(at, at, at ? z3_size : 0);
    h6_bsd_fast32(at, at, at ? z3_size : 0);
    h6_dosdir_fast32(at, at, at ? z3_size : 0);
}

/* Kickstart has chosen a place */
static void z3_placed(uint32_t at)
{
    uint64_t end = (uint64_t)at + z3_size;

    /* not over the Amiga's first 16 MB, the card's memory, or what this machine has further up */
    if (at < 0x01000000 || end > z3_phys + Z3_MOST || (at < H6_VRAM_ADDR + H6_VRAM_MOST && end > H6_VRAM_ADDR)) {
        kprintf("[H6] no Zorro III memory: it cannot be at 0x%08x\n", at);
        return;
    }
    mmu_map(z3_phys, at, z3_size, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_CACHED, 0);
    z3_known(at);
    kprintf("[H6] %d MB of Zorro III memory at 0x%08x\n", (int)(z3_size >> 20), at);
}

/* which there are follows the configuration */
static void boards_list(void)
{
    const h6_config_t *config = h6_setup();

    board_count = 0;
    vram_size = config->graphicscard ? config->rtgmem * 0x100000u : 0;
    fast_size = config->fastmem * 0x100000u;
    if (fast_size) {
        /* Zorro II's codes: 5, 6, 7 are 1, 2, 4 MB, and 0 is 8 */
        board_nibbles[1] = config->fastmem == 8 ? 0 : config->fastmem == 4 ? 7 : 4 + config->fastmem;
        boards[board_count++] = BOARD_FAST;
    }
    z3_size = z3_phys ? config->z3mem * 0x100000u : 0;
    if (z3_size) {
        z3_board(config->z3mem);
        boards[board_count++] = BOARD_Z3;
    }
    if (config->graphicscard)
        boards[board_count++] = BOARD_RTG;
    if (h6_dosdir_present())
        boards[board_count++] = BOARD_DIR;
    if (h6_bsd_present())
        boards[board_count++] = BOARD_NET;
    h6_bsd_memory(0, FAST_ADDR + fast_size,     /* without any, the end of chip memory */
                  config->graphicscard ? H6_VRAM_ADDR : 0, vram_size);
    /* the memory the directory drive may be asked to read and write */
    h6_dosdir_memory(0, FAST_ADDR + fast_size);
    h6_rtg_amiga(FAST_ADDR + fast_size);
}

void h6_boards_reset(void)
{
    if (board_done) {
        mmu_unmap(FAST_ADDR, FAST_SIZE);        /* what is in it stays, for when it is mapped again */
        mmu_unmap(H6_VRAM_ADDR, H6_VRAM_MOST);
    }
    if (z3_at && z3_at != z3_phys)              /* there it lies where Emu68 has all memory mapped anyway */
        mmu_unmap(z3_at, z3_size);
    z3_known(0);
    board_done = 0;
    h6_rtg_reset();
    h6_dosdir_reset();
    h6_bsd_allow_network(!h6_setup_active() || h6_setup()->network);
    h6_bsd_reset();
    boards_list();
}

/* a byte of the Amiga's chip or fast memory for the network API, or 0: nothing else is to be read */
const volatile uint8_t *h6_amiga_ram(uint32_t address)
{
    uintptr_t phys = 0;

    if (address < H6_CHIP_SIZE && chip_phys)
        phys = chip_phys + (address & (chip_size - 1));
    else if (fast_phys && address >= FAST_ADDR && address < FAST_ADDR + fast_size)
        phys = fast_phys + (address - FAST_ADDR);
    else if (z3_at && address >= z3_at && address - z3_at < z3_size)
        phys = z3_phys + (address - z3_at);
    return phys ? (const volatile uint8_t *)(0xffffff9000000000UL + phys) : 0;
}

/* 1 if the address was a board's */
int h6_board_read(uint64_t *value, int size, uint64_t far)
{
    if (h6_rtg_address(far)) {
        *value = h6_rtg_read(far, size);
        return 1;
    }
    if (h6_dosdir_address(far)) {
        *value = h6_dosdir_read(far, size);
        return 1;
    }
    if (board_done >= board_count || !fast_phys || far < 0xe80000 || far > 0xe8ffff)
        return 0;

    const uint8_t *nibbles = boards[board_done] == BOARD_FAST ? board_nibbles :
                             boards[board_done] == BOARD_Z3 ? z3_nibbles :
                             boards[board_done] == BOARD_RTG ? h6_rtg_nibbles :
                             boards[board_done] == BOARD_DIR ? h6_dosdir_nibbles : h6_bsd_nibbles;
    uint64_t v = 0;
    for (int i = 0; i < size && i < 8; i++) {
        uint32_t at = (far + i) & 0xffff;
        uint8_t byte = at < 0x40 ? 0xff : 0;
        if (!(at & 1))
            byte = at / 2 < sizeof board_nibbles ? nibbles[at / 2] << 4 : (at < 0x40 ? 0xf0 : 0);
        v = v << 8 | byte;
    }
    *value = v;
    return 1;
}

int h6_board_write(uint64_t value, int size, uint64_t far)
{
    if (h6_rtg_address(far)) {
        h6_rtg_write(far, value, size);
        return 1;
    }
    if (board_done >= board_count || !fast_phys || far < 0xe80000 || far > 0xe8ffff)
        return 0;

    if (boards[board_done] == BOARD_Z3 && far != 0xe8004c) {
        /* a Zorro III board takes bits 31..16 as one word */
        if (far == 0xe80044 && size >= 2) {
            board_done++;
            z3_placed((uint32_t)((value >> (8 * (size - 2))) & 0xffff) << 16);
        }
    } else if (far == 0xe80048) {
        /* the byte written is bits 23..16 of the board's address */
        uint32_t placed = (uint32_t)((value >> (8 * (size - 1))) & 0xff) << 16;
        if (boards[board_done] == BOARD_FAST) {
            mmu_map(fast_phys, FAST_ADDR, fast_size, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_CACHED, 0);
            kprintf("[H6] %d MB of fast memory at 0x%08x\n", (int)(fast_size >> 20), placed);
        } else if (boards[board_done] == BOARD_RTG) {
            mmu_map(vram_phys, H6_VRAM_ADDR, vram_size,
                    MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_CACHED, 0);
            h6_rtg_memory((const void *)(0xffffff9000000000UL + vram_phys), vram_size);
            h6_rtg_placed(placed);
        } else if (boards[board_done] == BOARD_DIR) {
            h6_dosdir_placed(placed);
        } else {
            h6_bsd_placed(placed);
        }
        board_done++;
    } else if (far == 0xe8004c) {
        board_done++;               /* told to keep quiet */
    }
    return 1;
}

/* chip_h6.c draws into one of three pictures and shows it when it is whole: 0 the boot loader's, 1 and 2 the spares */
volatile uint32_t *h6_screen_buffer(int i)
{
    if (!screen_addr)
        return 0;
    return (volatile uint32_t *)(i ? spare_addr + (uintptr_t)(i - 1) * SCREEN_ROOM : screen_addr);
}

/* from the next refresh. framebuffer follows, for the API's screenshot */
void h6_screen_show(volatile uint32_t *picture)
{
    if (framebuffer == (uint16_t *)picture)
        return;
    framebuffer = (uint16_t *)picture;
    wr32le(DE_FB_ADDR, (uint32_t)(uintptr_t)picture);
    wr32le(DE_DBUFF, 1);
}

static void find_screen(void)
{
    if (!screen_addr)
        return;

    uintptr_t size = (SCREEN_W * SCREEN_H * 4 + 0xfff) & ~0xfffUL;
    mmu_map(screen_addr, screen_addr, size, MMU_ACCESS | MMU_NS | MMU_ALLOW_EL0 | MMU_ATTR_UNCACHED, 0);
    mmu_map(spare_addr, spare_addr, 2 * SCREEN_ROOM, MMU_ACCESS | MMU_NS | MMU_ALLOW_EL0 | MMU_ATTR_UNCACHED, 0);
    map_device(DE_DBUFF);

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

/* how far the start is: on the TV, and in the log with the time it has taken */
static uint64_t counter_now(uint64_t *hz);
static uint64_t began;
static int percent, splash_on;

static void stage(const char *what, int at)
{
    uint64_t hz, now = counter_now(&hz);

    if (!began)
        began = now;
    percent = at;
    kprintf("[BOOT] %u ms: %s\n", (unsigned)((now - began) * 1000 / hz), what);
    if (framebuffer) {
        splash_on = 1;
        h6_menu_splash((volatile uint32_t *)framebuffer, what, at);
    }
}

/* from usb_h6.c, for each socket looked at */
void usb_h6_found(void)
{
    if (splash_on && percent < 55)
        h6_menu_splash((volatile uint32_t *)framebuffer, 0, percent += 4);
}

static void usb_start_h6(void)
{
    map_device(0x03001000);                     /* clocks */
    map_device(0x05210000);                     /* PHY */
    map_registers(0x05200000, 0x10000);         /* the controller */
    /* the leftmost socket (EHCI0) and the floppy drive's (EHCI3) */
    map_device(0x05100000);                     /* PHY 0 */
    map_device(0x05101000);                     /* EHCI0 and its PHY's other registers */
    map_device(0x05311000);                     /* EHCI3, likewise */
    usb_h6_power_on_ehci();
    usb_h6_power_on();
    usb_h6_begin(0x05200000, usb_memory(), 0x100000);
    usb_h6_add(0x05101000, 0x05101400);         /* the second: a mouse or keyboard straight in one of the two */
    usb_h6_add(0x05311000, 0x05311400);
    usb_h6_scan();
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

static int stick_raw(uint32_t lba, uint32_t count, void *data, int write)
{
    if (!h6_menu_showing())
        h6_audio_disk();                    /* the Amiga's drive or folder, not the menu's own reading */
    return usb_h6_disk(lba, count, data, write);
}

static uint64_t counter_now(uint64_t *hz)
{
    uint64_t now;
    __asm__ volatile("mrs %0, CNTVCT_EL0; mrs %1, CNTFRQ_EL0" : "=r"(now), "=r"(*hz));
    return now;
}

/* when AmigaDOS last wrote to the stick: the power button waits for this to be a while ago */
static uint64_t wrote_at;

void h6_wrote(void)
{
    uint64_t hz;
    wrote_at = counter_now(&hz);
}

static int drive_rw(int unit, uint32_t lba, uint32_t count, uint8_t *data, int write)
{
    int result = h6_cp_rw(unit, lba, count, data, write);    /* h6_stick_rw() without a checkpoint */
    /* a run of clicks, longer for more: here and not only at the stick, as much is read ahead and held */
    for (uint32_t i = 0; i < 3 + count / 4 && i < 10; i++)
        h6_audio_disk();
    uint64_t hz;

    if (write)
        wrote_at = counter_now(&hz);
    return result;
}

/* the files the hard drive units have, as the configuration names them */
static char attached[H6_STICK_DRIVES][H6_CONFIG_PATH_MAX + 1];

static void attached_as(int unit, const char *path)
{
    int i = 0;
    for (; path[i] && i < H6_CONFIG_PATH_MAX; i++)
        attached[unit][i] = path[i];
    attached[unit][i] = 0;
}

static uint8_t fold_latin1(uint8_t c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7) ? c + 32 : c;
}

/* is "used", as a configuration names it, the file at full (share_full), or in the folder there? */
static int holds(const char *full, const char *used)
{
    char used_full[H6_CONFIG_PATH_MAX + 16];
    const char *a = full, *b = used_full;

    if (!used[0])
        return 0;
    if (!share_full(used, used_full, sizeof used_full))
        return 1;                       /* cannot be told: leave it alone */
    while (*a && fold_latin1((uint8_t)*a) == fold_latin1((uint8_t)*b))
        a++, b++;
    return !*a && (!*b || *b == '/');
}

/* dosdir_h6.c, and FTP: is it a disk in a floppy drive, or a folder with one? */
int h6_dosdir_disk(const char *full)
{
    for (int d = 0; d < 4; d++) {
        const char *disk = h6_menu_disk(d);
        /* h6_floppy_boot()'s two lie in baremetal/ itself, though the menu says floppies/ */
        if (holds(full, disk) || (holds("baremetal/floppies/df0.adf", disk) && holds(full, "df0.adf")) ||
            (holds("baremetal/floppies/df1.adf", disk) && holds(full, "df1.adf")))
            return 1;
    }
    return 0;
}

/* ftp_h6.c: what FTP must not change */
int h6_ftp_in_use(const char *path)
{
    static char side[H6_CONFIG_PATH_MAX + 2], full[2 * H6_CONFIG_PATH_MAX];

    if (!share_full(path, full, sizeof full))
        return 1;
    for (int u = 0; u < H6_STICK_DRIVES; u++)
        if (holds(full, attached[u]) ||
            /* nor may a checkpoint be put beside a drive that is attached without one */
            (h6_cp_side_path(attached[u], side, sizeof side) && holds(full, side)))
            return 1;
    if (h6_dosdir_disk(full))
        return 1;
    /* a drive with a checkpoint, attached or not, the checkpoint itself, and a folder with one */
    return usb_h6_disk_sectors() && h6_cp_protected(path);
}

int h6_ftp_screen_busy(void) { return h6_menu_busy(); }
void h6_ftp_reboot(void) { h6_reboot_request(); }

static h6_wifi_network_t joined_to;             /* the network last joined, to go straight back to */
static int joined_before;
static uint32_t wifi_woken;                     /* usb_h6_wifi_generation() of the adapter last woken */
static const char *wifi_said = "Not connected.";     /* for the Network page */
static uint64_t join_at;                        /* Join now was pressed: when to do it, after the screen has said so */
static int wakes_in_a_row;
static const char *d_firmware = "not started";  /* for the details popup: how far the adapter got */
static int d_version = -1, d_revision, d_heard = -1, d_channel, d_signal;
static const char *d_trouble;
static h6_wifi_network_t found[H6_WIFI_NETWORKS];
static int found_count, scan_asked;             /* the Scan button: until the listening is done */
static int off_for_cable;                       /* Ethernet has the mark: not connected */
static int stay_off;                            /* Disconnect was pressed: until Join now, or the next start */
static enum { AIR_REST, AIR_LISTENS, AIR_JOINS } air;   /* what wifi_step() is in the middle of */
static h6_wifi_network_t heard[H6_WIFI_NETWORKS];       /* while listening: found[] is for the screen */
static int heard_count;
static uint64_t join_began;
static uint64_t cable_by;                       /* until then a cable may still show itself, and go before Wi-Fi */

/* join the network set on the Machine page, if it was heard: wifi_step() sees how it goes. The passphrase is not logged */
static void wifi_join(const h6_wifi_network_t *found, int count)
{
    const char *name, *pass;

    h6_menu_wifi_choose(found, count);
    if (!h6_menu_wifi(&name, &pass)) {
        wifi_said = "Give a network name and passphrase.";
        kprintf("[WIFI] no network and passphrase set: not joining\n");
        return;
    }
    for (int i = 0; i < count; i++) {               /* strongest first */
        uint32_t k = 0;
        while (name[k] && found[i].ssid[k] == name[k])
            k++;
        if (name[k] || found[i].ssid[k])
            continue;
        if (found[i].security != H6_WIFI_WPA2) {
            wifi_said = "Not connected: not a WPA2 network.";
            kprintf("[WIFI] %s is not a WPA2 network\n", name);
            return;
        }
        d_channel = found[i].channel, d_signal = found[i].signal;
        uint64_t hz;
        kprintf("[WIFI] joining %s on channel %d\n", name, found[i].channel);
        joined_to = found[i];
        joined_before = 1;
        join_began = counter_now(&hz);
        h6_wifi_join(&found[i], pass, join_began);
        wifi_said = "Joining...";
        air = AIR_JOINS;
        return;
    }
    wifi_said = "Not connected: that network was not heard.";
    kprintf("[WIFI] %s was not heard\n", name);
}

static void network_start(void);

/* ten seconds are over and it has not joined; the driver goes on trying */
static void wifi_not_joined(void)
{
    h6_wifi_counts_t n;
    uint32_t done, failed;
    int code;

    h6_wifi_counts(&n);
    usb_h6_wifi_sent(&done, &failed, &code);
    wifi_said = "Not connected: check the passphrase.";
    d_trouble = h6_wifi_trouble();
    kprintf("[WIFI] not joined: %s\n", h6_wifi_trouble() ? h6_wifi_trouble() : "no answer yet");
    kprintf("[WIFI] sent %u (refused %u), USB took %u (failed %u, code %d); heard %u from it, %u to us\n",
            n.sent, n.refused, done, failed, code, n.heard, n.to_us);
    kprintf("[WIFI] %u send reports, the last %02x %02x %02x %02x %02x %02x %02x %02x\n", n.reports,
            n.report[0], n.report[1], n.report[2], n.report[3], n.report[4], n.report[5], n.report[6], n.report[7]);
    kprintf("[WIFI] crystal trim %02x, power %02x and %02x\n", n.trim, n.cck, n.ofdm);
}

/* a little more of listening and joining, each turn of the machine: the Amiga runs on meanwhile */
static void wifi_step(void)
{
    static const char *const security[] = { "open", "WEP", "WPA", "WPA2", "WPA3" };
    uint64_t hz, now = counter_now(&hz);

    if (air == AIR_LISTENS) {
        if (h6_wifi_scan_step(heard, &heard_count, H6_WIFI_NETWORKS, 0))
            return;
        air = AIR_REST;
        int count = heard_count;
        for (int i = 0; i < count; i++)
            found[i] = heard[i];
        d_heard = count;
        kprintf("[WIFI] %d networks heard\n", count);
        for (int i = 0; i < count; i++)
            kprintf("[WIFI]   %d dBm  channel %d  %s  %02x:%02x:%02x:%02x:%02x:%02x  %s\n", found[i].signal,
                    found[i].channel, security[found[i].security], found[i].bssid[0], found[i].bssid[1],
                    found[i].bssid[2], found[i].bssid[3], found[i].bssid[4], found[i].bssid[5],
                    found[i].ssid[0] ? found[i].ssid : "(name not told)");
        found_count = count;
        scan_asked = 0;
        if (stay_off) {                         /* listened only: Disconnect still holds */
            wifi_said = "Disconnected.";
            return;
        }
        wifi_join(found, count);
    } else if (air == AIR_JOINS) {
        int in = h6_wifi_joined();
        /* (the network's own turn hands the driver what is heard; until there is one, this does) */
        if (!in && !net_present()) {
            static uint8_t dropped[1514];
            h6_wifi_receive(dropped, sizeof dropped);
        }
        if (!in && now - join_began < 10 * hz)
            return;
        air = AIR_REST;
        if (in) {
            kprintf("[WIFI] joined after %u ms\n", (unsigned)((now - join_began) * 1000 / hz));
            wifi_said = "Not connected: the connection was lost.";
        } else {
            wifi_not_joined();
        }
        if (!net_present())
            network_start();
    }
}

/*
 * wifi_h6.c, stages 1 to 3: if there is an adapter, wake it with the firmware on the stick, and have
 * wifi_step() list what it hears.
 * After a network has been joined once, an adapter that comes back goes straight to it, without listening first.
 */
static void wifi_wake(void)
{
    static uint8_t firmware[H6_WIFI_FIRMWARE_MOST] __attribute__((aligned(64)));
    static h6_wifi_bus_t bus = { usb_h6_wifi_reg, usb_h6_wifi_wait, usb_h6_wifi_receive, usb_h6_wifi_now, 0, usb_h6_wifi_send, 0, 0 };
    static uint32_t firmware_size;
    static int firmware_chip;                   /* which chip's file that is */
    share_entry_t file;
    h6_wifi_info_t info;
    const char *why;

    if (!usb_h6_wifi_present())
        return;
    wifi_woken = usb_h6_wifi_generation();
    d_firmware = "not started";
    d_version = d_heard = -1;
    d_channel = 0;
    d_trouble = 0;
    air = AIR_REST;
    h6_menu_link();                             /* reads what was picked */
    if (!h6_link_wants_wifi()) {
        off_for_cable = 1;
        wifi_said = "Off.";
        return;
    }
    bus.chip = usb_h6_wifi_chip();
    const char *file_name = bus.chip == H6_WIFI_8188CUS ? "firmware/rtl8192cufw_TMSC.bin" : "firmware/rtl8188eufw.bin";
    if (!firmware_size || firmware_chip != bus.chip) {
        firmware_size = 0;
        if (!usb_h6_disk_sectors() || share_open(h6_setup_raw) ||
            h6_config_file(file_name, &file) != 1 || file.size > sizeof firmware ||
            share_read(&file, 0, firmware, (uint32_t)file.size) != (int32_t)file.size) {
            wifi_said = "No firmware on the stick.";
            d_firmware = "no firmware file on the USB drive";
            kprintf("[WIFI] no firmware: put %s on the stick\n", file_name);
            return;
        }
        firmware_size = (uint32_t)file.size;
        firmware_chip = bus.chip;
    }
    bus.out_pipes = usb_h6_wifi_out_pipes();
    if (h6_wifi_wake(&bus, firmware, firmware_size, &info, &why)) {
        d_firmware = why;
        kprintf("[WIFI] %s\n", why);
        return;
    }
    kprintf("[WIFI] firmware %d.%d running, address %02x:%02x:%02x:%02x:%02x:%02x\n", info.version, info.revision,
            info.mac[0], info.mac[1], info.mac[2], info.mac[3], info.mac[4], info.mac[5]);

    if (info.restarted)
        kprintf("[WIFI] its processor had to be reset to start\n");
    d_version = info.version, d_revision = info.revision;
    if (h6_wifi_radio(&why)) {
        d_trouble = why;
        kprintf("[WIFI] %s\n", why);
        return;
    }
    const char *name, *pass;
    if (joined_before && h6_menu_wifi(&name, &pass)) {
        uint32_t k = 0;
        while (name[k] && joined_to.ssid[k] == name[k])
            k++;
        if (!name[k] && !joined_to.ssid[k]) {
            uint64_t hz;
            kprintf("[WIFI] joining %s again on channel %d\n", name, joined_to.channel);
            h6_wifi_join(&joined_to, pass, counter_now(&hz));
            return;                             /* it goes on as the network is polled */
        }
    }
    heard_count = 0;
    h6_wifi_scan_start();
    air = AIR_LISTENS;
    wifi_said = "Listening...";
}

/* on only if the network settings say so */
static void ftp_start_h6(void)
{
    static char text[H6_NET_ROOM];
    int size;

    if (!usb_h6_disk_sectors() || share_open(h6_setup_raw) || (size = h6_netfile_read(text)) < 0)
        return;
    if (h6_ftp_start(usb_h6_disk, text, (uint32_t)size))
        kprintf("[H6] FTP on, port 21\n");
}

/* floppy_h6.c: the settings were changed on the screen */
static int access_due;              /* not at once: the change may have come over the API, which is still answering */

void h6_access_changed(void)
{
    access_due = 1;
}

/* each turn of the machine, after the API's */
void h6_access_poll(void)
{
    if (access_due && h6_api_idle()) {
        access_due = 0;
        h6_api_start();
        ftp_start_h6();
    }
}

/* for the checkpoints' looking and file system writes, which are not the Amiga's drive at work */
static int files_raw(uint32_t lba, uint32_t count, void *data, int write)
{
    return usb_h6_disk(lba, count, data, write);
}

/* a checkpoint action has let go of the drives: they are to be taken again before the Amiga next runs */
static int drives_dirty;

/*
 * floppy_h6.c, with the Amiga off and before a checkpoint is taken, reverted or merged: no drive holds any file. The
 * port goes first, so that nothing the 68000 still had under way reaches the stick. attached[] stays, for FTP
 */
void h6_drives_release(void)
{
    if (!attached[0][0] && !attached[1][0] && !drives_dirty)
        return;                             /* nothing from the stick: perhaps a drive from the ROM file, in memory */
    h6_ide_detach();
    h6_cp_close();
    drives_dirty = 1;
}

/*
 * baremetal/drive.vhd has a checkpoint: as h6_stick_open() chooses, drive.hdf if it can be had, else drive.vhd with its
 * checkpoint, and nothing if that cannot be used. The sectors of unit 0, or 0
 */
static uint32_t checkpointed_from_stick(void)
{
    share_entry_t file;
    uint32_t sectors = 0;

    if (h6_config_file("drive.hdf", &file) == 1 && !file.directory)
        sectors = h6_stick_open_entry(0, stick_raw, &file);
    if (!sectors && h6_config_file("drive.vhd", &file) == 1 && !file.directory)
        sectors = h6_cp_attach(0, "drive.vhd", &file);
    return sectors;
}

/* without a drive in the ROM file, the one on the stick */
static void drive_from_stick(void)
{
    h6_cp_info_t checkpoint;

    drives_dirty = 0;
    if (!usb_h6_disk_sectors())
        return;

    h6_cp_close();
    h6_cp_info("drive.vhd", &checkpoint);
    uint32_t sectors;
    if (checkpoint.state == H6_CP_NONE)
        sectors = h6_stick_open(stick_raw);
    else
        sectors = share_open(h6_setup_raw) ? 0 : checkpointed_from_stick();
    if (!sectors) {
        kprintf("[H6] no drive.hdf or fixed drive.vhd on the stick\n");
        return;
    }
    h6_ide_attach_disk(0, sectors, drive_rw);
    attached_as(0, "drive.hdf");
    attached_as(1, "drive.vhd");
    kprintf("[H6] hard drive from the stick, %d MB\n", (int)(sectors / 2048));
    uint32_t percent;
    if (h6_cp_attached(0, &percent))
        kprintf("[H6] Device 0 has a checkpoint, %d%% full\n", (int)percent);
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
static int light_taken;             /* the floppy light is showing what the power button will do */

/*
 * The floppy light shows DF0's motor, as on an A1200: the drive takes over the motor line (bit 7, low is on) at the
 * moment it is selected (bit 3 going low). Called on every write to CIA-B, with the chips' lock held.
 */
void h6_drive_light(uint8_t prb)
{
    static uint8_t last = 0xff;
    int selected = (last & 0x08) && !(prb & 0x08);

    last = prb;
    if (!has_button || light_taken || !selected)    /* has_button: this is the real machine, with its lights */
        return;
    if (prb & 0x80)
        wr32le(PL_DATA, rd32le(PL_DATA) & ~(1 << 7));
    else
        wr32le(PL_DATA, rd32le(PL_DATA) | (1 << 7));
}

static void floppy_light(int on)
{
    uint32_t v = rd32le(PL_DATA);
    wr32le(PL_DATA, on ? v | PL_FLOPPY : v & ~PL_FLOPPY);
}

/* to the boot loader. Writes to the stick are done when they return; what it still holds in itself it is asked to store */
/* how: 0 to shut down, 1 to restart into this again, 2 to restart into Linux */
static void power_reset(int how)
{
    kprintf("[H6] %s\n", how ? "restarting" : "shutting down");
    if (usb_h6_disk_flush())
        kprintf("[H6] the stick did not take the flush\n");
    map_device(THEA_NOTE);              /* only now: until here the 68000 cannot reach the RTC */
    uint32_t again = rd32le(THEA_CAN) == CAN_AMIGA ? NOTE_AMIGA : NOTE_REBOOT;
    wr32le(THEA_NOTE, how == 2 ? NOTE_REBOOT : how ? again : NOTE_OFF);
    __asm__ volatile("dsb sy");
    register uint64_t x0 __asm__("x0") = 0x84000009;        /* PSCI SYSTEM_RESET */
    __asm__ volatile("smc #0" : "+r"(x0) : : "x1", "x2", "x3", "memory");
}

/*
 * The power button, as under Linux: a tap shuts down (the boot loader then waits for the button), holding it 2 seconds
 * restarts, and the floppy light comes on when it has been held long enough. It acts when the button is let go: the
 * boot loader would take a button still held for a press of its own.
 *
 * AmigaDOS may be in the middle of writing, so the reset waits, with the floppy light blinking, until the stick has had
 * no write for 2 seconds; a program that never stops writing is given 30. Called each turn of the machine, with the
 * chips' lock held, so it never waits here.
 */
static int asked;                   /* 1 to shut down, 2 to restart, 3 to restart into Linux */
static uint64_t asked_at;

/* a restart into Linux, asked for on the settings screen: the same careful one */
void h6_linux_request(void)
{
    uint64_t hz;

    if (!asked) {
        asked = 3;
        asked_at = counter_now(&hz);
    }
}

/* a restart asked for over the network: the same careful one as a long press. From the machine's loop */
void h6_reboot_request(void)
{
    uint64_t hz;

    if (!asked) {
        asked = 2;
        asked_at = counter_now(&hz);
    }
}

void h6_power_poll(void)
{
    static uint64_t since, pressed_at;
    static int up_seen, down;
    uint64_t now, hz;

    if (!has_button && !asked)
        return;
    now = counter_now(&hz);

    if (asked) {
        /* a floppy that still turns may have more to come, but a game may leave one turning: 5 seconds for that */
        if (((!wrote_at || now - wrote_at >= 2 * hz) && !h6_floppy_busy(now - asked_at < 5 * hz)) ||
            now - asked_at >= 30 * hz)
            power_reset(asked - 1);
        else
            floppy_light((now - asked_at) / (hz / 8) & 1);
        return;
    }

    int low = !(rd32le(PL_DATA) & PL_BUTTON);
    if (low == down) {
        since = now;
        if (!down)
            up_seen = 1;                /* a button held since before the start counts for nothing */
        if (down && up_seen && now - pressed_at >= 2 * hz) {
            light_taken = 1;
            floppy_light(1);
        }
    } else if (now - since >= hz / 33) {    /* 30 ms, for the contacts to settle */
        down = low;
        since = now;
        if (down) {
            pressed_at = now;
        } else if (up_seen) {
            asked = now - pressed_at >= 2 * hz ? 2 : 1;
            asked_at = now;
            light_taken = 1;
        }
    }
}

static int net_eth_link_now(void)
{
    return (ecm_h6_present() && ecm_h6_link() != 0) || h6_wifi_joined();
}

/* the network, when an adapter is plugged in: an address by DHCP, or the one set on the Network page */
static void network_start(void)
{
    static net_config_t dhcp = { .lan = 1, .dhcp = 1 };
    const char *name = h6_menu_hostname();
    uint32_t i = 0;

    for (; name[i] && i < sizeof dhcp.hostname - 1; i++)
        dhcp.hostname[i] = name[i];
    dhcp.hostname[i] = 0;
    const char *server = h6_menu_time_server();
    for (i = 0; server[i] && i < sizeof dhcp.ntp - 1; i++)
        dhcp.ntp[i] = server[i];
    dhcp.ntp[i] = 0;
    uint32_t by_hand[4] = { 0 };
    dhcp.dhcp = !h6_menu_address(by_hand);
    dhcp.ip = by_hand[0], dhcp.mask = by_hand[1], dhcp.gateway = by_hand[2], dhcp.dns[0] = by_hand[3];
    /* an adapter is enough: the address is asked for once it has a link. The Amiga finds out at its start whether there is
     * a network at all, so this is not put off until then */
    const char *ssid, *pass;
    if (ecm_h6_present() || h6_wifi_joining() || (usb_h6_wifi_present() && h6_link_wants_wifi() && h6_menu_wifi(&ssid, &pass)))
        h6_net_configure(&dhcp);
}

/*
 * The machine's turn: a Wi-Fi adapter that has come back (pulled out and put in again, or dropped by its socket) has
 * forgotten everything. Waking it takes a moment, during which the Amiga waits; listening and joining do not. A socket that drops it as soon as the
 * radio is on would have that happen for ever, so after a few times in a row it is left alone for a minute.
 */
void h6_wifi_again(void)
{
    static uint64_t last;
    uint32_t now = usb_h6_wifi_generation();
    uint64_t hz, at = counter_now(&hz);

    if (!h6_link_wants_wifi()) {                /* Ethernet has the mark: drop it, and do not connect */
        if (!off_for_cable) {
            off_for_cable = 1;
            join_at = 0;
            air = AIR_REST;
            scan_asked = 0;
            h6_wifi_leave();
            wifi_said = "Off.";
            kprintf("[WIFI] off: Ethernet is in use\n");
        }
        return;
    }
    if (off_for_cable) {                        /* Wi-Fi's turn again */
        off_for_cable = 0;
        wifi_woken = 0;
    }
    if (join_at) {
        if (at < join_at)
            return;
        join_at = 0;
        wakes_in_a_row = 0;
        wifi_woken = 0;
        joined_before = 0;                  /* listen again: the settings may name another network */
    }
    if (air != AIR_REST) {
        if (now == wifi_woken) {
            wifi_step();
            return;
        }
        air = AIR_REST;                     /* it is gone, or came back anew */
    }
    /* just started, with both adapters and neither preferred: the cable goes first, if it turns out to be in */
    if (!wifi_woken && at < cable_by && !scan_asked && ecm_h6_present() && ecm_h6_link() != 1)
        return;
    if (!now || now == wifi_woken || (stay_off && !scan_asked)) {
        scan_asked = 0;
        return;
    }

    if (at - last > 60 * hz)
        wakes_in_a_row = 0;
    if (wakes_in_a_row == 3) {
        wifi_woken = now;
        wifi_said = "The adapter keeps dropping out: try another socket.";
        kprintf("[WIFI] the adapter keeps dropping out: not waking it again, try another socket\n");
        return;
    }
    wakes_in_a_row++;
    wifi_said = "Not connected.";
    kprintf("[WIFI] waking the adapter\n");
    wifi_wake();
    if (air != AIR_LISTENS)
        scan_asked = 0;                         /* it did not get as far as listening */
    last = counter_now(&hz);
    kprintf("[WIFI] that took %u ms\n", (unsigned)((last - at) * 1000 / hz));
    if (!net_present())
        network_start();
}

void h6_wifi_join_now(void)
{
    uint64_t hz, at = counter_now(&hz);

    stay_off = 0;
    wifi_said = "Joining...";
    join_at = at + hz / 2;
}

void h6_wifi_scan_now(void)
{
    uint64_t hz, at = counter_now(&hz);

    found_count = 0;
    scan_asked = 1;
    join_at = at + hz / 2;                      /* the screen shows that it is listening first */
}

int h6_wifi_scanned(void)
{
    return scan_asked ? -1 : found_count;
}

const h6_wifi_network_t *h6_wifi_found(int i)
{
    return &found[i];
}

void h6_wifi_disconnect(void)
{
    stay_off = 1;
    join_at = 0;
    air = AIR_REST;
    scan_asked = 0;
    h6_wifi_leave();
    wifi_said = "Disconnected.";
    kprintf("[WIFI] disconnected from the settings screen\n");
}

static char *add(char *at, char *end, const char *text)
{
    while (*text && at < end)
        *at++ = *text++;
    *at = 0;
    return at;
}

static char *add_number(char *at, char *end, int value)
{
    char digits[12];
    int n = sizeof digits - 1;
    uint32_t v = value < 0 ? -(uint32_t)value : (uint32_t)value;

    digits[n] = 0;
    do
        digits[--n] = (char)('0' + v % 10);
    while (v /= 10);
    if (value < 0)
        digits[--n] = '-';
    return add(at, end, digits + n);
}

void h6_wifi_detail(int what, char out[96])
{
    char *at = out, *end = out + 95;

    out[0] = 0;
    if (what == H6_WIFI_SAY_FIRMWARE) {
        if (d_version < 0) {
            add(at, end, d_firmware);
            return;
        }
        at = add_number(add(at, end, "running, version "), end, d_version);
        add_number(add(at, end, "."), end, d_revision);
    } else if (what == H6_WIFI_SAY_HEARD) {
        if (d_heard >= 0)
            add(add_number(at, end, d_heard), end, " heard");
        else
            add(at, end, d_version < 0 ? "not listened yet" : "not listened for: joined as before");
    } else if (what == H6_WIFI_SAY_YOURS) {
        if (d_channel) {
            at = add_number(add(at, end, "heard on channel "), end, d_channel);
            at = add_number(add(at, end, ", "), end, d_signal);
            add(at, end, d_signal > -60 ? " dBm, good" : d_signal > -75 ? " dBm, fair" : " dBm, weak");
        } else {
            add(at, end, d_heard >= 0 ? "not heard, or not tried" : "");
        }
    } else if (what == H6_WIFI_SAY_JOIN) {
        add(at, end, h6_wifi_joined() ? "joined" : d_trouble ? d_trouble : wifi_said);
    } else {
        h6_wifi_counts_t n;
        h6_wifi_counts(&n);
        at = add_number(add(at, end, "sent "), end, (int)n.sent);
        at = add_number(add(at, end, ", refused "), end, (int)n.refused);
        at = add_number(add(at, end, ", heard "), end, (int)n.heard);
        add_number(add(at, end, ", to us "), end, (int)n.to_us);
    }
}

const char *h6_wifi_result(void)
{
    return wifi_said;
}

/* floppy_h6.c: the name was changed on the screen, or another stick has another */
void h6_network_renamed(void)
{
    network_start();
}

/*
 * The time zone, and the time when trapdoor has left it
 */
static h6_access_t settings;

static void clock_start(void)
{
    static char text[H6_NET_ROOM];
    int size;

    if (usb_h6_disk_sectors() && !share_open(h6_setup_raw) && (size = h6_netfile_read(text)) >= 0) {
        h6_access_parse(&settings, text, (uint32_t)size, 0);
        h6_clock_zone_set(settings.zone);
    }
    if (time_left) {
        uint64_t hz, now = counter_now(&hz);
        h6_clock_start(time_left + (uint32_t)((now - time_left_at) / hz));
        kprintf("[H6] clock set from trapdoor\n");
    }
}

/*
 * As the Amiga is about to start: Kickstart looks for the clock only then, so with a network adapter and no time from
 * trapdoor the Amiga waits for it, 12 seconds at most, or 6 with no link: from a cold start an adapter can need more
 * than 3 to find the other end. Listening for a Wi-Fi network comes on top.
 */
static void clock_wait(void)
{
    if (h6_clock_known())
        return;
    if (!net_present() || settings.ntp[0] == '-')
        return;
    stage("Getting the time from the network", 75);
    uint64_t hz, start = counter_now(&hz), late = 0;
    while (!h6_clock_known()) {
        uint64_t waited = counter_now(&hz) - start;
        if (waited >= 30 * hz)
            break;
        if (air != AIR_REST)                    /* Wi-Fi is being listened for or joined, which ends by itself */
            late = waited;
        waited -= late;
        if (waited >= 12 * hz || (waited >= 6 * hz && !net_eth_link_now()))
            break;
        usb_h6_poll();
        usb_h6_service_ports();
        usb_h6_service_hubs();
        h6_wifi_again();
        net_poll();
        h6_clock_poll();
    }
    kprintf("[H6] clock %s after %u ms%s\n", h6_clock_known() ? "set from the network" : "not set: no time from the network",
            (unsigned)((counter_now(&hz) - start) * 1000 / hz), net_eth_link_now() ? "" : ", no link");
}

/* trapdoor starts an app from its folder on the stick and names it in the device tree; without that, the files are
 * in baremetal/ */
static void home_folder(void)
{
    static char folder[128];
    of_node_t *chosen = dt_find_node("/chosen");
    of_property_t *p = chosen ? dt_find_property(chosen, "trapdoor,app-folder") : NULL;

    if (!p || !p->op_length || p->op_length >= sizeof folder)
        return;
    for (uint32_t i = 0; i < p->op_length; i++)
        folder[i] = ((const char *)p->op_value)[i];
    for (uint32_t n = p->op_length; n-- && (!folder[n] || folder[n] == '/');)
        folder[n] = 0;                      /* no '/' at its end: names are compared with it */
    share_set_home(folder);
    h6_write_set_home(folder);
    h6_stick_set_home(folder);
    h6_store_set_home(folder);
    kprintf("[BOOT] the stick's files are in %s\n", folder);
}

void platform_post_init()
{
    stage("Starting", 5);
    home_folder();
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

    stage("Looking for the USB stick, keyboard and mouse", 10);
    if (qemu) {
        usb_start_qemu();
    } else {
        usb_start_h6();
        audio_start_h6();
        wr32le(PL_CFG, rd32le(PL_CFG) & ~(7u << 12));   /* PL3 an input */
        has_button = 1;
    }
    if (!qemu) {
        /* the chip ID, which the Wi-Fi settings on the stick are locked to */
        uint8_t id[16];
        uint64_t hz;
        map_device(0x03006200);
        for (int i = 0; i < 4; i++) {
            uint32_t w = rd32le(0x03006200 + 4 * i);
            for (int b = 0; b < 4; b++)
                id[4 * i + b] = (uint8_t)(w >> (8 * b));
        }
        h6_menu_secret(id, counter_now(&hz));
        uint64_t seed = 0;
        for (int i = 0; i < 16; i++)
            seed = seed * 131 + id[i];
        h6_write_seed(seed ^ counter_now(&hz));
    }
    h6_cp_init(stick_raw, files_raw, usb_h6_disk_flush);
    /* a stick that was slow to show itself: everything is on it */
    uint64_t hz, slow = counter_now(&hz);
    while (!usb_h6_disk_sectors() && counter_now(&hz) - slow < 2 * hz) {
        usb_h6_poll();
        usb_h6_service_ports();
        usb_h6_service_hubs();
    }
    stage("Starting the network", 60);
    /* nothing here waits for a cable, a Wi-Fi network or an address: that goes on once the Amiga runs */
    if (!h6_menu_link())
        cable_by = counter_now(&hz) + 6 * hz;
    h6_wifi_again();
    network_start();
    h6_menu_access_convert();
    h6_api_start();
    ftp_start_h6();
    clock_start();
}

/*
 * Behind the 512 KB of ROM may come a disk image for DF0, a hard drive image, or both in that order. A hard drive is
 * a VHD or starts with a rigid disk block; anything else of a floppy's size is DF0's.
 */
static int is_drive(const uint8_t *p, uint32_t size)
{
    if (size >= 512 && p[0] == 'c' && p[1] == 'o' && p[2] == 'n' && p[3] == 'e')
        return 1;
    for (uint32_t i = 0; i < 16 && (i + 1) * 512 <= size; i++) {
        const uint8_t *s = p + i * 512;
        if (s[0] == 'R' && s[1] == 'D' && s[2] == 'S' && s[3] == 'K')
            return 1;
    }
    return 0;
}

static void drive_from_stick(void);

/* a ROM into its place: a 256 KB one is seen twice */
static void rom_fill(uintptr_t phys, const uint8_t *p, uint32_t size)
{
    uint8_t *rom = (uint8_t *)(0xffffff9000000000UL + phys);
    for (uint32_t i = 0; i < ROM_SIZE; i++)
        rom[i] = p[i % size];
}

static void rom_put(const uint8_t *p, uint32_t size)
{
    rom_fill(rom_phys, p, size);
}

/* the extended ROM; size 0: none, and nothing is there */
static void ext_put(const uint8_t *p, uint32_t size)
{
    static int mapped;

    if (size)
        rom_fill(ext_phys, p, size);
    if (!mapped == !size)
        return;
    mapped = size != 0;
    h6_bsd_extrom(mapped);
    h6_rtg_extrom(mapped);
    for (int i = 0; i < 2; i++) {
        uintptr_t addr = i ? EXT_ADDR2 : EXT_ADDR;
        if (mapped)
            mmu_map(ext_phys, addr, ROM_SIZE, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED, 0);
        else
            mmu_unmap(addr, ROM_SIZE);
    }
}

/* the hard drives a configuration names; share_open() done */
static void drives_apply(void)
{
    const h6_config_t *config = h6_setup();
    share_entry_t file;

    drives_dirty = 0;
    h6_ide_detach();
    h6_cp_close();
    attached_as(0, "");
    attached_as(1, "");
    for (int unit = 0; unit < H6_IDE_DRIVES; unit++) {
        const char *path = unit ? config->harddrive1 : config->harddrive;
        uint32_t sectors = 0;
        if (!path[0])
            continue;
        if (h6_config_file(path, &file) == 1) {
            if (file.directory)
                continue;               /* a folder: the directory drive's (setup_devices) */
            sectors = h6_cp_attach(unit, path, &file);
        }
        if (sectors) {
            h6_ide_attach_disk(unit, sectors, drive_rw);
            attached_as(unit, path);
            kprintf("[H6] Device %d from the stick, %d MB\n", unit, (int)(sectors / 2048));
            uint32_t percent;
            if (h6_cp_attached(unit, &percent))
                kprintf("[H6] Device %d has a checkpoint, %d%% full\n", unit, (int)percent);
        } else
            kprintf("[H6] Device %d's hard drive cannot be used\n", unit);
    }
}

/* the Kickstart, the hard drive and the disks a configuration names, from the stick */
static void setup_apply(void)
{
    static uint8_t image[ROM_SIZE];
    const h6_config_t *config = h6_setup();
    share_entry_t file;

    if (share_open(h6_setup_raw))
        return;
    int32_t kick = h6_config_file(config->kickstart, &file) == 1 ? h6_config_kick_at(&file) : -1;
    int32_t size = kick >= 0 && file.size < ROM_SIZE ? (int32_t)file.size : (int32_t)ROM_SIZE;
    if (kick >= 0 && share_read(&file, (uint64_t)kick, image, (uint32_t)size) == size)
        rom_put(image, (uint32_t)size);
    else
        kprintf("[H6] the Kickstart could not be read\n");

    /* the extended ROM: the other half of a 1 MB file, or a file of its own */
    uint64_t at = 0;
    int ext = kick >= 0 && file.size == 2 * ROM_SIZE;
    if (ext)
        at = kick ? 0 : ROM_SIZE;
    else if (config->extrom[0]) {
        ext = h6_config_file(config->extrom, &file) == 1 && (file.size == ROM_SIZE || file.size == ROM_SIZE / 2);
        size = (int32_t)file.size;
    }
    if (ext && share_read(&file, at, image, (uint32_t)size) == size) {
        ext_put(image, (uint32_t)size);
        kprintf("[H6] %d KB extended ROM at 0xE00000\n", (int)(size >> 10));
    } else {
        ext_put(0, 0);
        if (ext || config->extrom[0])
            kprintf("[H6] the extended ROM could not be read\n");
    }

    drives_apply();

    h6_floppy_drives(config->floppydrives);
    h6_disk_speed(config->floppyspeed);
    /* all files let go of first, so that one can move from a drive to another and stay writable */
    for (int i = 0; i < config->floppydrives; i++)
        h6_floppy_release(i);
    for (int i = 0; i < config->floppydrives; i++) {
        const char *path = i == 0 ? config->df0 : i == 1 ? config->df1 : i == 2 ? config->df2 : config->df3;
        h6_floppy_set(i, path[0] && h6_config_file(path, &file) == 1 ? &file : 0);
    }
}

/*
 * The CPU speed of the configuration, in 68000 instructions a second, 0 for no limit; Emu68 asks at the start and after
 * each reset (its ExecutionLoop.c, from h6/emu68.patch). The figures are roughly what SysInfo gives for an unexpanded
 * A1200 and A500; instructions are counted, not cycles.
 */
uint32_t h6_speed_rate(void)
{
    static const uint32_t rates[] = { 0, 1300000, 600000 };

    return rates[h6_setup()->cpuspeed];
}

/* the settings that are not files */
static int store_raw(uint32_t lba, uint32_t count, void *data, int write)
{
    return usb_h6_disk(lba, count, data, write);
}

/* a configuration's path to h6_dosdir_keep(), which wants it as the stick has it */
static void keep_file(const char *path)
{
    static char full[H6_CONFIG_PATH_MAX + 16];

    if (path[0] && share_full(path, full, sizeof full))
        h6_dosdir_keep(full);
}

/*
 * The Amiga's chip memory. Less than 2 MB is seen again and again up to there, as on a real machine, whose chips leave the
 * upper address lines out: that is how Kickstart finds out how much there is.
 */
static void chip_memory(uint32_t size)
{
    if (!chip_phys || size == chip_size)
        return;
    chip_size = size;
    mmu_unmap(0, H6_CHIP_SIZE);
    for (uint32_t at = 0; at < H6_CHIP_SIZE; at += size)
        mmu_map(chip_phys, at, size, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_CACHED, 0);
    h6_chip_memory(size);
    kprintf("[H6] %d KB of chip memory\n", (int)(size >> 10));
}

static void setup_devices(void)
{
    const h6_config_t *config = h6_setup();
    static char folder[H6_CONFIG_PATH_MAX + 16];

    chip_memory(config->chipmem * 1024u);
    h6_chip_video(config->ntsc);
    h6_audio_stereo(config->stereo);
    h6_audio_sounds(config->floppyclick, config->hardsound);
    h6_chip_ports(config->port0, config->port1);

    h6_dosdir_folder("");               /* no Shared: of its own */
    /* a folder's name as the stick has it (Latin-1): the file is UTF-8 */
    folder[0] = 0;
    if (h6_setup_active() && config->cd[0] && !share_full(config->cd, folder, sizeof folder))
        folder[0] = 0;
    h6_dosdir_cd(folder);
    /* Device 0 and 1 where they are folders: DH0: and DH1: */
    for (int unit = 0; unit < H6_IDE_DRIVES; unit++) {
        static char drive[H6_CONFIG_PATH_MAX + 16];
        const char *path = unit ? config->harddrive1 : config->harddrive;
        share_entry_t file;
        drive[0] = 0;
        if (h6_setup_active() && path[0] && !share_open(h6_setup_raw) && h6_config_file(path, &file) == 1 &&
            file.directory && !share_full(path, drive, sizeof drive))
            drive[0] = 0;
        h6_dosdir_drive(unit, drive);
        h6_dosdir_read_only(unit, unit ? config->harddrive1readonly : config->harddrivereadonly);
    }
    /* the images the Amiga has as drives are not to be changed through the folder */
    h6_dosdir_keep(0);
    if (h6_setup_active()) {
        static char side[H6_CONFIG_PATH_MAX + 2];
        /* (a folder that is a drive is the Amiga's to change) */
        share_entry_t file;
        for (int unit = 0; unit < H6_IDE_DRIVES; unit++) {
            const char *path = unit ? config->harddrive1 : config->harddrive;
            if (!share_open(h6_setup_raw) && !(h6_config_file(path, &file) == 1 && file.directory))
                keep_file(path);
        }
        if (h6_cp_side_path(config->harddrive, side, sizeof side))
            keep_file(side);
        if (h6_cp_side_path(config->harddrive1, side, sizeof side))
            keep_file(side);
    }
}

/* from the reset, with the chips held: the configuration chosen in the popup, as if the machine had been switched on */
void h6_setup_reset(void)
{
    if (!h6_setup_take()) {
        /* about to run again after a checkpoint action, with nothing chosen anew */
        if (drives_dirty && !h6_machine_stopped()) {
            if (!h6_setup_active())
                drive_from_stick();
            else if (!share_open(h6_setup_raw))
                drives_apply();
        }
        return;
    }
    /* another Kickstart must find nothing left of the last one */
    uint64_t *ram = (uint64_t *)(0xffffff9000000000UL + chip_phys);
    for (uint32_t i = 0; i < H6_CHIP_SIZE / 8; i++)
        ram[i] = 0;
    ram = (uint64_t *)(0xffffff9000000000UL + fast_phys);
    for (uint32_t i = 0; i < FAST_SIZE / 8; i++)
        ram[i] = 0;
    ram = (uint64_t *)(0xffffff9000000000UL + z3_phys);
    for (uint32_t i = 0; z3_phys && i < h6_setup()->z3mem * (0x100000u / 8); i++)
        ram[i] = 0;
    setup_devices();
    setup_apply();
}

static void drive_insert(const uint8_t *p, uint32_t size)
{
    if (size > DRIVE_ROOM) {
        kprintf("[H6] the hard drive image is too big\n");
        return;
    }
    uint8_t *at = (uint8_t *)(0xffffff9000000000UL + drive_phys);
    for (uint32_t i = 0; i < size; i++)
        at[i] = p[i];
    if (h6_ide_attach(0, at, size, DRIVE_ROOM) == 0)
        kprintf("[H6] hard drive on the IDE port\n");
    else
        kprintf("[H6] that is not a hard drive image\n");
}

/*
 * A ROM image starts with 0x1111 or 0x1114 (256 or 512 KB) and a jump; the first long word is also the first stack
 * pointer and the second the first program counter. A 256 KB one is seen twice.
 */
int h6_rom_install(const void *image, uint32_t size)
{
    const uint8_t *p = image;

    uint32_t adf = 0, drive = 0;
    /* no real Kickstart: Emu68 only calls here at all when U-Boot passed some ramdisk, so the "no ROM yet"
       boot carries a short placeholder instead of none - too small to be a real one either way */
    int none = size <= 8;
    const uint8_t *ext = 0;

    /* 1 MB: an extended ROM and a Kickstart, in either order (h6_config_kick_at) */
    if (size == 2 * ROM_SIZE && (h6_config_kick(p + ROM_SIZE) || (h6_config_kick(p) && !is_drive(p + ROM_SIZE, ROM_SIZE)))) {
        ext = h6_config_kick(p + ROM_SIZE) ? p : p + ROM_SIZE;
        p = ext == p ? p + ROM_SIZE : p;
        size = ROM_SIZE;
    }
    if (size > ROM_SIZE) {
        uint32_t rest = size - ROM_SIZE;
        if (rest >= ADF_SIZE && !is_drive(p + ROM_SIZE, rest))
            adf = ADF_SIZE;
        drive = rest - adf;
        size = ROM_SIZE;
    }
    if (!rom_phys)
        return 0;
    if (!none) {
        if (size != ROM_SIZE && size != ROM_SIZE / 2)
            return 0;
        if (!h6_config_kick(p))
            return 0;
        rom_put(p, size);
        if (ext)
            ext_put(ext, ROM_SIZE);
    }

    /* this runs after the USB has started */
    h6_setup_boot();
    int stopping = h6_setup_waiting() || (none && !h6_setup_active());
    if (!stopping) {
        clock_wait();
        stage("Loading the Kickstart", 90);
    } else if (splash_on) {
        h6_menu_splash((volatile uint32_t *)framebuffer, 0, 0);
    }
    if (stopping) {
        h6_machine_stop();          /* nothing to run yet: wait for a configuration to be chosen and started */
        h6_menu_open();              /* and show that, rather than making it be asked for */
    }
    setup_devices();
    if (usb_h6_disk_sectors()) {
        h6_dosdir_store(h6_store(store_raw, usb_h6_disk_flush, 0));
        h6_store_writes(usb_h6_writes);
        h6_dosdir_init(h6_setup_raw);
    }
    h6_bsd_reset();                 /* and whether there is a network */
    boards_list();

    mmu_map(rom_phys, ROM_ADDR, ROM_SIZE, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED, 0);
    if (!none)
        kprintf("[H6] %d KB ROM at 0xF80000\n", (int)(size >> 10));
    /* a configuration says what the machine has, whatever the initial ROM held, or its absence */
    if (h6_setup_active()) {
        setup_apply();
        if (!stopping) {
            stage("Starting the Amiga", 100);
            h6_machine_start();
        }
        return 1;
    }
    if (none)
        return 1;
    if (adf)
        h6_disk_insert(p + ROM_SIZE, adf);
    /* a drive in the ROM file wins, and without one it is the stick's */
    if (drive)
        drive_insert(p + ROM_SIZE + adf, drive);
    else
        drive_from_stick();
    if (!adf)
        h6_floppy_boot();
    if (!stopping) {
        stage("Starting the Amiga", 100);
        h6_machine_start();
    }
    return 1;
}
