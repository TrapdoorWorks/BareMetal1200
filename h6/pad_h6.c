/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See pad_h6.h. The descriptor and the reports come from the device and are not trusted: every length is checked.
 * Bytes are read one at a time, so the CPU may be either way round. The HID rules are those of the Device Class
 * Definition for HID 1.11; the CD32 pad behaves as in WinUAE.
 */

#include <stdint.h>

#include "pad_h6.h"

#define KIND_X          1
#define KIND_Y          2
#define KIND_HAT        3
#define KIND_BUTTON     4
#define KIND_DPAD_UP    5       /* then down, right, left, as the usages 0x90 to 0x93 */
#define KIND_WHEEL      9

#define MAX_USAGES      32
#define MAX_IDS         16
#define MAX_STACK       4
#define MAX_BITS        0xffffu

struct globals {
    uint32_t page, size, count, umax;
    int32_t min, max;
    uint8_t id;
};

struct locals {
    uint32_t usage[MAX_USAGES], first, last;
    int usages, range;
};

static const uint16_t default_map[PAD_BUTTONS] = {
    PAD_FIRE, PAD_FIRE2, PAD_GREEN, PAD_YELLOW, PAD_RWD, PAD_FFW, PAD_RWD, PAD_FFW, PAD_PLAY, PAD_PLAY,
};

/*
 * The button orders of known devices, as SDL's controller database has them for Linux (its b0 is HID button 1), with
 * the bottom face button as CD32 red, right as blue, left as green and top as yellow.
 */
static const uint16_t thec64_map[PAD_BUTTONS] = {
    PAD_FIRE, PAD_FIRE2, PAD_GREEN, PAD_YELLOW, PAD_RWD, PAD_FFW, PAD_PLAY, PAD_PLAY,
};
static const uint16_t thegamepad_map[PAD_BUTTONS] = {       /* top, right, bottom, left, shoulders, back, start */
    PAD_YELLOW, PAD_FIRE2, PAD_FIRE, PAD_GREEN, PAD_RWD, PAD_FFW, PAD_PLAY, PAD_PLAY,
};
static const uint16_t sony_map[PAD_BUTTONS] = {             /* square, cross, circle, triangle; also Logitech's */
    PAD_GREEN, PAD_FIRE, PAD_FIRE2, PAD_YELLOW, PAD_RWD, PAD_FFW, PAD_RWD, PAD_FFW, PAD_PLAY, PAD_PLAY,
};

static const struct {
    uint16_t vendor, product;
    const uint16_t *map;
} known[] = {
    { 0x1c59, 0x0023, thec64_map },         /* THEC64 joystick (not in SDL's list: taken to be as 0024) */
    { 0x1c59, 0x0024, thec64_map },         /* THEC64 joystick */
    { 0x1c59, 0x0026, thegamepad_map },     /* THEGamepad */
    { 0x054c, 0x05c4, sony_map },           /* DualShock 4 */
    { 0x054c, 0x09cc, sony_map },
    { 0x054c, 0x0ce6, sony_map },           /* DualSense */
    { 0x046d, 0xc216, sony_map },           /* Logitech F310 and Dual Action, switch at D */
    { 0x046d, 0xc219, sony_map },           /* Logitech F710, switch at D */
};

void pad_map_device(struct pad *pad, uint16_t vendor, uint16_t product)
{
    for (unsigned i = 0; i < sizeof known / sizeof known[0]; i++)
        if (known[i].vendor == vendor && known[i].product == product)
            for (int k = 0; k < PAD_BUTTONS; k++)
                pad->map[k] = known[i].map[k];
}

/* the i'th usage of the main item at hand, page in the upper half; 0 for none */
static uint32_t usage_of(const struct locals *l, uint32_t i)
{
    if (l->usages)
        return l->usage[i < (uint32_t)l->usages ? i : (uint32_t)l->usages - 1];
    if (l->range == 3 && l->last >= l->first)
        return i <= l->last - l->first ? l->first + i : l->last;
    return 0;
}

static void add_field(struct pad *pad, const struct globals *g, uint32_t usage, uint32_t offset, int mouse)
{
    uint32_t page = usage >> 16, id = usage & 0xffff;
    int kind = 0, button = 0;

    if (page == 1) {
        if (id == 0x30)
            kind = KIND_X;
        else if (id == 0x31)
            kind = KIND_Y;
        else if (id == 0x38 && mouse)
            kind = KIND_WHEEL;
        else if (mouse)
            return;
        else if (id == 0x39)
            kind = KIND_HAT;
        else if (id >= 0x90 && id <= 0x93)
            kind = KIND_DPAD_UP + (id - 0x90);
    } else if (page == 9 && id >= 1 && id <= PAD_BUTTONS) {
        kind = KIND_BUTTON;
        button = id - 1;
    }
    if (!kind || pad->fields >= PAD_FIELDS)
        return;

    struct pad_field *f = &pad->field[pad->fields++];
    f->id = g->id;
    f->kind = kind;
    f->button = button;
    f->size = g->size;
    f->offset = offset;
    f->state = 0;
    f->min = g->min;
    /* many say 255 in one byte, which read as signed is -1 */
    f->max = g->min >= 0 && g->max < g->min ? (int32_t)(g->umax & 0x7fffffff) : g->max;
    if (f->max <= f->min) {
        f->min = 0;
        f->max = g->size < 31 ? (int32_t)((1u << g->size) - 1) : 0x7fffffff;
    }
}

