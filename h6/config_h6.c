/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Named Amiga configurations, as Amiberry has them: text files of key=value lines in baremetal/configs on the USB stick.
 *
 *     # a line that starts with # is a comment
 *     kickstart=roms/kick31.rom        required; every path is below baremetal/, or from the stick's top with a / in
 *                                      front: /THEA1200/Kickstarts/kick31.rom
 *     extrom=roms/extended.rom         an extended ROM, seen at 0xE00000 and 0xF00000: absent or empty is none
 *     harddrive=harddrives/system.vhd      the drives are optional: absent or empty is none
 *     df0=floppies/game.adf
 *     df1=
 *     df2=
 *     df3=
 *     floppydrives=2
 *     floppyspeed=1                    1, 2, 4, 8: how many times a real drive's speed floppies are read at
 *     video=pal
 *     shared=shared                    a folder, the volume Shared: in AmigaDOS; / is the whole stick
 *     sharedreadonly=off               on: the Amiga cannot change what is in it
 *     cd=cdroms/disc.iso               a CD image, read-only as CD0:; absent or empty: no CD drive
 *     graphicscard=on                  on, off
 *     chipmem=2048                     512, 1024, 2048: chip memory, in KB
 *     fastmem=8                        0, 8
 *     z3mem=0                          0, 1, 2, 4, 8, 16, 32, 64, 128: Zorro III fast memory as well, in MB
 *     rtgmem=8                         4, 8, 16: the graphics card's memory, in MB
 *     stereo=100                       0 to 100
 *     port0=mouse                      mouse, joystick, none
 *     port1=joystick
 *     cpuspeed=full                    full, a1200, a500: the 68000 held to about a stock machine's speed
 *     network=on                       on (the default), off: whether bsdsocket.library is offered to the Amiga
 *
 * The boot loader reads the same files with U-Boot's "env import -t -r", for the Kickstart. So what U-Boot would read
 * otherwise than we do is refused here: blanks around the '=', a backslash (U-Boot's escape), a key given twice, and
 * blanks at the end of the kickstart line.
 *
 * No C library: it builds into Emu68 and on a PC (configtest/). Text is taken a byte at a time, so the processor's byte
 * order does not matter.
 */

#include <stdint.h>

#include "config_h6.h"
#include "stick_h6.h"

#define ROOT        "baremetal/"
#define FOLDER      "baremetal/configs"
#define SECTOR      512

/* ---- messages ---- */

typedef struct {
    char *at;
    uint32_t size, used;
} message_t;

static void say(message_t *m, const char *t)
{
    while (*t && m->used + 1 < m->size)
        m->at[m->used++] = *t++;
    if (m->size)
        m->at[m->used] = 0;
}

static void say_number(message_t *m, uint32_t n)
{
    char digits[11];
    int i = sizeof digits - 1;

    digits[i] = 0;
    do
        digits[--i] = (char)('0' + n % 10);
    while (n /= 10);
    say(m, digits + i);
}

static message_t start_message(char *err, uint32_t errlen)
{
    message_t m = { err, errlen, 0 };

    if (errlen)
        err[0] = 0;
    return m;
}

/* "a b c" into err: -1 */
static int fail(char *err, uint32_t errlen, const char *a, const char *b, const char *c)
{
    message_t m = start_message(err, errlen);

    say(&m, a);
    say(&m, b);
    say(&m, c);
    return -1;
}

static int fail_line(char *err, uint32_t errlen, uint32_t line, const char *a, const char *b, const char *c)
{
    message_t m = start_message(err, errlen);

    say(&m, "line ");
    say_number(&m, line);
    say(&m, ": ");
    say(&m, a);
    say(&m, b);
    say(&m, c);
    return -1;
}

/* ---- text ---- */

static uint32_t length(const char *t)
{
    uint32_t n = 0;

    while (t[n])
        n++;
    return n;
}

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

static void put(char *to, const char *from, uint32_t n)
{
    while (n--)
        *to++ = *from++;
    *to = 0;
}

static uint8_t fold(uint8_t c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7))
        return c + 32;
    return c;
}

static int before(const char *a, const char *b)
{
    while (*a && fold((uint8_t)*a) == fold((uint8_t)*b))
        a++, b++;
    return fold((uint8_t)*a) < fold((uint8_t)*b);
}

