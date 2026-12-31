/* SPDX-License-Identifier: GPL-2.0-only */
/* Tests for h6/pad_h6.c: see run.sh. The descriptors are written from the HID specification, not taken from pads. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pad_h6.h"

static int failed, checks;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

/* report ID 1: X, Y (0..255, the maximum in one byte), 16 bits of padding, hat with null, 12 buttons */
static const uint8_t generic[] = {
    0x05, 0x01, 0x09, 0x04, 0xa1, 0x01, 0x85, 0x01,
    0xa1, 0x02, 0x15, 0x00, 0x25, 0xff, 0x75, 0x08, 0x95, 0x02, 0x09, 0x30, 0x09, 0x31, 0x81, 0x02,
    0x95, 0x02, 0x81, 0x01,
    0x25, 0x07, 0x75, 0x04, 0x95, 0x01, 0x09, 0x39, 0x81, 0x42,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x0c, 0x25, 0x01, 0x75, 0x01, 0x95, 0x0c, 0x81, 0x02,
    0x06, 0x00, 0xff, 0x75, 0x08, 0x95, 0x02, 0x09, 0x01, 0x91, 0x02, 0xc0, 0xc0,
};

/* no IDs: 16 signed bits each way, the d-pad as four usages, push and pop, a long item */
static const uint8_t wide[] = {
    0x05, 0x01, 0x09, 0x05, 0xa1, 0x01,
    0xfe, 0x02, 0x10, 0xaa, 0xbb,
    0x16, 0x00, 0x80, 0x26, 0xff, 0x7f, 0x75, 0x10, 0x95, 0x02, 0x09, 0x30, 0x09, 0x31,
    0xa4, 0x25, 0x01, 0xb4, 0x81, 0x02,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x04, 0x19, 0x90, 0x29, 0x93, 0x81, 0x02,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x02, 0x95, 0x02, 0x81, 0x02, 0xc0,
};

/* two players, as a twin adapter: report IDs 1 and 2 */
#define PLAYER(id) 0x05, 0x01, 0x09, 0x04, 0xa1, 0x01, 0x85, id, 0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, \
    0x95, 0x02, 0x09, 0x30, 0x09, 0x31, 0x81, 0x02, 0x05, 0x09, 0x19, 0x01, 0x29, 0x08, 0x25, 0x01, 0x75, 0x01, \
    0x95, 0x08, 0x81, 0x02, 0xc0
static const uint8_t twin[] = { PLAYER(1), PLAYER(2) };

static const uint8_t mouse[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00,
    0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30,
    0x09, 0x31, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xc0, 0xc0,
};

/* the same with a wheel; and one with report IDs, 12 bits a way, a 16-bit wheel and a second collection of keys */
static const uint8_t wheeled[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00,
    0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30,
    0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06, 0xc0, 0xc0,
};
static const uint8_t fancy[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x85, 0x02, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x10,
    0x15, 0x00, 0x25, 0x01, 0x95, 0x10, 0x75, 0x01, 0x81, 0x02, 0x05, 0x01, 0x16, 0x01, 0xf8, 0x26, 0xff, 0x07,
    0x75, 0x0c, 0x95, 0x02, 0x09, 0x30, 0x09, 0x31, 0x81, 0x06, 0x16, 0x01, 0x80, 0x26, 0xff, 0x7f, 0x75, 0x10,
    0x95, 0x01, 0x09, 0x38, 0x81, 0x06, 0xc0, 0xc0,
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, 0x01, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x15, 0x00, 0x25, 0x65,
    0x75, 0x08, 0x95, 0x06, 0x81, 0x00, 0xc0,
};

static void test_mice(void)
{
    struct pad m;
    int b, x, y, w;
#define MOUSE(r, bb, xx, yy, ww) CHECK(mouse_report(&m, r, sizeof r, &b, &x, &y, &w) && b == bb && x == xx && y == yy && w == ww)

    CHECK(!mouse_parse(&m, mouse, sizeof mouse));           /* no wheel: the boot protocol does */
    CHECK(!mouse_parse(&m, generic, sizeof generic) && !mouse_parse(&m, wheeled, 0));
    CHECK(!pad_parse(&m, wheeled, sizeof wheeled, 0) && !pad_parse(&m, fancy, sizeof fancy, 0));

    CHECK(mouse_parse(&m, wheeled, sizeof wheeled) && m.bytes == 4 && !m.has_ids);
    MOUSE(((const uint8_t[]){ 0x01, 5, 0xfd, 1 }), 1, 5, -3, 1);
    MOUSE(((const uint8_t[]){ 0x06, 0, 0x81, 0xff }), 6, 0, -127, -1);
    MOUSE(((const uint8_t[]){ 0x00, 0, 0, 0 }), 0, 0, 0, 0);

    CHECK(mouse_parse(&m, fancy, sizeof fancy) && m.bytes == 8 && m.has_ids);
    MOUSE(((const uint8_t[]){ 2, 0x02, 0x00, 0xfe, 0x3f, 0x00, 0xfe, 0xff }), 2, -2, 3, -2);
    MOUSE(((const uint8_t[]){ 2, 0x81, 0x01, 0xff, 0x07, 0x80, 0, 0 }), 1, 127, -127, 0);      /* the fourth on: not ours */
    CHECK(!mouse_report(&m, (const uint8_t[]){ 1, 4, 0, 0, 0, 0, 0 }, 7, &b, &x, &y, &w));      /* its keys */
    CHECK(!mouse_report(&m, (const uint8_t[]){ 2 }, 1, &b, &x, &y, &w) && b == 1);
    CHECK(!mouse_report(&m, (const uint8_t[]){ 2 }, 0, &b, &x, &y, &w));
}

