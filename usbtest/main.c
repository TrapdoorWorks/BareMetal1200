/* SPDX-License-Identifier: GPL-2.0-only
 * usb_h6.c on QEMU's virt machine, with QEMU's xHCI, hub, keyboard and mouse. Big-endian like Emu68. See run.sh. */
#include <stdarg.h>
#include "support.h"
#include "usb_h6.h"

#define UART    0x09000000UL
#define ECAM    0x3f000000UL
#define BAR     0x10000000UL

static void putch(char c) { *(volatile uint8_t *)UART = c; }

static void number(uint32_t v, int base, int width)
{
    char s[12];
    int n = 0;
    do { s[n++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
    while (n < width) s[n++] = '0';
    while (n) putch(s[--n]);
}

/* gcc may call this for a structure copy */
void *memcpy(void *d, const void *s, unsigned long n)
{
    volatile uint8_t *a = d;
    const uint8_t *b = s;
    while (n--)
        *a++ = *b++;
    return d;
}

void kprintf(const char *f, ...)
{
    va_list a;
    va_start(a, f);
    for (; *f; f++) {
        if (*f != '%') { putch(*f); continue; }
        int width = 0;
        while (*++f >= '0' && *f <= '9') width = width * 10 + *f - '0';
        if (*f == 's') { const char *s = va_arg(a, const char *); while (*s) putch(*s++); }
        else if (*f == 'd') { int v = va_arg(a, int); if (v < 0) { putch('-'); v = -v; } number(v, 10, width); }
        else number(va_arg(a, uint32_t), 16, width);
    }
    va_end(a);
}

void usb_h6_mouse(int buttons, int dx, int dy) { kprintf("mouse %d %d %d\n", buttons, dx, dy); }
void usb_h6_wheel(int notches) { kprintf("wheel %d\n", notches); }
void usb_h6_pad(int pad, uint16_t state) { kprintf("pad %d %x\n", pad, state); }
void usb_h6_keyboard(const uint8_t r[8]) { kprintf("key %x %x %x\n", r[0], r[2], r[3]); }

/* the BAR of the first PCI device of this class, put at this address; 0 without one */
static uintptr_t pci(uint32_t class, uintptr_t bar)
{
    for (int dev = 0; dev < 32; dev++) {
        uintptr_t c = ECAM + (dev << 15);
        if ((rd32le(c + 8) >> 8) != class)
            continue;
        wr32le(c + 0x10, bar);
        wr32le(c + 0x14, 0);
        wr32le(c + 4, rd32le(c + 4) | 6);
        return bar;
    }
    return 0;
}

#ifdef USB_FAULTS
/* a transfer of the stick's fails now and then, in each part of a command in turn, and every other time its soft reset
 * does too, so that its socket has to be reset */
static uint32_t faults;

int usb_h6_fault(int reset)
{
    static uint32_t transfers, resets;

    if (reset)
        return ++resets % 2;
    if (!usb_h6_disk_sectors() || ++transfers % 17)
        return 0;
    faults++;
    return 1;
}
#endif

/* 100 reads and writes of up to 300 sectors, checked */
static void stick_test(void)
{
    static uint8_t out[300 * 512], in[300 * 512];
    uint32_t sectors = usb_h6_disk_sectors(), bad = 0;

    for (uint32_t k = 0; k < 100 && sectors > 1000; k++) {
        uint32_t n = 1 + (k * 37) % 300, at = (k * 911) % (sectors - 300);

        for (uint32_t i = 0; i < n * 512; i++)
            out[i] = (uint8_t)(i * 7 + k + (i >> 9));
        if (usb_h6_disk(at, n, out, 1) || usb_h6_disk_flush() || usb_h6_disk(at, n, in, 0))
            bad++;
        else
            for (uint32_t i = 0; i < n * 512; i++)
                if (in[i] != out[i]) {
                    bad++;
                    break;
                }
    }
    kprintf("stick test: %d sectors, %d bad\n", (int)sectors, (int)bad);
#ifdef USB_FAULTS
    kprintf("%d transfers made to fail\n", (int)faults);
#endif
}

void main(void)
{
    uintptr_t xhci = pci(0x0c0330, BAR), ehci = pci(0x0c0320, BAR + 0x10000);
    uint32_t sectors = 0;
    uintptr_t ohci = pci(0x0c0310, BAR + 0x20000);

    if (!xhci) {
        kprintf("no xHCI\n");
        for (;;) ;
    }
    /* as on the A1200: one wait for all of them */
    usb_h6_begin(xhci, 0x44000000, 0x100000);
    usb_h6_add(ehci, ohci);
    kprintf("found %d\n", usb_h6_scan());
    for (;;) {
        /* QEMU adds a device only when the processor lets go now and then (with tcg,thread=single) */
        __asm__ volatile("yield");
        usb_h6_poll();
        usb_h6_service_ports();
        usb_h6_service_hubs();
        usb_h6_queue_idle();
        if (usb_h6_disk_sectors() != sectors) {
            sectors = usb_h6_disk_sectors();
            if (sectors)
                stick_test();
            else
                kprintf("stick gone\n");
        }
    }
}