/* UTF-8 to the Latin-1 of the stick's names; to holds as many bytes as from, and one. 0 if it will not go */
static int latin1(char *to, const char *from)
{
    const uint8_t *p = (const uint8_t *)from;

    while (*p) {
        if (*p < 0x80) {
            *to++ = (char)*p++;
        } else if ((*p == 0xc2 || *p == 0xc3) && (p[1] & 0xc0) == 0x80) {
            *to++ = (char)((*p & 3) << 6 | (p[1] & 0x3f));
            p += 2;
        } else {
            return 0;
        }
    }
    *to = 0;
    return 1;
}

/* ---- lines ---- */

typedef struct {
    const char *key, *value;    /* not ended by a 0 */
    uint32_t key_length, value_length;
    uint32_t number;
    int trailing;               /* there were blanks after the value */
} line_t;

typedef struct {
    const char *text;
    uint32_t size, at, number;
} lines_t;

static int blank(char c)
{
    return c == ' ' || c == '\t';
}

/* the next key=value line: 1, or 0 at the end, or -1 */
static int next_line(lines_t *l, line_t *out, char *err, uint32_t errlen)
{
    while (l->at < l->size) {
        const char *p = l->text + l->at;
        uint32_t n = 0, left = l->size - l->at;

        while (n < left && p[n] != '\n')
            n++;
        l->at += n < left ? n + 1 : n;
        l->number++;
        if (n < left && n && p[n - 1] == '\r')  /* as "env import -r" does */
            n--;

        /* Notepad's mark: on a comment or an empty line it does no harm to the boot loader, before a key it would */
        int marked = 0;
        if (l->number == 1 && n >= 3 && (uint8_t)p[0] == 0xef && (uint8_t)p[1] == 0xbb && (uint8_t)p[2] == 0xbf)
            marked = 1, p += 3, n -= 3;

        for (uint32_t i = 0; i < n; i++)
            if (((uint8_t)p[i] < 32 && p[i] != '\t' && p[i] != '\r') || p[i] == 127) {
                fail_line(err, errlen, l->number, "this is not a plain text file", "", "");
                return -1;
            }

        while (n && blank(*p))
            p++, n--;
        if (!n || *p == '#' || (n == 1 && *p == '\r'))
            continue;
        if (marked) {
            fail(err, errlen, "the file starts with a byte order mark: save it as plain UTF-8", "", "");
            return -1;
        }

        uint32_t eq = 0;
        while (eq < n && p[eq] != '=')
            eq++;
        if (eq == n) {
            fail_line(err, errlen, l->number, "expected key=value", "", "");
            return -1;
        }
        if (!eq || blank(p[eq - 1]) || (eq + 1 < n && blank(p[eq + 1]))) {
            fail_line(err, errlen, l->number, "write key=value with no spaces around the =", "", "");
            return -1;
        }
        for (uint32_t i = 0; i < n; i++)
            if (p[i] == '\\') {
                fail_line(err, errlen, l->number, "use / in paths, not \\", "", "");
                return -1;
            }

        out->key = p;
        out->key_length = eq;
        out->value = p + eq + 1;
        out->value_length = n - eq - 1;
        out->trailing = 0;
        while (out->value_length && (blank(out->value[out->value_length - 1]) || out->value[out->value_length - 1] == '\r'))
            out->value_length--, out->trailing = 1;
        out->number = l->number;
        return 1;
    }
    return 0;
}

static int key_is(const line_t *line, const char *key)
{
    uint32_t i = 0;

    while (i < line->key_length && key[i] && line->key[i] == key[i])
        i++;
    return i == line->key_length && !key[i];
}

/* ---- a configuration ---- */

enum { KICKSTART, HARDDRIVE, DF0, DF1, DF2, DF3, FLOPPYDRIVES, VIDEO, SHARED, GRAPHICSCARD, FASTMEM, STEREO, PORT0, PORT1, HARDDRIVE1, FLOPPYCLICK, HARDSOUND, SHAREDBOOT, CPUSPEED, NETWORK, EXTROM, FLOPPYSPEED, SHAREDREADONLY, CD, RTGMEM, CHIPMEM, Z3MEM, KEYS };

static const char *const keys[KEYS] = {
    "kickstart", "harddrive", "df0", "df1", "df2", "df3", "floppydrives", "video", "shared", "graphicscard", "fastmem", "stereo", "port0", "port1", "harddrive1", "floppyclick", "hardsound", "sharedboot", "cpuspeed", "network", "extrom", "floppyspeed", "sharedreadonly", "cd", "rtgmem", "chipmem", "z3mem"
};