static void test_generic(void)
{
    struct pad p;
    CHECK(pad_parse(&p, generic, sizeof generic, 0));
    CHECK(p.has_ids && p.fields == 15);
    CHECK(!pad_parse(&p, generic, sizeof generic, 1));
    CHECK(pad_parse(&p, generic, sizeof generic, 0));

    /*             id    x     y   pad   pad  hat|b1-4 b5-12 */
    uint8_t r[] = { 1, 0x80, 0x80, 0, 0, 0x0f, 0 };
    CHECK(pad_report(&p, r, sizeof r) == 0);
    r[1] = 0;
    CHECK(pad_report(&p, r, sizeof r) == PAD_LEFT);
    r[1] = 255; r[2] = 0;
    CHECK(pad_report(&p, r, sizeof r) == (PAD_RIGHT | PAD_UP));
    r[1] = 0x80; r[2] = 255;
    CHECK(pad_report(&p, r, sizeof r) == PAD_DOWN);
    r[2] = 0x80;
    static const uint16_t ways[8] = {
        PAD_UP, PAD_UP | PAD_RIGHT, PAD_RIGHT, PAD_DOWN | PAD_RIGHT,
        PAD_DOWN, PAD_DOWN | PAD_LEFT, PAD_LEFT, PAD_UP | PAD_LEFT,
    };
    for (int i = 0; i < 8; i++) {
        r[5] = i;
        CHECK(pad_report(&p, r, sizeof r) == ways[i]);
    }
    r[5] = 0x1f;
    CHECK(pad_report(&p, r, sizeof r) == PAD_FIRE);
    r[5] = 0x2f;
    CHECK(pad_report(&p, r, sizeof r) == PAD_FIRE2);
    r[5] = 0xcf; r[6] = 0x13;
    CHECK(pad_report(&p, r, sizeof r) == (PAD_GREEN | PAD_YELLOW | PAD_RWD | PAD_FFW | PAD_PLAY));
    /* another report's ID, and a short report, change nothing */
    uint8_t other[] = { 2, 0, 0, 0, 0, 0, 0 };
    CHECK(pad_report(&p, other, sizeof other) == (PAD_GREEN | PAD_YELLOW | PAD_RWD | PAD_FFW | PAD_PLAY));
    CHECK(pad_report(&p, r, 0) == (PAD_GREEN | PAD_YELLOW | PAD_RWD | PAD_FFW | PAD_PLAY));
    r[1] = 0;
    CHECK(pad_report(&p, r, 2) == (PAD_LEFT | PAD_GREEN | PAD_YELLOW | PAD_RWD | PAD_FFW | PAD_PLAY));
}

static void test_wide(void)
{
    struct pad p;
    CHECK(pad_parse(&p, wide, sizeof wide, 0));
    CHECK(!p.has_ids && p.fields == 8);
    uint8_t r[] = { 0, 0, 0, 0, 0 };
    CHECK(pad_report(&p, r, sizeof r) == 0);
    r[1] = 0x80; r[3] = 0x7f;
    CHECK(pad_report(&p, r, sizeof r) == (PAD_LEFT | PAD_DOWN));
    r[1] = r[3] = 0;
    static const uint16_t dpad[4] = { PAD_UP, PAD_DOWN, PAD_RIGHT, PAD_LEFT };
    for (int i = 0; i < 4; i++) {
        r[4] = 1 << i;
        CHECK(pad_report(&p, r, sizeof r) == dpad[i]);
    }
    r[4] = 0x03;                                    /* up and down at once */
    CHECK(pad_report(&p, r, sizeof r) == 0);
    r[4] = 0x20;
    CHECK(pad_report(&p, r, sizeof r) == PAD_FIRE2);
}

