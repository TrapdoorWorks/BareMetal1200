/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Connects the AGA chip core (aga/) to Emu68 on the H6. The 68000's accesses to 0xDFF000..0xDFF1FF fault, and Emu68's
 * fault handler hands them here. There is one core, so the chips have no core of their own: each access first brings the
 * beam up to date with the time that has passed, which runs the copper, blitter and playfield up to now and, at the end
 * of a frame, puts the picture on the TV. A program that leaves the registers alone stops the chips: interrupts from a
 * timer are a later step.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aga/chipset.h"
#include "chip_h6.h"
#include "support.h"

#define TV_W        1280
#define TV_H        720
#define LEFT        ((TV_W - AGA_OUT_W) / 2)
#define TOP         ((TV_H - 2 * AGA_OUT_H) / 2)    /* every line twice */
#define CCK_HZ      3546895ULL                      /* PAL colour clock */
#define FRAME_CCK   70937ULL

static aga_t *aga;
static volatile uint32_t *tv;
static uint64_t last;       /* counter value up to which the beam has run */
static int frame_ready, shown;

static inline uint64_t counter(void)
{
    uint64_t v;
    __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(v));
    return v;
}

static inline uint64_t counter_hz(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(v));
    return v;
}

/* the CPU runs big-endian; the display reads little-endian */
static inline uint32_t le(uint32_t x)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap32(x);
#else
    return x;
#endif
}

static void frame_done(void *user)
{
    (void)user;
    frame_ready = 1;
}

static void present(void)
{
    const uint32_t *src = aga_framebuffer(aga);

    if (!shown) {
        /* the first picture: wipe Emu68's messages */
        for (uint32_t i = 0; i < TV_W * TV_H; i++)
            tv[i] = 0;
        shown = 1;
        kprintf("[H6] first picture from the chips\n");
    }
    for (uint32_t y = 0; y < AGA_OUT_H; y++, src += AGA_OUT_W) {
        volatile uint32_t *row = tv + (TOP + 2 * y) * TV_W + LEFT;
        for (uint32_t x = 0; x < AGA_OUT_W; x++) {
            uint32_t p = le(src[x]);
            row[x] = p;
            row[x + TV_W] = p;
        }
    }
}

static void catch_up(void)
{
    uint64_t now = counter(), hz = counter_hz();
    uint64_t cck = (now - last) * CCK_HZ / hz;

    if (cck == 0)
        return;
    if (cck > FRAME_CCK) {      /* too far behind: drop the time, keep the beam */
        cck = FRAME_CCK;
        last = now;
    } else {
        last += cck * hz / CCK_HZ;
    }
    aga_run_cycles(aga, (int)cck);

    if (frame_ready) {
        frame_ready = 0;
        if (tv && aga_native_active(aga)) {
            present();
            last = counter();   /* the beam stands still while the picture is copied */
        }
    }
}

static int chip_address(uint64_t *far)
{
    /* one wrap around the address space, as Emu68 allows elsewhere */
    if ((*far >> 32) == 1 || (*far >> 32) == 0xffffffff)
        *far &= 0xffffffff;
    return aga && *far >= 0x00dff000 && *far <= 0x00dff1ff;
}

int h6_chip_write(uint64_t value, uint64_t value2, int size, uint64_t far)
{
    if (!chip_address(&far))
        return 0;
    catch_up();

    uint32_t reg = far & 0x1ff;
    switch (size) {
    case 1:
    case 2:
    case 4:
        aga_write(aga, reg, (uint32_t)value, size);
        break;
    case 16:
        aga_write(aga, reg + 8, (uint32_t)(value2 >> 32), 4);
        aga_write(aga, reg + 12, (uint32_t)value2, 4);
        __attribute__((fallthrough));         /* to the first eight bytes */
    case 8:
        aga_write(aga, reg, (uint32_t)(value >> 32), 4);
        aga_write(aga, reg + 4, (uint32_t)value, 4);
        break;
    }
    return 1;
}

int h6_chip_read(uint64_t *value, uint64_t *value2, int size, uint64_t far)
{
    if (!chip_address(&far))
        return 0;
    catch_up();

    uint32_t reg = far & 0x1ff;
    switch (size) {
    case 1:
    case 2:
    case 4:
        *value = aga_read(aga, reg, size);
        break;
    case 16:
        *value2 = (uint64_t)aga_read(aga, reg + 8, 4) << 32;
        *value2 |= aga_read(aga, reg + 12, 4);
        __attribute__((fallthrough));         /* to the first eight bytes */
    case 8:
        *value = (uint64_t)aga_read(aga, reg, 4) << 32;
        *value |= aga_read(aga, reg + 4, 4);
        break;
    }
    return 1;
}

/* phys: 2 MB of memory that Emu68 has been told nothing about. screen: the 1280x720 picture, or NULL. */
void h6_chip_init(uint64_t phys, void *screen)
{
    uint8_t *ram = (uint8_t *)(0xffffff9000000000UL + phys);    /* Emu68's own view of all memory */

    for (uint32_t i = 0; i < H6_CHIP_SIZE / 8; i++)
        ((uint64_t *)ram)[i] = 0;

    aga_config_t cfg = { .blit_immediate = 1, .render = 1 };
    aga = aga_create(ram, H6_CHIP_SIZE, &cfg);
    if (!aga) {
        kprintf("[H6] no memory for the chip core\n");
        return;
    }
    aga_hooks_t hooks = { .frame_done = frame_done };
    aga_set_hooks(aga, &hooks);

    tv = screen;
    last = counter();
    kprintf("[H6] chip registers connected, %d KB of chip memory\n", (int)(H6_CHIP_SIZE >> 10));
}