void h6_config_defaults(h6_config_t *c)
{
    c->kickstart[0] = c->extrom[0] = c->harddrive[0] = c->harddrive1[0] = c->df0[0] = c->df1[0] = c->df2[0] = c->df3[0] = c->shared[0] = c->cd[0] = 0;
    c->floppydrives = 2;
    c->floppyspeed = 1;
    c->sharedboot = -128;
    c->sharedreadonly = 0;
    c->ntsc = 0;
    c->graphicscard = 1;
    c->chipmem = 2048;
    c->fastmem = 8;
    c->z3mem = 0;
    c->rtgmem = 8;
    c->stereo = 100;
    c->floppyclick = c->hardsound = 0;
    c->port0 = H6_PORT_MOUSE;
    c->port1 = H6_PORT_JOYSTICK;
    c->cpuspeed = H6_CPU_FULL;
    c->network = 1;
}

/* a path we may follow: below baremetal/ or, with a / in front, from the top of the stick; and one that can be turned
 * into the stick's names */
static const char *path_fault(const char *path)
{
    char name[H6_CONFIG_PATH_MAX + 1];

    for (uint32_t i = 0; path[i]; i++) {
        if (path[i] == ':')
            return "must not contain ':': paths start at Bare Metal's folder";
        if ((!i || path[i - 1] == '/') && path[i] == '.' &&
            (!path[i + 1] || path[i + 1] == '/' || (path[i + 1] == '.' && (!path[i + 2] || path[i + 2] == '/'))))
            return "must not contain . or .. parts";
    }
    if (!latin1(name, path))
        return "has characters an Amiga cannot show (not Latin-1 in UTF-8)";
    return 0;
}

static int number(const char *t, uint32_t *out)
{
    uint32_t n = 0;

    if (!*t)
        return 0;
    for (; *t; t++) {
        if (*t < '0' || *t > '9' || n > 100000)
            return 0;
        n = n * 10 + (uint32_t)(*t - '0');
    }
    *out = n;
    return 1;
}

