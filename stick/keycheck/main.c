/* SPDX-License-Identifier: GPL-2.0-only
 *
 * Is an Amiga key held? A program the boot loader runs from the stick (baremetal/keycheck.bin, "go 0x45000000" with
 * the data cache off and its own USB stopped). The boot loader cannot read THE A1200's keyboard; h6/usb_h6.c can.
 * Returns 0 (to the boot loader: success) if either Amiga key is down, 1 if not.
 */
#include "support.h"
#include "usb_h6.h"

#define XHCI    0x05200000UL            /* on the H6 */
#define DMA     0x46000000UL            /* 1 MB nothing else is using */
#define AMIGA   0x88                    /* either "GUI" key of a USB keyboard */

#define TRACE   0x45f00000UL            /* what the keyboard said, for looking at from the boot loader (md.b) */

static int held;
static int reports;

void kprintf(const char *format, ...) { (void)format; }
void usb_h6_mouse(int buttons, int dx, int dy) { (void)buttons; (void)dx; (void)dy; }
void usb_h6_pad(int pad, uint16_t state) { (void)pad; (void)state; }
void usb_h6_keyboard(const uint8_t report[8])
{
    if (reports < 8)
        for (int i = 0; i < 8; i++)
            ((volatile uint8_t *)TRACE)[8 + reports * 8 + i] = report[i];
    *(volatile uint32_t *)TRACE = ++reports;
    if (report[0] & AMIGA)
        held = 1;
}

static uint64_t ticks(void)
{
    uint64_t t;
    __asm__ volatile("isb; mrs %0, CNTPCT_EL0" : "=r"(t));
    return t;
}

/* leave the controller stopped, so that it writes nothing into memory after this */
static void stop(uintptr_t xhci)
{
    uintptr_t op = xhci + (rd32le(xhci) & 0xff);

    wr32le(op, rd32le(op) & ~1u);
    for (uint64_t end = ticks() + 24000000; !(rd32le(op + 4) & 1) && ticks() < end; )
        ;
}

static int look(uintptr_t xhci, uintptr_t dma)
{
    for (int i = 0; i < 18; i++)
        ((volatile uint32_t *)TRACE)[i] = 0;
    int found = usb_h6_init(xhci, dma, 0x100000);
    ((volatile uint32_t *)TRACE)[1] = found;
    for (uint64_t end = ticks() + 24000000 / 4; !held && ticks() < end; )     /* a quarter of a second */
        usb_h6_poll();
    stop(xhci);
    return held ? 0 : 1;
}

#ifndef QEMU
int main(void)
{
    usb_h6_power_on();
    return look(XHCI, DMA);
}
#else
/* QEMU's virt machine with an xHCI controller on its PCI bus, to test the above: says the answer on the serial port */
int main(void)
{
    for (int dev = 0; dev < 32; dev++) {
        uintptr_t c = 0x3f000000UL + (dev << 15);
        if ((rd32le(c + 8) >> 8) != 0x0c0330)
            continue;
        wr32le(c + 0x10, 0x10000000);
        wr32le(c + 0x14, 0);
        wr32le(c + 4, rd32le(c + 4) | 6);
        int rc = look(0x10000000, DMA);
        for (const char *s = rc ? "no Amiga key\n" : "Amiga key held\n"; *s; s++)
            *(volatile uint8_t *)0x09000000 = *s;
    }
    for (;;) ;
}
#endif
