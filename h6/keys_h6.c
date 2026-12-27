/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The Amiga keyboard. A USB keyboard's reports (which keys are down) become Amiga key codes, down and up, which reach
 * the Amiga as from its own keyboard: a byte in CIA-A's serial register, one at a time, each after the Amiga has
 * acknowledged the one before.
 */

#include <stdint.h>

#include "cia_h6.h"
#include "usb_h6.h"
#include "keys_h6.h"
#include "floppy_h6.h"
#include "chip_h6.h"

#define NONE    0xff
#define UP      0x80
#define CAPS    0x62
#define QUEUE   64

/* Amiga key code for each USB usage from 0x04 on */
static const uint8_t keys[] = {
    /* 04 a.. */ 0x20, 0x35, 0x33, 0x22, 0x12, 0x23, 0x24, 0x25, 0x17, 0x26, 0x27, 0x28, 0x37,
    /* 11 n.. */ 0x36, 0x18, 0x19, 0x10, 0x13, 0x21, 0x14, 0x16, 0x34, 0x11, 0x32, 0x15, 0x31,
    /* 1e 1..0 */ 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a,
    /* 28 Return Esc Backspace Tab Space - = [ ] \ */ 0x44, 0x45, 0x41, 0x42, 0x40, 0x0b, 0x0c, 0x1a, 0x1b, 0x0d,
    /* 32 # ; ' ` , . / Caps */ 0x2b, 0x29, 0x2a, 0x00, 0x38, 0x39, 0x3a, CAPS,
    /* 3a F1..F10 */ 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
    /* 44 F11 F12 PrtSc ScrLk Pause */ NONE, NONE, NONE, NONE, NONE,
    /* 49 Insert (Help) Home PgUp Del End PgDn */ 0x5f, NONE, NONE, 0x46, NONE, NONE,
    /* 4f Right Left Down Up NumLock */ 0x4e, 0x4f, 0x4d, 0x4c, NONE,
    /* 54 keypad / * - + Enter */ 0x5c, 0x5d, 0x4a, 0x5e, 0x43,
    /* 59 keypad 1..9 0 . */ 0x1d, 0x1e, 0x1f, 0x2d, 0x2e, 0x2f, 0x3d, 0x3e, 0x3f, 0x0f, 0x3c,
    /* 64 the key left of Z */ 0x30,
};

/* the report's first byte: left Ctrl Shift Alt GUI, then the right ones. GUI keys are the Amiga keys */
static const uint8_t modifiers[8] = { 0x63, 0x60, 0x64, 0x66, 0x63, 0x61, 0x65, 0x67 };

static uint8_t queue[QUEUE];
static unsigned head, tail;
static uint8_t last[8];
static uint64_t sent;       /* when the last code went, in counter ticks */
static int waiting, caps;
/*
 * Ctrl-Amiga-Amiga resets a moment after the three are let go, not as they go down: the Amiga is faster than a real one,
 * and there must be time to get both mouse buttons down for the early startup screen
 */
#define RESET_PAUSE_MS  1500u
static int reset_held, reset_wanted;
static uint64_t reset_let_go;

static void push(uint8_t code)
{
    if (head - tail < QUEUE)
        queue[head++ % QUEUE] = code;
}

/* Caps Lock stays down on an Amiga keyboard for as long as its light is on */
static void key(uint8_t code, int down)
{
    if (code == NONE)
        return;
    if (code == CAPS) {
        if (down) {
            caps = !caps;
            push(caps ? CAPS : CAPS | UP);
        }
        return;
    }
    push(down ? code : code | UP);
}

static int has(const uint8_t *report, uint8_t usage)
{
    for (int i = 2; i < 8; i++)
        if (report[i] == usage)
            return 1;
    return 0;
}

static uint8_t code_of(uint8_t usage)
{
    return usage >= 4 && usage - 4 < (int)sizeof keys ? keys[usage - 4] : NONE;
}

static void amiga_keys(const uint8_t report[8])
{
    if (report[2] == 1)         /* too many keys down to tell which */
        return;

    /* modifiers go down before the keys they change, and come up after them */
    for (int i = 0; i < 8; i++)
        if ((report[0] & ~last[0]) & (1 << i))
            key(modifiers[i], 1);
    for (int i = 2; i < 8; i++)
        if (last[i] > 3 && !has(report, last[i]))
            key(code_of(last[i]), 0);
    for (int i = 2; i < 8; i++)
        if (report[i] > 3 && !has(last, report[i]))
            key(code_of(report[i]), 1);
    for (int i = 0; i < 8; i++)
        if ((last[0] & ~report[0]) & (1 << i))
            key(modifiers[i], 0);

    for (int i = 0; i < 8; i++)
        last[i] = report[i];
}

void usb_h6_keyboard(const uint8_t report[8])
{
    static const uint8_t none[8];

    /* Ctrl and both Amiga keys: h6_keys_tick() does the reset */
    int reset = (report[0] & 0x11) && (report[0] & 0x08) && (report[0] & 0x80);
    if (reset)
        reset_wanted = 1;
    else if (reset_held)
        __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(reset_let_go));
    reset_held = reset;

    /* while the disk list is up the Amiga sees no keys */
    amiga_keys(h6_menu_keyboard(report) ? none : report);
}

void h6_keys_reset(void)
{
    head = tail = 0;
    waiting = 0;
    caps = 0;
}

/* send the next code once the Amiga is ready for it, or has not answered for a while */
void h6_keys_tick(void)
{
    uint64_t now, hz;
    __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(now));
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(hz));

    if (reset_wanted && !reset_held && now - reset_let_go >= hz / 1000 * RESET_PAUSE_MS) {
        reset_wanted = 0;
        h6_reset_request();
    }

    if (waiting && !cia_key_taken() && now - sent < hz / 7)
        return;
    waiting = 0;
    if (head == tail || now - sent < hz / 500)
        return;
    cia_key_send(queue[tail++ % QUEUE]);
    sent = now;
    waiting = 1;
}