static int set(h6_config_t *c, int key, const char *value, uint32_t line, char *err, uint32_t errlen)
{
    uint32_t n;

    switch (key) {
    case KICKSTART:
    case EXTROM:
    case HARDDRIVE:
    case HARDDRIVE1:
    case DF0:
    case DF1:
    case DF2:
    case DF3:
    case CD:
    case SHARED: {
        char *to = key == KICKSTART ? c->kickstart : key == EXTROM ? c->extrom : key == HARDDRIVE ? c->harddrive : key == HARDDRIVE1 ? c->harddrive1 : key == DF0 ? c->df0 :
                   key == DF1 ? c->df1 : key == DF2 ? c->df2 : key == DF3 ? c->df3 : key == CD ? c->cd : c->shared;
        const char *fault = path_fault(value);
        if (fault)
            return fail_line(err, errlen, line, keys[key], " ", fault);
        put(to, value, length(value));
        if (value[0] == '/') {                  /* one name for each file: what is in our folder is named from there */
            char full[H6_CONFIG_PATH_MAX + 1];
            if (!share_full(value, full, sizeof full) || !share_short(full, to, H6_CONFIG_PATH_MAX + 1))
                return fail_line(err, errlen, line, keys[key], " is too long", "");
            if (!to[0])
                return fail_line(err, errlen, line, keys[key], " cannot be Bare Metal's own folder", "");
        }
        return 0;
    }
    case FLOPPYDRIVES:
        if (!number(value, &n) || n < 1 || n > 4)
            return fail_line(err, errlen, line, "floppydrives must be 1 to 4", "", "");
        c->floppydrives = (uint8_t)n;
        return 0;
    case FLOPPYSPEED:
        if (!number(value, &n) || (n != 1 && n != 2 && n != 4 && n != 8))
            return fail_line(err, errlen, line, "floppyspeed must be 1, 2, 4 or 8", "", "");
        c->floppyspeed = (uint8_t)n;
        return 0;
    case VIDEO:
        if (!equal(value, "pal") && !equal(value, "ntsc"))
            return fail_line(err, errlen, line, "video must be pal or ntsc", "", "");
        c->ntsc = equal(value, "ntsc");
        return 0;
    case CPUSPEED:
        if (!equal(value, "full") && !equal(value, "a1200") && !equal(value, "a500"))
            return fail_line(err, errlen, line, "cpuspeed must be full, a1200 or a500", "", "");
        c->cpuspeed = equal(value, "a1200") ? H6_CPU_A1200 : equal(value, "a500") ? H6_CPU_A500 : H6_CPU_FULL;
        return 0;
    case GRAPHICSCARD:
        if (!equal(value, "on") && !equal(value, "off"))
            return fail_line(err, errlen, line, "graphicscard must be on or off", "", "");
        c->graphicscard = equal(value, "on");
        return 0;
    case SHAREDREADONLY:
        if (!equal(value, "on") && !equal(value, "off"))
            return fail_line(err, errlen, line, "sharedreadonly must be on or off", "", "");
        c->sharedreadonly = equal(value, "on");
        return 0;
    case NETWORK:
        if (!equal(value, "on") && !equal(value, "off"))
            return fail_line(err, errlen, line, "network must be on or off", "", "");
        c->network = equal(value, "on");
        return 0;
    case FLOPPYCLICK:
    case HARDSOUND: {
        uint8_t *to = key == FLOPPYCLICK ? &c->floppyclick : &c->hardsound;
        if (equal(value, "on") || equal(value, "off"))
            *to = equal(value, "on") ? 60 : 0;
        else if (number(value, &n) && n <= 100)
            *to = (uint8_t)n;
        else
            return fail_line(err, errlen, line, key == FLOPPYCLICK ? "floppyclick" : "hardsound",
                             " must be a volume from 0 to 100", "");
        return 0;
    }
    case SHAREDBOOT: {
        int below = value[0] == '-';
        if (equal(value, "no"))
            c->sharedboot = -128;
        else if (number(value + below, &n) && n <= 127)
            c->sharedboot = (int8_t)(below ? -(int)n : (int)n);
        else
            return fail_line(err, errlen, line, "sharedboot must be no, or a priority from -127 to 127", "", "");
        return 0;
    }
    case FASTMEM:
        if (!number(value, &n) || (n != 0 && n != 8))
            return fail_line(err, errlen, line, "fastmem must be 0 or 8 (MB)", "", "");
        c->fastmem = (uint8_t)n;
        return 0;
    case CHIPMEM:
        if (!number(value, &n) || (n != 512 && n != 1024 && n != 2048))
            return fail_line(err, errlen, line, "chipmem must be 512, 1024 or 2048 (KB)", "", "");
        c->chipmem = (uint16_t)n;
        return 0;
    case Z3MEM:
        if (!number(value, &n) || n > 128 || (n & (n - 1)))
            return fail_line(err, errlen, line, "z3mem must be 0, 1, 2, 4, 8, 16, 32, 64 or 128 (MB)", "", "");
        c->z3mem = (uint8_t)n;
        return 0;
    case RTGMEM:
        if (!number(value, &n) || (n != 4 && n != 8 && n != 16))
            return fail_line(err, errlen, line, "rtgmem must be 4, 8 or 16 (MB)", "", "");
        c->rtgmem = (uint8_t)n;
        return 0;
    case STEREO:
        if (!number(value, &n) || n > 100)
            return fail_line(err, errlen, line, "stereo must be a number from 0 to 100", "", "");
        c->stereo = (uint8_t)n;
        return 0;
    default: {
        uint8_t port;
        if (equal(value, "mouse"))
            port = H6_PORT_MOUSE;
        else if (equal(value, "joystick"))
            port = H6_PORT_JOYSTICK;
        else if (equal(value, "none"))
            port = H6_PORT_NONE;
        else
            return fail_line(err, errlen, line, keys[key], " must be mouse, joystick or none", "");
        if (key == PORT0)
            c->port0 = port;
        else
            c->port1 = port;
        return 0;
    }
    }
}

