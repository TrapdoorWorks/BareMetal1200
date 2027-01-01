/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The inverse of config_h6.c: the text of baremetal/configs/NAME.cfg and default.txt. What may be written is what that
 * parser reads back unchanged, which is also what U-Boot's "env import -t -r" reads the same way: so a configuration's
 * text is parsed again here, and refused if anything in it came out otherwise.
 *
 * No C library: it builds into Emu68 and on a PC (configwritetest/). Text is made a byte at a time, so the processor's
 * byte order does not matter.
 */

#include <stdint.h>

#include "config_write_h6.h"

typedef struct {
    char *at;
    uint32_t size, used;    /* size counts the 0 at the end */
    int full;
} text_t;

static text_t start(char *to, uint32_t room)
{
    text_t t = { to, room > H6_CONFIG_FILE_MAX + 1 ? H6_CONFIG_FILE_MAX + 1 : room, 0, 0 };

    return t;
}

static void add_byte(text_t *t, char c)
{
    if (t->used + 1 < t->size)
        t->at[t->used++] = c;
    else
        t->full = 1;
}

static void add(text_t *t, const char *s)
{
    while (*s)
        add_byte(t, *s++);
}

static void add_line(text_t *t, const char *key, const char *value)
{
    add(t, key);
    add_byte(t, '=');
    add(t, value);
    add_byte(t, '\n');
}

static void add_number(text_t *t, const char *key, uint32_t n)
{
    char digits[11];
    int i = sizeof digits - 1;

    digits[i] = 0;
    do
        digits[--i] = (char)('0' + n % 10);
    while (n /= 10);
    add_line(t, key, digits + i);
}

static int finish(text_t *t)
{
    if (t->full || !t->size) {
        if (t->size)
            t->at[0] = 0;
        return -1;
    }
    t->at[t->used] = 0;
    return (int)t->used;
}

/* is there a 0 within max + 1 bytes? */
static int ends(const char *s, uint32_t max)
{
    for (uint32_t i = 0; i <= max; i++)
        if (!s[i])
            return 1;
    return 0;
}

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

static int same(const h6_config_t *a, const h6_config_t *b)
{
    return equal(a->kickstart, b->kickstart) && equal(a->extrom, b->extrom) && equal(a->harddrive, b->harddrive) && equal(a->harddrive1, b->harddrive1) && equal(a->df0, b->df0) &&
           equal(a->df1, b->df1) && equal(a->df2, b->df2) && equal(a->df3, b->df3) &&
           a->floppydrives == b->floppydrives && a->ntsc == b->ntsc && equal(a->shared, b->shared) && equal(a->cd, b->cd) && a->graphicscard == b->graphicscard &&
           a->sharedboot == b->sharedboot && a->sharedreadonly == b->sharedreadonly && a->chipmem == b->chipmem && a->fastmem == b->fastmem && a->z3mem == b->z3mem && a->rtgmem == b->rtgmem && a->stereo == b->stereo && a->floppyclick == b->floppyclick && a->hardsound == b->hardsound && a->port0 == b->port0 && a->port1 == b->port1 &&
           a->cpuspeed == b->cpuspeed && a->floppyspeed == b->floppyspeed && a->network == b->network;
}

int h6_config_same(const h6_config_t *a, const h6_config_t *b)
{
    return same(a, b);
}

static const char *port(uint8_t p)
{
    return p == H6_PORT_MOUSE ? "mouse" : p == H6_PORT_JOYSTICK ? "joystick" : "none";
}