static void test_others(void)
{
    struct pad a, b;
    CHECK(pad_parse(&a, twin, sizeof twin, 0));
    CHECK(pad_parse(&b, twin, sizeof twin, 1));
    uint8_t r[] = { 2, 0, 0x80, 1 };
    CHECK(pad_report(&a, r, sizeof r) == 0);
    CHECK(pad_report(&b, r, sizeof r) == (PAD_LEFT | PAD_FIRE));
    CHECK(!pad_parse(&a, mouse, sizeof mouse, 0));
    CHECK(!pad_parse(&a, generic, 0, 0));

    uint8_t x[20] = { 0x00, 0x14 };
    uint16_t s = 0x1234;
    CHECK(pad_x360_report(x, sizeof x, &s) && s == 0);
    x[2] = 0x11; x[3] = 0x10;
    CHECK(pad_x360_report(x, sizeof x, &s) && s == (PAD_UP | PAD_PLAY | PAD_FIRE));
    x[2] = x[3] = 0;
    x[7] = 0x80; x[9] = 0x7f;                       /* stick left and up */
    CHECK(pad_x360_report(x, sizeof x, &s) && s == (PAD_LEFT | PAD_UP));
    x[0] = 1;
    CHECK(!pad_x360_report(x, sizeof x, &s) && s == (PAD_LEFT | PAD_UP));
    x[0] = 0;
    CHECK(!pad_x360_report(x, 13, &s));
}

/* decode JOYxDAT as an Amiga program does */
static void test_joydat(void)
{
    for (int s = 0; s < 16; s++) {
        if ((s & 3) == 3 || (s & 12) == 12)
            continue;
        uint16_t d = pad_joydat(s);
        CHECK(!!(d & 0x0002) == !!(s & PAD_RIGHT));
        CHECK(!!(d & 0x0200) == !!(s & PAD_LEFT));
        CHECK(((d ^ d >> 1) & 1) == !!(s & PAD_DOWN));
        CHECK(((d >> 8 ^ d >> 9) & 1) == !!(s & PAD_UP));
    }
}

/* read the pad as lowlevel.library does: pin 5 low, fire an output, read then clock */
static unsigned read_cd32(struct pad_port *pp, uint16_t state)
{
    int port = pp->port;
    uint8_t line = 0x40 << port;
    unsigned got = 0;

    pad_cia(pp, 0xff, line);
    pad_potgo(pp, port ? 0x2000 : 0x0200);
    pad_cia(pp, 0xff & ~line, line);
    for (int i = 0; i < 10; i++) {
        uint16_t potgor = 0xff00 & ~pad_potgor(pp, state);
        got |= (unsigned)!(potgor & (port ? 0x4000 : 0x0400)) << i;     /* 1: pressed, or a zero bit */
        CHECK(pad_fire(pp, state) == 0);
        pad_cia(pp, 0xff, line);
        pad_cia(pp, 0xff & ~line, line);
    }
    pad_potgo(pp, 0xff00);
    pad_cia(pp, 0xff, 0x03);
    return got;
}

static void test_ports(void)
{
    static const uint16_t order[7] = { PAD_FIRE2, PAD_FIRE, PAD_YELLOW, PAD_GREEN, PAD_FFW, PAD_RWD, PAD_PLAY };
    for (int port = 0; port < 2; port++) {
        struct pad_port pp;
        pad_port_reset(&pp, port);
        uint16_t p9 = port ? 0x4000 : 0x0400;
        CHECK(pad_potgor(&pp, 0) == 0);
        CHECK(pad_potgor(&pp, PAD_FIRE2) == p9);
        CHECK(pad_fire(&pp, PAD_FIRE) && !pad_fire(&pp, PAD_FIRE2));
        for (int i = 0; i < 7; i++)
            for (int k = 0; k < 2; k++)             /* twice: it starts over */
                CHECK(read_cd32(&pp, order[i]) == ((1u << i) | 0x300));   /* a one at bit 7, then zeros */
        CHECK(read_cd32(&pp, 0) == 0x300);
        CHECK(pad_potgor(&pp, PAD_FIRE2) == p9);    /* a joystick again */
    }
}

static uint32_t seed = 1;
static uint32_t rnd(uint32_t n)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}