int h6_config_parse(h6_config_t *config, const void *text, uint32_t size, char *err, uint32_t errlen)
{
    lines_t lines = { text, size, 0, 0 };
    line_t line;
    uint32_t seen = 0;
    int r;

    start_message(err, errlen);
    h6_config_defaults(config);
    if (size > H6_CONFIG_FILE_MAX)
        return fail(err, errlen, "the file is too big for a configuration", "", "");

    while ((r = next_line(&lines, &line, err, errlen)) == 1) {
        int key = 0;
        while (key < KEYS && !key_is(&line, keys[key]))
            key++;
        if (key == KEYS) {
            char name[24];
            put(name, line.key, line.key_length < sizeof name - 1 ? line.key_length : sizeof name - 1);
            return fail_line(err, errlen, line.number, "unknown key '", name, "'");
        }
        if (seen & 1u << key)
            return fail_line(err, errlen, line.number, keys[key], " is given twice", "");
        seen |= 1u << key;
        if (key == KICKSTART && line.trailing)  /* the boot loader would take them for part of the name */
            return fail_line(err, errlen, line.number, "remove the space at the end of the kickstart line", "", "");
        if (!line.value_length)                 /* "df0=": none, or the default */
            continue;
        if (line.value_length > H6_CONFIG_PATH_MAX)
            return fail_line(err, errlen, line.number, keys[key], " is too long", "");

        char value[H6_CONFIG_PATH_MAX + 1];
        put(value, line.value, line.value_length);
        if (set(config, key, value, line.number, err, errlen))
            return -1;
    }
    return r;
}

/* ---- what is on the stick ---- */

int h6_config_file(const char *path, share_entry_t *out)
{
    char name[sizeof ROOT + H6_CONFIG_PATH_MAX];

    if (length(path) > H6_CONFIG_PATH_MAX || !share_full(path, name, sizeof name))
        return 0;
    return share_lookup(0, name, out);
}

/* the file a key names: 0 and file, or -1 with why not */
static int want_file(const char *key, const char *path, share_entry_t *file, char *err, uint32_t errlen)
{
    message_t m = start_message(err, errlen);
    char shown[H6_CONFIG_PATH_MAX + 1];
    const char *fault;
    int r = h6_config_file(path, file);

    if (r == 1 && !file->directory)
        return 0;
    fault = r < 0 ? "cannot be read from the stick" : r ? "is a folder, not a file" : "is not on the stick";
    if (!latin1(shown, path))
        shown[0] = 0;
    say(&m, key);
    say(&m, ": ");
    if (path[0] != '/')
        say(&m, ROOT);
    say(&m, shown);
    say(&m, " ");
    say(&m, fault);
    return -1;
}

static int same(const uint8_t *p, const char *text)
{
    while (*text)
        if (*p++ != (uint8_t)*text++)
            return 0;
    return 1;
}

/* 0x1111 (256 KB) or 0x1114 (512 KB), and a jump */
static int looks_like_rom(const uint8_t *head)
{
    return head[0] == 0x11 && (head[1] == 0x11 || head[1] == 0x14) && head[2] == 0x4e && head[3] == 0xf9;
}

int h6_config_kick(const uint8_t *head)
{
    /* AROS's extended ROM has the same start, but its jump goes to the jump itself */
    return looks_like_rom(head) && !(!head[4] && head[5] == 0xf8 && !head[6] && head[7] == 2);
}

int32_t h6_config_kick_at(const share_entry_t *file)
{
    uint8_t head[8];

    if (file->size != 0x40000 && file->size != 0x80000 && file->size != 0x100000)
        return -1;
    /* the usual order is that of their addresses: the Kickstart last */
    for (int32_t at = file->size == 0x100000 ? 0x80000 : 0; at >= 0; at -= 0x80000)
        if (share_read(file, (uint64_t)at, head, sizeof head) == (int32_t)sizeof head && h6_config_kick(head))
            return at;
    return -1;
}

static int check_kickstart(const char *path, char *err, uint32_t errlen)
{
    share_entry_t file;
    uint8_t head[8];

    if (want_file("kickstart", path, &file, err, errlen))
        return -1;
    if (file.size != 0x40000 && file.size != 0x80000 && file.size != 0x100000)
        return fail(err, errlen, "kickstart: the ROM must be 256 KB, 512 KB or 1 MB", "", "");
    if (share_read(&file, 0, head, sizeof head) != (int32_t)sizeof head)
        return fail(err, errlen, "kickstart: the ROM cannot be read from the stick", "", "");
    if (h6_config_kick_at(&file) < 0)
        return looks_like_rom(head) && file.size != 0x100000 ?
               fail(err, errlen, "kickstart: that is an extended ROM, not a Kickstart", "", "") :
               fail(err, errlen, "kickstart: not a plain Kickstart ROM (encrypted or byte swapped?)", "", "");
    return 0;
}

