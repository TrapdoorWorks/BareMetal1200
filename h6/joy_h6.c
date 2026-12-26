/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * See joy_h6.h. With one port a joystick, every USB pad works it. With both, the pads take turns as they were found:
 * the first is port 1's (where a game for one player looks), the second port 0's, a third port 1's again, and so on.
 */

#include <stdint.h>

#include "config_h6.h"
#include "joy_h6.h"
#include "pad_h6.h"

static uint8_t type[2] = { H6_PORT_MOUSE, H6_PORT_JOYSTICK };
static struct pad_port cd32[2] = { { 0, 0, 8, 1 }, { 1, 0, 8, 1 } };
static uint16_t pads[JOY_PADS];
static int withheld;

/* the mouse: two counters that the movement runs round, and three buttons */
static uint8_t mouse_x, mouse_y;
static int mouse_buttons;

void h6_joy_ports(int port0, int port1)
{
    type[0] = (uint8_t)port0;
    type[1] = (uint8_t)port1;
    mouse_buttons = 0;
    h6_joy_reset();
}

void h6_joy_reset(void)
{
    pad_port_reset(&cd32[0], 0);
    pad_port_reset(&cd32[1], 1);
}

void h6_joy_mouse(int buttons, int dx, int dy)
{
    mouse_x = (uint8_t)(mouse_x + dx);
    mouse_y = (uint8_t)(mouse_y + dy);
    mouse_buttons = buttons;
}

void h6_joy_pad(int pad, uint16_t state)
{
    if (pad >= 0 && pad < JOY_PADS)
        pads[pad] = state;
}

void h6_joy_withhold(int withhold)
{
    withheld = withhold;
}

/* what the joystick in a port holds down */
static uint16_t held(int port)
{
    int both = type[0] == H6_PORT_JOYSTICK && type[1] == H6_PORT_JOYSTICK;
    uint16_t state = 0;

    if (withheld || type[port] != H6_PORT_JOYSTICK)
        return 0;
    for (int i = 0; i < JOY_PADS; i++)
        if (!both || (i & 1) != port)
            state |= pads[i];
    /* two pads against each other: neither */
    if ((state & (PAD_UP | PAD_DOWN)) == (PAD_UP | PAD_DOWN))
        state &= ~(PAD_UP | PAD_DOWN);
    if ((state & (PAD_LEFT | PAD_RIGHT)) == (PAD_LEFT | PAD_RIGHT))
        state &= ~(PAD_LEFT | PAD_RIGHT);
    return state;
}

uint16_t h6_joy_dat(int port)
{
    if (type[port] == H6_PORT_MOUSE)
        return (uint16_t)((mouse_y << 8) | mouse_x);
    return type[port] == H6_PORT_JOYSTICK ? pad_joydat(held(port)) : 0;
}

/* a button pulls its bit low */
uint16_t h6_joy_potgor(void)
{
    uint16_t clear = 0;

    for (int p = 0; p < 2; p++) {
        if (type[p] == H6_PORT_MOUSE)
            clear |= (uint16_t)(((mouse_buttons & 2 ? 0x0400 : 0) | (mouse_buttons & 4 ? 0x0100 : 0)) << (4 * p));
        else if (type[p] == H6_PORT_JOYSTICK)
            clear |= pad_potgor(&cd32[p], held(p));
    }
    return (uint16_t)(0xff00 & ~clear);
}

void h6_joy_potgo(uint16_t value)
{
    pad_potgo(&cd32[0], value);
    pad_potgo(&cd32[1], value);
}

void h6_joy_cia(uint8_t pra, uint8_t ddra)
{
    pad_cia(&cd32[0], pra, ddra);
    pad_cia(&cd32[1], pra, ddra);
}

uint8_t h6_joy_fire(void)
{
    uint8_t low = 0;

    for (int p = 0; p < 2; p++)
        if (type[p] == H6_PORT_MOUSE ? mouse_buttons & 1 :
            type[p] == H6_PORT_JOYSTICK && pad_fire(&cd32[p], held(p)))
            low |= (uint8_t)(0x40 << p);
    return low;
}