/* the length of the longest report, and the known devices' buttons */
static void test_devices(void)
{
    struct pad p;
    CHECK(pad_parse(&p, generic, sizeof generic, 0) && p.bytes == 7);
    CHECK(pad_parse(&p, wide, sizeof wide, 0) && p.bytes == 5);
    CHECK(pad_parse(&p, twin, sizeof twin, 1) && p.bytes == 4);

    static const struct { uint16_t vendor, product, button[8]; } want[] = {
        /* THEGamepad: top, right, bottom, left */
        { 0x1c59, 0x0026, { PAD_YELLOW, PAD_FIRE2, PAD_FIRE, PAD_GREEN, PAD_RWD, PAD_FFW, PAD_PLAY, PAD_PLAY } },
        { 0x1c59, 0x0024, { PAD_FIRE, PAD_FIRE2, PAD_GREEN, PAD_YELLOW, PAD_RWD, PAD_FFW, PAD_PLAY, PAD_PLAY } },
        /* DualShock 4: square, cross, circle, triangle */
        { 0x054c, 0x09cc, { PAD_GREEN, PAD_FIRE, PAD_FIRE2, PAD_YELLOW, PAD_RWD, PAD_FFW, PAD_RWD, PAD_FFW } },
        { 0x1234, 0x0001, { PAD_FIRE, PAD_FIRE2, PAD_GREEN, PAD_YELLOW, PAD_RWD, PAD_FFW, PAD_RWD, PAD_FFW } },
    };
    for (unsigned d = 0; d < sizeof want / sizeof want[0]; d++) {
        CHECK(pad_parse(&p, generic, sizeof generic, 0));
        pad_map_device(&p, want[d].vendor, want[d].product);
        for (int b = 0; b < 8; b++) {
            uint8_t r[] = { 1, 0x80, 0x80, 0, 0, 0x0f, 0 };
            r[b < 4 ? 5 : 6] |= b < 4 ? 0x10 << b : 1 << (b - 4);
            CHECK(pad_report(&p, r, sizeof r) == want[d].button[b]);
        }
    }
}

/* random and damaged descriptors, in buffers of exactly their size so that the sanitiser sees any step beyond */
static void fuzz(long rounds)
{
    static const uint8_t *const base[] = { generic, wide, twin, mouse, wheeled, fancy };
    static const uint32_t size[] = { sizeof generic, sizeof wide, sizeof twin, sizeof mouse, sizeof wheeled, sizeof fancy };
    static const uint8_t items[] = { 0x05, 0x06, 0x09, 0x0b, 0x15, 0x17, 0x25, 0x27, 0x75, 0x77, 0x81, 0x85, 0x95,
                                     0x97, 0xa1, 0xa4, 0xb4, 0xc0, 0xfe, 0x19, 0x29, 0x91 };
    long accepted = 0, mice = 0;

    for (long n = 0; n < rounds; n++) {
        uint32_t b = rnd(7), length = b < 6 ? size[b] : rnd(200);
        if (b < 6 && !rnd(4))
            length = rnd(length + 1);
        uint8_t *d = malloc(length ? length : 1);
        for (uint32_t i = 0; i < length; i++)
            d[i] = b < 6 ? base[b][i] : rnd(2) ? items[rnd(sizeof items)] : rnd(256);
        for (uint32_t i = rnd(8); length && i; i--) {
            uint32_t at = rnd(length);
            d[at] = rnd(3) ? rnd(256) : rnd(2) ? items[rnd(sizeof items)] : 0xff;
        }
        struct pad p;
        if (mouse_parse(&p, d, length)) {
            mice++;
            for (int k = 0; k < 8; k++) {
                uint32_t rl = rnd(20);
                uint8_t *r = malloc(rl ? rl : 1);
                int b, x, y, w;
                for (uint32_t i = 0; i < rl; i++)
                    r[i] = rnd(4) ? rnd(256) : rnd(3);
                mouse_report(&p, r, rl, &b, &x, &y, &w);
                if (b & ~7 || x < -127 || x > 127 || y < -127 || y > 127 || w < -127 || w > 127)
                    CHECK(0);
                free(r);
            }
        }
        if (pad_parse(&p, d, length, rnd(3))) {
            accepted++;
            CHECK(p.fields > 0 && p.fields <= PAD_FIELDS);
            for (int k = 0; k < 8; k++) {
                uint32_t rl = rnd(65);
                uint8_t *r = malloc(rl ? rl : 1);
                for (uint32_t i = 0; i < rl; i++)
                    r[i] = rnd(4) ? rnd(256) : rnd(3);
                uint16_t s = pad_report(&p, r, rl);
                if (s & ~0x7ff)
                    CHECK(0);
                uint16_t x = 0;
                pad_x360_report(r, rl, &x);
                free(r);
            }
        }
        free(d);
    }
    printf("fuzzed %ld descriptors, %ld taken for pads, %ld for mice\n", rounds, accepted, mice);
}

int main(int argc, char **argv)
{
    test_generic();
    test_wide();
    test_others();
    test_mice();
    test_devices();
    test_joydat();
    test_ports();
    fuzz(argc > 1 ? atol(argv[1]) : 300000);
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