static int check_extrom(const h6_config_t *c, char *err, uint32_t errlen)
{
    share_entry_t file, kick;

    if (want_file("extrom", c->extrom, &file, err, errlen))
        return -1;
    if (file.size != 0x40000 && file.size != 0x80000)
        return fail(err, errlen, "extrom: the ROM must be 256 KB or 512 KB", "", "");
    if (c->kickstart[0] && h6_config_file(c->kickstart, &kick) == 1) {
        if (kick.size == 0x100000)
            return fail(err, errlen, "extrom: the 1 MB Kickstart file has one already", "", "");
        if (kick.cluster == file.cluster)
            return fail(err, errlen, "extrom: the same file as kickstart", "", "");
    }
    return 0;
}

static int check_floppy(const char *key, const char *path, char *err, uint32_t errlen)
{
    share_entry_t file;

    if (want_file(key, path, &file, err, errlen))
        return -1;
    if (file.size != 901120 && file.size != 1802240)
        return fail(err, errlen, key, ": not an .adf disk image (880 KB or 1760 KB)", "");
    return 0;
}

/* what h6_iso_open() (iso_h6.c) asks first: an ISO 9660 descriptor in the 17th sector */
static int check_cd(const char *path, char *err, uint32_t errlen)
{
    static uint8_t head[12];
    share_entry_t file;
    int raw;

    if (want_file("cd", path, &file, err, errlen))
        return -1;
    if (share_read(&file, 0, head, sizeof head) != (int32_t)sizeof head)
        return fail(err, errlen, "cd: not a CD image (.iso)", "", "");
    raw = !head[0] && head[11] == 0;            /* the start of each sector of a .bin */
    for (int i = 1; i < 11; i++)
        raw &= head[i] == 0xff;
    if (raw)
        return fail(err, errlen, "cd: that is a raw (.bin) image: convert it to .iso", "", "");
    if (share_read(&file, 16 * 2048, head, 6) != 6 || !same(head + 1, "CD001"))
        return fail(err, errlen, "cd: not a CD image (.iso)", "", "");
    return 0;
}

/* is there a NAME.avhd beside this NAME.vhd (checkpoint_h6.c) */
static int has_checkpoint(const char *path)
{
    char side[H6_CONFIG_PATH_MAX + 2];
    share_entry_t file;
    uint32_t n = length(path);

    if (n < 4 || n > H6_CONFIG_PATH_MAX || path[n - 4] != '.' || (path[n - 3] | 32) != 'v' || (path[n - 2] | 32) != 'h' ||
        (path[n - 1] | 32) != 'd')
        return 0;
    put(side, path, n - 3);
    put(side + n - 3, "avhd", 4);
    return h6_config_file(side, &file) == 1 && !file.directory;
}