/* the fields of a pad's collection, or with mouse of a mouse's */
static int parse(struct pad *pad, const uint8_t *desc, uint32_t length, int index, int mouse)
{
    struct globals g, stack[MAX_STACK];
    struct locals l;
    uint8_t ids[MAX_IDS];
    uint32_t bits[MAX_IDS];
    int n_ids = 0, sp = 0, depth = 0, inside = 0, seen = 0;

    pad->fields = 0;
    pad->has_ids = 0;
    pad->bytes = 0;
    for (int i = 0; i < PAD_BUTTONS; i++)
        pad->map[i] = default_map[i];
    g.page = g.size = g.count = g.umax = 0;
    g.min = g.max = 0;
    g.id = 0;
    l.usages = l.range = 0;
    l.first = l.last = 0;

    uint32_t at = 0;
    while (at < length) {
        uint8_t prefix = desc[at++];

        if (prefix == 0xfe) {                           /* a long item: skip it */
            if (length - at < 2 || length - at - 2 < desc[at])
                break;
            at += 2u + desc[at];
            continue;
        }
        uint32_t size = (prefix & 3) == 3 ? 4 : prefix & 3;
        if (length - at < size)
            break;
        uint32_t u = 0;
        for (uint32_t i = 0; i < size; i++)
            u |= (uint32_t)desc[at + i] << (8 * i);
        at += size;
        int32_t s = size == 1 ? (int8_t)u : size == 2 ? (int16_t)u : (int32_t)u;

        switch (prefix & 0xfc) {
        /* global items */
        case 0x04: g.page = u & 0xffff; break;
        case 0x14: g.min = s; break;
        case 0x24: g.max = s; g.umax = u; break;
        case 0x74: g.size = u; break;
        case 0x94: g.count = u; break;
        case 0x84:
            if (u == 0 || u > 255)
                return 0;
            g.id = u;
            pad->has_ids = 1;
            break;
        case 0xa4:
            if (sp >= MAX_STACK)
                return 0;
            stack[sp++] = g;
            break;
        case 0xb4:
            if (!sp)
                return 0;
            g = stack[--sp];
            break;

        /* local items; a usage of four bytes brings its own page */
        case 0x08:
            if (l.usages < MAX_USAGES)
                l.usage[l.usages++] = size == 4 ? u : g.page << 16 | u;
            break;
        case 0x18: l.first = size == 4 ? u : g.page << 16 | u; l.range |= 1; break;
        case 0x28: l.last = size == 4 ? u : g.page << 16 | u; l.range |= 2; break;

        /* main items */
        case 0xa0: {                                    /* collection */
            uint32_t usage = usage_of(&l, 0);
            depth++;
            if (!inside && u == 1 && (mouse ? usage == 0x10002 : usage == 0x10004 || usage == 0x10005 || usage == 0x10008) && seen++ == index)
                inside = depth;
            l.usages = l.range = 0;
            break;
        }
        case 0xc0:                                      /* its end */
            if (inside == depth)
                inside = 0;
            if (depth)
                depth--;
            l.usages = l.range = 0;
            break;
        case 0x80: {                                    /* input */
            int i = 0;
            while (i < n_ids && ids[i] != g.id)
                i++;
            if (i == n_ids) {
                if (n_ids >= MAX_IDS)
                    return 0;
                ids[n_ids] = g.id;
                bits[n_ids++] = 0;
            }
            if (g.size > MAX_BITS || g.count > MAX_BITS || (uint64_t)g.size * g.count > MAX_BITS - bits[i])
                return 0;
            /* data, variable, absolute; a mouse's ways are relative, its buttons not */
            if (inside && ((u & 7) == 2 || (mouse && (u & 7) == 6)) && (!mouse || (g.page == 9) == !(u & 4)) && g.size >= 1 && g.size <= 32)
                for (uint32_t k = 0; k < g.count && k < 256; k++)
                    add_field(pad, &g, usage_of(&l, k), bits[i] + k * g.size, mouse);
            bits[i] += g.size * g.count;
            l.usages = l.range = 0;
            break;
        }
        case 0x90:                                      /* output */
        case 0xb0:                                      /* feature */
            l.usages = l.range = 0;
            break;
        }
    }

    for (int i = 0; i < n_ids; i++) {
        uint32_t n = (bits[i] + 7) / 8 + pad->has_ids;
        if (n > pad->bytes)
            pad->bytes = (uint16_t)n;
    }
    for (int i = 0; i < pad->fields && !mouse; i++)
        if (pad->field[i].kind != KIND_BUTTON)
            return 1;
    for (int i = 0; i < pad->fields && mouse; i++) {
        int ways = 0;
        for (int k = 0; k < pad->fields; k++)
            if (pad->field[k].id == pad->field[i].id)
                ways |= pad->field[k].kind == KIND_X ? 1 : pad->field[k].kind == KIND_Y ? 2 :
                        pad->field[k].kind == KIND_WHEEL ? 4 : 0;
        if (ways == 7)
            return 1;
    }
    pad->fields = 0;
    return 0;
}

