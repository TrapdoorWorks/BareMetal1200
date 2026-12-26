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
void usb_h6_pad(int pad, uint16_t state) { kprintf("pad %d %x\n", pad, state); }
void usb_h6_keyboard(const uint8_t r[8]) { kprintf("key %x %x %x\n", r[0], r[2], r[3]); }

void main(void)
{
    for (int dev = 0; dev < 32; dev++) {
        uintptr_t c = ECAM + (dev << 15);
        if ((rd32le(c + 8) >> 8) != 0x0c0330)
            continue;
        wr32le(c + 0x10, BAR);
        wr32le(c + 0x14, 0);
        wr32le(c + 4, rd32le(c + 4) | 6);
        kprintf("found %d\n", usb_h6_init(BAR, 0x44000000, 0x100000));
        for (;;)
            usb_h6_poll();
    }
    kprintf("no xHCI\n");
    for (;;) ;
}