/* the same demands as h6_stick_open_entry() makes (stick_h6.c); key: which drive's line */
static int check_drive(const char *key, const char *path, char *err, uint32_t errlen)
{
    static uint8_t block[64 * SECTOR];
    share_entry_t file;

    /* a folder is a drive too: the Amiga gets it as files (dosdir_h6.c) */
    if (h6_config_file(path, &file) == 1 && file.directory)
        return 0;
    if (want_file(key, path, &file, err, errlen))
        return -1;
    if (file.size < 2 * SECTOR || file.size >= 0xffffffffu || file.size % SECTOR)
        return fail(err, errlen, key, ": the image must be whole 512 byte sectors, below 4 GB", "");
    if (file.valid != file.size)
        return fail(err, errlen, key, ": the image was never written to its end: copy it again", "");

    uint32_t sectors = (uint32_t)(file.size / SECTOR);
    if (share_read(&file, file.size - SECTOR, block, SECTOR) != SECTOR)
        goto unreadable;
    if (same(block, "conectix")) {
        if (block[60] || block[61] || block[62] || block[63] != 2)
            goto sparse;
        sectors--;
    }
    /* a drive with a checkpoint was one the machine took, and what it holds now is in both files */
    if (sectors != (uint32_t)(file.size / SECTOR) && has_checkpoint(path))
        return 0;
    for (uint32_t s = 0; s < 16 && s < sectors; s++) {
        if (share_read(&file, (uint64_t)s * SECTOR, block, SECTOR) != SECTOR)
            goto unreadable;
        if (!s && same(block, "conectix"))
            goto sparse;
        if (same(block, "RDSK"))
            return 0;
    }
    /* without a rigid disk block: one formatted partition, which stick_h6.c puts one in front of */
    if (share_read(&file, 0, block, SECTOR) != SECTOR)
        goto unreadable;
    if (h6_bare_dos(block)) {
        for (int i = 0; sectors == (uint32_t)(file.size / SECTOR) && i < H6_BARE_SIZES; i++) {
            uint32_t size = h6_bare_size(sectors, i);
            if (!size)
                continue;
            if (share_read(&file, (uint64_t)h6_bare_root(size) * SECTOR, block, SECTOR) != SECTOR)
                goto unreadable;
            if (h6_bare_is_root(block))
                return 0;
        }
        return fail(err, errlen, key, ": no partition table, and its file system is not laid out as usual", "");
    }
    /* or a blank one, still to be partitioned */
    if (sectors < H6_STICK_BLANK_LEAST)
        goto other;
    uint32_t most = sectors < H6_STICK_BLANK_SECTORS ? sectors : H6_STICK_BLANK_SECTORS;
    for (uint32_t s = 0; s < most; s += 64) {
        uint32_t n = (most - s < 64 ? most - s : 64) * SECTOR;
        if (share_read(&file, (uint64_t)s * SECTOR, block, n) != (int32_t)n)
            goto unreadable;
        for (uint32_t i = 0; i < n; i++)
            if (block[i])
                goto other;
    }
    return 0;
other:
    return fail(err, errlen, key, ": neither an Amiga drive (no rigid disk block) nor blank", "");
unreadable:
    return fail(err, errlen, key, ": the image cannot be read from the stick", "");
sparse:
    return fail(err, errlen, key, ": a growing VHD: convert it to a fixed one", "");
}
int h6_config_validate(const h6_config_t *c, int to_run, char *err, uint32_t errlen)
{
    start_message(err, errlen);
    /* a configuration is worth keeping half set up: only starting it demands a working kickstart= line */
    if (c->kickstart[0]) {
        if (check_kickstart(c->kickstart, err, errlen))
            return -1;
    } else if (to_run)
        return fail(err, errlen, "no kickstart= line: a Kickstart ROM is required", "", "");
    if (c->extrom[0] && check_extrom(c, err, errlen))
        return -1;
    if (c->harddrive[0] && check_drive("harddrive", c->harddrive, err, errlen))
        return -1;
    if (c->harddrive1[0] && check_drive("harddrive1", c->harddrive1, err, errlen))
        return -1;
    if (c->harddrive1[0] && !c->harddrive[0])
        return fail(err, errlen, "harddrive1: Device 1 needs a Device 0 as well", "", "");
    if (c->harddrive[0] && c->harddrive1[0]) {
        share_entry_t first, second;
        if (h6_config_file(c->harddrive, &first) == 1 && h6_config_file(c->harddrive1, &second) == 1 &&
            first.cluster == second.cluster)
            return fail(err, errlen, "harddrive1: the same file as harddrive", "", "");
    }
    if (c->df0[0] && check_floppy("df0", c->df0, err, errlen))
        return -1;
    if (c->df1[0] && check_floppy("df1", c->df1, err, errlen))
        return -1;
    if (c->floppydrives > 2 && c->df2[0] && check_floppy("df2", c->df2, err, errlen))
        return -1;
    if (c->floppydrives > 3 && c->df3[0] && check_floppy("df3", c->df3, err, errlen))
        return -1;
    if (c->shared[0]) {
        share_entry_t folder;
        int r = h6_config_file(c->shared, &folder);
        if (r != 1 || !folder.directory)
            return fail(err, errlen, "shared: ", r == 1 ? "that is a file, not a folder" : "that folder is not on the stick",
                        "");
    }
    if (c->cd[0] && check_cd(c->cd, err, errlen))
        return -1;
    return 0;
}

/* ---- the files of configurations ---- */

/* "name.cfg" in any case: the length of name, or 0 */
static uint32_t stem(const char *file)
{
    uint32_t n = length(file);

    if (n <= 4 || file[n - 4] != '.' || fold((uint8_t)file[n - 3]) != 'c' || fold((uint8_t)file[n - 2]) != 'f' ||
        fold((uint8_t)file[n - 1]) != 'g')
        return 0;
    return n - 4;
}