int pad_parse(struct pad *pad, const uint8_t *desc, uint32_t length, int index)
{
    return parse(pad, desc, length, index, 0);
}

int mouse_parse(struct pad *mouse, const uint8_t *desc, uint32_t length)
{
    return parse(mouse, desc, length, 0, 1);
}

static uint32_t bits_of(const struct pad_field *f, const uint8_t *report)
{
    uint32_t raw = 0;

    for (uint32_t k = 0; k < f->size; k++) {
        uint32_t bit = f->offset + k;
        raw |= (uint32_t)((report[bit / 8] >> (bit % 8)) & 1) << k;
    }
    return raw;
}

/* no further than the boot protocol's one byte says: the Amiga's own counters hold no more */
static int within(int64_t v)
{
    return v < -127 ? -127 : v > 127 ? 127 : (int)v;
}

int mouse_report(struct pad *mouse, const uint8_t *report, uint32_t length, int *buttons, int *dx, int *dy, int *wheel)
{
    int64_t x = 0, y = 0, turned = 0;
    uint8_t id = 0;
    int ours = 0;

    *buttons = 0;
    if (mouse->has_ids && length) {
        id = report[0];
        report++;
        length--;
    }
    for (int i = 0; i < mouse->fields; i++) {
        struct pad_field *f = &mouse->field[i];

        if (f->id == id && ((uint32_t)f->offset + f->size + 7) / 8 <= length) {
            int64_t v = bits_of(f, report);
            ours = 1;
            if (f->kind == KIND_BUTTON)
                f->state = v != 0;
            else if (f->size > 1 && (v >> (f->size - 1)) & 1)
                v -= (int64_t)1 << f->size;
            if (f->kind == KIND_X)
                x += v;
            else if (f->kind == KIND_Y)
                y += v;
            else if (f->kind == KIND_WHEEL)
                turned += v;
        }
        if (f->kind == KIND_BUTTON && f->state && f->button < 3)
            *buttons |= 1 << f->button;
    }
    *dx = within(x);
    *dy = within(y);
    *wheel = within(turned);
    return ours;
}

/* opposite directions at once, which no joystick can do, are neither */
static uint16_t tidy(uint16_t state)
{
    if ((state & (PAD_UP | PAD_DOWN)) == (PAD_UP | PAD_DOWN))
        state &= ~(PAD_UP | PAD_DOWN);
    if ((state & (PAD_LEFT | PAD_RIGHT)) == (PAD_LEFT | PAD_RIGHT))
        state &= ~(PAD_LEFT | PAD_RIGHT);
    return state;
}

static uint16_t field_state(const struct pad *pad, const struct pad_field *f, uint32_t raw)
{
    static const uint8_t hat[8] = {
        PAD_UP, PAD_UP | PAD_RIGHT, PAD_RIGHT, PAD_DOWN | PAD_RIGHT,
        PAD_DOWN, PAD_DOWN | PAD_LEFT, PAD_LEFT, PAD_UP | PAD_LEFT,
    };

    if (f->kind == KIND_BUTTON)
        return raw ? pad->map[f->button] : 0;
    if (f->kind >= KIND_DPAD_UP) {
        static const uint8_t way[4] = { PAD_UP, PAD_DOWN, PAD_RIGHT, PAD_LEFT };
        return raw ? way[f->kind - KIND_DPAD_UP] : 0;
    }

    int64_t v = raw;
    if (f->min < 0 && (raw >> (f->size - 1)) & 1)
        v -= (int64_t)1 << f->size;
    if (v < f->min || v > f->max)               /* a hat's "nothing" */
        return 0;
    int64_t range = (int64_t)f->max - f->min;

    if (f->kind == KIND_HAT) {
        int64_t way = v - f->min;
        if (range == 3)                         /* four ways only */
            way *= 2;
        return way < 8 ? hat[way] : 0;
    }
    if ((v - f->min) * 4 < range)
        return f->kind == KIND_X ? PAD_LEFT : PAD_UP;
    if ((f->max - v) * 4 < range)
        return f->kind == KIND_X ? PAD_RIGHT : PAD_DOWN;
    return 0;
}