int h6_config_format(const h6_config_t *c, char *text, uint32_t room)
{
    text_t t = start(text, room);
    h6_config_t back;
    int n;

    if (room)
        text[0] = 0;
    if (!ends(c->kickstart, H6_CONFIG_PATH_MAX) || !ends(c->extrom, H6_CONFIG_PATH_MAX) || !ends(c->harddrive, H6_CONFIG_PATH_MAX) || !ends(c->harddrive1, H6_CONFIG_PATH_MAX) ||
        !ends(c->df0, H6_CONFIG_PATH_MAX) || !ends(c->df1, H6_CONFIG_PATH_MAX) ||
        !ends(c->df2, H6_CONFIG_PATH_MAX) || !ends(c->df3, H6_CONFIG_PATH_MAX) || !ends(c->shared, H6_CONFIG_PATH_MAX) || !ends(c->cd, H6_CONFIG_PATH_MAX))
        return -1;

    add_line(&t, "kickstart", c->kickstart);
    add_line(&t, "harddrive", c->harddrive);
    add_line(&t, "harddrive1", c->harddrive1);
    add_line(&t, "df0", c->df0);
    add_line(&t, "df1", c->df1);
    add_line(&t, "df2", c->df2);
    add_line(&t, "df3", c->df3);
    add_number(&t, "floppydrives", c->floppydrives);
    add_line(&t, "video", c->ntsc ? "ntsc" : "pal");
    add_line(&t, "shared", c->shared);
    if (c->sharedboot != -128) {                /* said only when it can be booted */
        char value[5];
        int v = c->sharedboot, k = 0;
        if (v < 0) {
            value[k++] = '-';
            v = -v;
        }
        if (v >= 100)
            value[k++] = '1';
        if (v >= 10)
            value[k++] = (char)('0' + v / 10 % 10);
        value[k++] = (char)('0' + v % 10);
        value[k] = 0;
        add_line(&t, "sharedboot", value);
    }
    add_line(&t, "graphicscard", c->graphicscard ? "on" : "off");
    add_line(&t, "network", c->network ? "on" : "off");
    add_number(&t, "fastmem", c->fastmem);
    add_number(&t, "stereo", c->stereo);
    add_number(&t, "floppyclick", c->floppyclick);
    add_number(&t, "hardsound", c->hardsound);
    add_line(&t, "port0", port(c->port0));
    add_line(&t, "port1", port(c->port1));
    /* these only when set, so that a file without them is still one an earlier version reads */
    if (c->extrom[0])
        add_line(&t, "extrom", c->extrom);
    if (c->cpuspeed)
        add_line(&t, "cpuspeed", c->cpuspeed == H6_CPU_A500 ? "a500" : "a1200");
    if (c->floppyspeed != 1)
        add_number(&t, "floppyspeed", c->floppyspeed);
    if (c->sharedreadonly)
        add_line(&t, "sharedreadonly", "on");
    if (c->cd[0])
        add_line(&t, "cd", c->cd);
    if (c->rtgmem != 8)
        add_number(&t, "rtgmem", c->rtgmem);
    if (c->chipmem != 2048)
        add_number(&t, "chipmem", c->chipmem);
    if (c->z3mem)
        add_number(&t, "z3mem", c->z3mem);
    n = finish(&t);
    if (n < 0)
        return -1;

    /* a value out of range, or a path the parser refuses, trims or splits into lines, does not come back */
    if (h6_config_parse(&back, text, (uint32_t)n, 0, 0) || !same(c, &back)) {
        text[0] = 0;
        return -1;
    }
    return n;
}

/*
 * h6_config_default() reads from the stick, so its demands and the line rules are repeated here rather than tried: a
 * name it would refuse or change, and one h6_config_load() would not take
 */
static int name_writable(const char *name)
{
    uint32_t n = 0;

    if (!ends(name, H6_CONFIG_NAME_MAX))
        return 0;
    for (; name[n]; n++) {
        uint8_t c = (uint8_t)name[n];
        if ((c < 32 && c != '\t' && c != '\r') || c == 127 || c == '\\' || c == '/')
            return 0;
    }
    if (!n || name[0] == ' ' || name[0] == '\t' || name[n - 1] == ' ' || name[n - 1] == '\t' || name[n - 1] == '\r')
        return 0;
    /* default.txt names it without ".cfg" */
    return !(n > 4 && name[n - 4] == '.' && (name[n - 3] | 32) == 'c' && (name[n - 2] | 32) == 'f' &&
             (name[n - 1] | 32) == 'g');
}

int h6_config_format_default(const char *name, char *text, uint32_t room)
{
    text_t t = start(text, room);

    if (room)
        text[0] = 0;
    if (!name_writable(name))
        return -1;
    add(&t, "config=");
    for (; *name; name++) {
        uint8_t c = (uint8_t)*name;
        if (c < 0x80) {
            add_byte(&t, (char)c);
        } else {
            add_byte(&t, (char)(0xc0 | c >> 6));
            add_byte(&t, (char)(0x80 | (c & 0x3f)));
        }
    }
    add_byte(&t, '\n');
    return finish(&t);
}