int h6_config_list(char names[][H6_CONFIG_NAME_MAX + 1], int max, char *err, uint32_t errlen)
{
    share_entry_t folder, e;
    share_dir_t at;
    int count = 0, r;

    start_message(err, errlen);
    r = share_lookup(0, FOLDER, &folder);
    if (!r || (r == 1 && !folder.directory))
        return 0;
    if (r < 0 || share_dir_open(&folder, &at))
        return fail(err, errlen, FOLDER, " cannot be read from the stick", "");

    while ((r = share_dir_next(&at, &e)) == 1) {
        uint32_t n = stem(e.name);
        /* "._name" is what a Mac leaves behind */
        if (e.directory || e.hidden || e.name[0] == '.' || !n || n > H6_CONFIG_NAME_MAX)
            continue;
        e.name[n] = 0;

        int i = count;
        while (i && before(e.name, names[i - 1]))
            i--;
        if (i >= max)
            continue;
        if (count < max)
            count++;
        for (int k = count - 1; k > i; k--)
            put(names[k], names[k - 1], length(names[k - 1]));
        put(names[i], e.name, n);
    }
    if (r < 0)
        return fail(err, errlen, FOLDER, " cannot be read from the stick", "");
    return count;
}

/* a whole small file of baremetal/configs: 1 and its size, 0 not there, -1 */
static int read_text(const char *name, char *to, uint32_t *size, char *err, uint32_t errlen)
{
    share_entry_t folder, file;
    int r = share_lookup(0, FOLDER, &folder);

    if (r == 1)
        r = folder.directory ? share_lookup(&folder, name, &file) : 0;
    if (!r || (r == 1 && file.directory))
        return 0;
    if (r < 0)
        return fail(err, errlen, name, " cannot be read from the stick", "");
    if (file.size > H6_CONFIG_FILE_MAX)
        return fail(err, errlen, name, " is too big for a configuration", "");
    if (share_read(&file, 0, to, (uint32_t)file.size) != (int32_t)file.size)
        return fail(err, errlen, name, " cannot be read from the stick", "");
    *size = (uint32_t)file.size;
    return 1;
}

static char text_buffer[H6_CONFIG_FILE_MAX];

int h6_config_load(const char *name, h6_config_t *config, char *err, uint32_t errlen)
{
    char file[H6_CONFIG_NAME_MAX + 5];
    uint32_t n = length(name), size;

    start_message(err, errlen);
    h6_config_defaults(config);
    for (uint32_t i = 0; i < n; i++)
        if (name[i] == '/')
            n = 0;
    if (!n || n > H6_CONFIG_NAME_MAX)
        return fail(err, errlen, "that is not the name of a configuration", "", "");
    put(file, name, n);
    put(file + n, ".cfg", 4);

    int r = read_text(file, text_buffer, &size, err, errlen);
    if (!r)
        return fail(err, errlen, "there is no configuration '", name, "'");
    if (r < 0)
        return -1;
    return h6_config_parse(config, text_buffer, size, err, errlen);
}

int h6_config_default(char name[H6_CONFIG_NAME_MAX + 1], char *err, uint32_t errlen)
{
    uint32_t size;
    char why[H6_CONFIG_ERR_MAX];
    line_t line;
    int r, found = 0;

    name[0] = 0;
    start_message(err, errlen);
    r = read_text("default.txt", text_buffer, &size, err, errlen);
    if (r <= 0)
        return r;

    lines_t lines = { text_buffer, size, 0, 0 };
    while ((r = next_line(&lines, &line, why, sizeof why)) == 1) {
        char value[2 * H6_CONFIG_NAME_MAX + 1], latin[sizeof value];

        if (!key_is(&line, "config") || found || line.trailing || !line.value_length ||
            line.value_length >= sizeof value)
            break;
        put(value, line.value, line.value_length);
        if (!latin1(latin, value) || length(latin) > H6_CONFIG_NAME_MAX || stem(latin))
            break;
        put(name, latin, length(latin));
        found = 1;
    }
    if (r < 0)
        return fail(err, errlen, "default.txt: ", why, "");
    if (r || !found) {
        name[0] = 0;
        return fail(err, errlen, "default.txt must be one line, config=NAME (without .cfg)", "", "");
    }
    return 1;
}