uint16_t pad_report(struct pad *pad, const uint8_t *report, uint32_t length)
{
    uint8_t id = 0;
    uint16_t state = 0;

    if (pad->has_ids && length) {
        id = report[0];
        report++;
        length--;
    }
    for (int i = 0; i < pad->fields; i++) {
        struct pad_field *f = &pad->field[i];

        /* a report with another ID, or too short, leaves the field as it was */
        if (f->id == id && ((uint32_t)f->offset + f->size + 7) / 8 <= length) {
            f->state = field_state(pad, f, bits_of(f, report));
        }
        state |= f->state;
    }
    return tidy(state);
}

int pad_x360_report(const uint8_t *r, uint32_t length, uint16_t *state)
{
    if (length < 14 || r[0] != 0x00 || r[1] != 0x14)
        return 0;

    static const uint16_t bit[16] = {
        PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, PAD_PLAY /* start */, PAD_PLAY /* back */, 0, 0,
        PAD_RWD, PAD_FFW, 0, 0, PAD_FIRE /* A */, PAD_FIRE2 /* B */, PAD_GREEN /* X */, PAD_YELLOW /* Y */,
    };
    uint32_t buttons = r[2] | (uint32_t)r[3] << 8;
    uint16_t s = 0;

    for (int i = 0; i < 16; i++)
        if (buttons >> i & 1)
            s |= bit[i];

    /* the left stick: signed, up is positive */
    int x = (int16_t)(r[6] | r[7] << 8), y = (int16_t)(r[8] | r[9] << 8);
    if (x < -16384)
        s |= PAD_LEFT;
    if (x > 16384)
        s |= PAD_RIGHT;
    if (y > 16384)
        s |= PAD_UP;
    if (y < -16384)
        s |= PAD_DOWN;
    *state = tidy(s);
    return 1;
}

/* right and left are bits 1 and 9; down and up are those turned over by bits 0 and 8 */
uint16_t pad_joydat(uint16_t state)
{
    int up = !!(state & PAD_UP), down = !!(state & PAD_DOWN);
    int left = !!(state & PAD_LEFT), right = !!(state & PAD_RIGHT);

    return (uint16_t)(left << 9 | (up ^ left) << 8 | right << 1 | (down ^ right));
}

/* POTGO and POTGOR: pin 9 (second button) and pin 5 of the port, each with a data and an output-enable bit */
#define P5DAT(p)    (0x0100u << (4 * (p)))
#define P5DIR(p)    (0x0200u << (4 * (p)))
#define P9DAT(p)    (0x0400u << (4 * (p)))
#define P9DIR(p)    (0x0800u << (4 * (p)))

/* pin 5 driven low: the pad hands its buttons out one by one */
static int shifting(const struct pad_port *p)
{
    return (p->potgo & P5DIR(p->port)) && !(p->potgo & P5DAT(p->port));
}

void pad_port_reset(struct pad_port *p, int port)
{
    p->port = port & 1;
    p->potgo = 0;
    p->shifter = 8;
    p->clock = 1;
}

void pad_potgo(struct pad_port *p, uint16_t value)
{
    p->potgo = value;
    if (!shifting(p))
        p->shifter = 8;             /* back to blue */
}

/* the fire line is the clock, driven by the Amiga: each rise goes on to the next button */
void pad_cia(struct pad_port *p, uint8_t pra, uint8_t ddra)
{
    uint8_t line = 0x40 << p->port;
    int high = !(ddra & line) || (pra & line);

    if (shifting(p) && (ddra & line) && high && !p->clock && p->shifter > 0)
        p->shifter--;
    p->clock = high;
}

int pad_fire(const struct pad_port *p, uint16_t state)
{
    return !shifting(p) && (state & PAD_FIRE) != 0;
}

uint16_t pad_potgor(const struct pad_port *p, uint16_t state)
{
    /* at 8 blue, down to 2 play; then a one, then zeros: that is how a game knows a CD32 pad from a joystick */
    static const uint16_t order[9] = {
        0, 0, PAD_PLAY, PAD_RWD, PAD_FFW, PAD_GREEN, PAD_YELLOW, PAD_FIRE, PAD_FIRE2,
    };
    uint16_t clear = 0;
    int n = p->port;

    if (shifting(p))
        clear |= P5DAT(n);
    if (p->shifter <= 0 || (state & order[p->shifter > 8 ? 8 : p->shifter]))
        clear |= P9DAT(n);
    if ((p->potgo & P9DIR(n)) && !(p->potgo & P9DAT(n)))
        clear |= P9DAT(n);
    return clear;
}
