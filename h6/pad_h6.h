/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * USB gamepads and joysticks as the Amiga's: a HID report descriptor says where a pad's axes, hat and buttons are,
 * its reports become the directions and the CD32 pad's buttons, and those become what the Amiga reads from a port.
 * XInput pads (Xbox 360 wired and the many that imitate it) are not HID and have a decoder of their own.
 */

#ifndef PAD_H6_H
#define PAD_H6_H

#include <stdint.h>

#define PAD_UP          0x001
#define PAD_DOWN        0x002
#define PAD_LEFT        0x004
#define PAD_RIGHT       0x008
#define PAD_FIRE        0x010       /* CD32 red */
#define PAD_FIRE2       0x020       /* blue */
#define PAD_YELLOW      0x040
#define PAD_GREEN       0x080
#define PAD_RWD         0x100       /* left shoulder */
#define PAD_FFW         0x200       /* right shoulder */
#define PAD_PLAY        0x400

#define PAD_FIELDS      48
#define PAD_BUTTONS     16

struct pad_field {
    uint8_t id;                     /* report ID, 0 without them */
    uint8_t kind, button;
    uint8_t size;                   /* bits */
    uint16_t offset;                /* bits, after the report ID */
    uint16_t state;                 /* PAD_* this field holds down */
    int32_t min, max;
};

struct pad {
    int fields;
    int has_ids;
    uint16_t bytes;                 /* of the longest input report, its ID included */
    uint16_t map[PAD_BUTTONS];      /* what HID button n + 1 is; may be changed after pad_parse() */
    struct pad_field field[PAD_FIELDS];
};

/*
 * Read a report descriptor. index: which of its joystick or gamepad collections (two-player adapters have two).
 * Returns 1 when that one is there and has directions, else 0 (a mouse, a keyboard, nonsense).
 */
int pad_parse(struct pad *pad, const uint8_t *desc, uint32_t length, int index);

/* what HID button n is differs from maker to maker: set the map of a device we know, after pad_parse() */
void pad_map_device(struct pad *pad, uint16_t vendor, uint16_t product);

/* one input report, as it arrived; returns all that is held down now */
uint16_t pad_report(struct pad *pad, const uint8_t *report, uint32_t length);

/*
 * A mouse's report descriptor, for its wheel, which the boot protocol leaves out. Returns 1 when it has both directions
 * and a wheel in one report, else 0: the boot protocol then does
 */
int mouse_parse(struct pad *mouse, const uint8_t *desc, uint32_t length);

/* one of its reports: 1, with bits 0 to 2 of *buttons for left, right and middle, or 0 if it is not of the mouse.
 * *wheel: notches, away from the user above zero */
int mouse_report(struct pad *mouse, const uint8_t *report, uint32_t length, int *buttons, int *dx, int *dy, int *wheel);

/* an XInput (Xbox 360 wired) report: 1 and *state set if it was one with the controls, else 0 and *state kept */
int pad_x360_report(const uint8_t *report, uint32_t length, uint16_t *state);

/* what JOY0DAT or JOY1DAT reads with a joystick in that port */
uint16_t pad_joydat(uint16_t state);

/* one of the Amiga's two ports with a CD32 pad in it (which, until asked otherwise, is a two-button joystick) */
struct pad_port {
    int port;                       /* 0: the mouse's (JOY0DAT), 1: the joystick's (JOY1DAT) */
    uint16_t potgo;                 /* as last written */
    int shifter;                    /* the button the pad is at, while it is read bit by bit */
    int clock;                      /* the fire line as last seen */
};

void pad_port_reset(struct pad_port *p, int port);
void pad_potgo(struct pad_port *p, uint16_t value);             /* POTGO was written */
void pad_cia(struct pad_port *p, uint8_t pra, uint8_t ddra);    /* CIA-A's port A or its direction was written */
int pad_fire(const struct pad_port *p, uint16_t state);         /* 1: pull the port's fire bit in CIA-A PRA low */
uint16_t pad_potgor(const struct pad_port *p, uint16_t state);  /* the bits to clear in POTGOR */

#endif
