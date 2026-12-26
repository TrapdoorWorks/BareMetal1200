/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * What is plugged into the Amiga's two ports: port 0 (the mouse's: JOY0DAT) and port 1 (the joystick's: JOY1DAT), each
 * with nothing, the USB mouse, or a joystick that the USB gamepads and joysticks work. A joystick is pad_h6.c's: a
 * two-button one, which is a CD32 pad as soon as a program asks for one.
 */

#ifndef JOY_H6_H
#define JOY_H6_H

#include <stdint.h>

#define JOY_PADS    4           /* USB pads looked after */

/* what is in each port: H6_PORT_* of config_h6.h. Until told: a mouse and a joystick */
void h6_joy_ports(int port0, int port1);
/* the Amiga was reset. What the USB devices hold down stays */
void h6_joy_reset(void);

/* the USB mouse moved (bit 0 of buttons left, 1 right, 2 middle) */
void h6_joy_mouse(int buttons, int dx, int dy);
/* USB pad number `pad` (0 and up, as found) now holds these PAD_* of pad_h6.h */
void h6_joy_pad(int pad, uint16_t state);
/* 1: the pads are not the Amiga's for now (the menu is up) */
void h6_joy_withhold(int withhold);

uint16_t h6_joy_dat(int port);                  /* JOY0DAT, JOY1DAT */
uint16_t h6_joy_potgor(void);                   /* POTGOR */
void h6_joy_potgo(uint16_t value);              /* POTGO was written */
void h6_joy_cia(uint8_t pra, uint8_t ddra);     /* CIA-A's port A or its direction was written */
uint8_t h6_joy_fire(void);                      /* the bits of CIA-A PRA that the ports pull low */

#endif
