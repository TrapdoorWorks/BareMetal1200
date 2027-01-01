/*
    Copyright © 2019 Michal Schulz <michal.schulz@gmx.de>
    https://github.com/michalsc

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/
/* Messages for the Allwinner H6 (THE A1200): the serial port and, when the boot loader left a picture, the TV. Modelled on src/pine64/support_pbpro.c. UART0 is a 16550 with 32-bit
 * registers at 0x05000000; U-Boot has already set it to 115200 8N1, so its speed and format are left alone. */

#include <stdint.h>
#include <stdarg.h>

#include "support.h"
#include "screen_h6.h"
#include "log_h6.h"

extern uint16_t *framebuffer;
extern uint32_t fb_width, fb_height;

#define UART0       0x05000000UL
#define UART_THR    0x0000
#define UART_LSR    0x0014

static int serial_up = 0;

static inline void waitSerOUT(void *io_base)
{
    while ((rd32le((intptr_t)io_base + UART_LSR) & (1 << 5)) == 0) {}
}

static inline void putByte(void *io_base, char chr)
{
    if (!chr)                        /* the end of each text */
        return;
    h6_log_put(chr);                 /* kept for the network too, from the very start */
    if (serial_up)
    {
        waitSerOUT(io_base);
        if (chr == '\n')
        {
            wr32le((intptr_t)io_base + UART_THR, '\r');
            waitSerOUT(io_base);
        }
        wr32le((intptr_t)io_base + UART_THR, (uint8_t)chr);
        waitSerOUT(io_base);
        screen_putc(chr);
    }
}

/* Emu68's formatter without the time it puts before each line (src/support.c; in no header) */
void vkprintf_raw(putc_func putc_f, void *putc_data, const char * restrict format, va_list args);

void kprintf(const char * restrict format, ...)
{
    va_list v;
    va_start(v, format);
    vkprintf_raw(putByte, (void*)UART0, format, v);
    va_end(v);
}

void vkprintf(const char * restrict format, va_list args)
{
    vkprintf_raw(putByte, (void*)UART0, format, args);
}

void setup_serial()
{
    if (framebuffer)
        screen_init(framebuffer, fb_width, fb_height);
    serial_up = 1;
}

bool is_serial_up()
{
    return serial_up;
}
