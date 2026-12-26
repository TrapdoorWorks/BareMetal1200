/* SPDX-License-Identifier: GPL-2.0-only */
/* Tests for h6/joy_h6.c, the Amiga's two ports: see run.sh */
#include <stdio.h>

#include "config_h6.h"
#include "joy_h6.h"
#include "pad_h6.h"

static int failed, checks;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

#define P9(port)    (0x0400u << (4 * (port)))
#define MMB(port)   (0x0100u << (4 * (port)))

static void release(void)
{
    for (int i = 0; i < JOY_PADS; i++)
        h6_joy_pad(i, 0);
    h6_joy_mouse(0, 0, 0);
}

static void test_defaults(void)
{
    /* before anything is set: a mouse in port 0, a joystick in port 1 */
    CHECK(h6_joy_dat(0) == 0 && h6_joy_dat(1) == 0 && h6_joy_potgor() == 0xff00 && h6_joy_fire() == 0);
    h6_joy_mouse(1 | 2 | 4, 5, -3);
    CHECK(h6_joy_dat(0) == 0xfd05 && h6_joy_dat(1) == 0);
    CHECK(h6_joy_fire() == 0x40);
    CHECK(h6_joy_potgor() == (0xff00 & ~(P9(0) | MMB(0))));
    release();
    h6_joy_pad(0, PAD_UP | PAD_FIRE);
    CHECK(h6_joy_dat(1) == pad_joydat(PAD_UP) && h6_joy_fire() == 0x80);
    h6_joy_pad(1, PAD_RIGHT | PAD_FIRE2);              /* one joystick port: every pad works it */
    CHECK(h6_joy_dat(1) == pad_joydat(PAD_UP | PAD_RIGHT));
    CHECK(h6_joy_potgor() == (0xff00 & ~P9(1)));
    h6_joy_pad(2, PAD_DOWN);                            /* against pad 0's up: neither */
    CHECK(h6_joy_dat(1) == pad_joydat(PAD_RIGHT));
    h6_joy_pad(-1, 0xfff);
    h6_joy_pad(JOY_PADS, 0xfff);
    CHECK(h6_joy_dat(1) == pad_joydat(PAD_RIGHT));
    h6_joy_withhold(1);
    CHECK(h6_joy_dat(1) == 0 && h6_joy_fire() == 0 && h6_joy_potgor() == 0xff00);
    h6_joy_withhold(0);
    CHECK(h6_joy_fire() == 0x80);
    release();
}

static void test_two(void)
{
    h6_joy_ports(H6_PORT_JOYSTICK, H6_PORT_JOYSTICK);
    h6_joy_mouse(7, 9, 9);                              /* no port has the mouse */
    CHECK(h6_joy_dat(0) == 0 && h6_joy_fire() == 0 && h6_joy_potgor() == 0xff00);
    h6_joy_pad(0, PAD_LEFT | PAD_FIRE);                 /* the first pad: port 1 */
    h6_joy_pad(1, PAD_DOWN);                            /* the second: port 0 */
    CHECK(h6_joy_dat(1) == pad_joydat(PAD_LEFT) && h6_joy_dat(0) == pad_joydat(PAD_DOWN));
    CHECK(h6_joy_fire() == 0x80);
    h6_joy_pad(2, PAD_UP);                              /* the third joins the first */
    h6_joy_pad(3, PAD_FIRE);                            /* the fourth the second */
    CHECK(h6_joy_dat(1) == pad_joydat(PAD_LEFT | PAD_UP) && h6_joy_fire() == 0xc0);
    release();
}

static void test_other_ports(void)
{
    h6_joy_ports(H6_PORT_NONE, H6_PORT_NONE);
    h6_joy_mouse(7, 1, 1);
    h6_joy_pad(0, 0x7ff);
    CHECK(h6_joy_dat(0) == 0 && h6_joy_dat(1) == 0 && h6_joy_fire() == 0 && h6_joy_potgor() == 0xff00);
    release();

    h6_joy_ports(H6_PORT_JOYSTICK, H6_PORT_MOUSE);      /* the other way round */
    h6_joy_mouse(1 | 2 | 4, 0, 0);
    h6_joy_pad(0, PAD_RIGHT);
    CHECK(h6_joy_dat(0) == pad_joydat(PAD_RIGHT) && h6_joy_fire() == 0x80);
    CHECK(h6_joy_potgor() == (0xff00 & ~(P9(1) | MMB(1))));
    release();
}

/* a CD32 pad read through the whole port, as lowlevel.library does */
static void test_cd32(void)
{
    h6_joy_ports(H6_PORT_MOUSE, H6_PORT_JOYSTICK);
    h6_joy_pad(0, PAD_FIRE | PAD_PLAY);
    h6_joy_cia(0xff, 0x80);
    h6_joy_potgo(0x2000);
    h6_joy_cia(0x7f, 0x80);
    CHECK(h6_joy_fire() == 0);                          /* the fire line is the clock now */
    unsigned got = 0;
    for (int i = 0; i < 9; i++) {
        got |= (unsigned)!(h6_joy_potgor() & 0x4000) << i;
        h6_joy_cia(0xff, 0x80);
        h6_joy_cia(0x7f, 0x80);
    }
    CHECK(got == (0x02 | 0x40 | 0x100));                /* red, play, and the zero after the one */
    h6_joy_reset();                                     /* an Amiga reset: a joystick again */
    CHECK(h6_joy_fire() == 0x80);
    release();
}

int main(void)
{
    test_defaults();
    test_two();
    test_other_ports();
    test_cd32();
    printf("ports: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
