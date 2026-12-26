/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The popup on the side button (or F12): a dialog over the dimmed picture, with a page of floppy images from
 * baremetal/floppies on the USB stick and a page for the machine. It is made to look like no Amiga window, so that
 * nobody takes it for the Amiga's. It has its own pointer for the mouse, and works from the keyboard too: up and down
 * choose a disk, a letter or digit jumps to a name, left and right pick the drive, Return inserts, Shift+Return also
 * restarts the Amiga, Tab turns the page, Esc closes. Inserting leaves the popup up; restarting closes it. Disks are
 * write protected. The Amiga runs on while the popup is up, but its picture stands still and it gets no keys or mouse.
 *
 * Keys and mouse arrive while the USB driver looks at what has come in, so they only note what happened; drawing and
 * reading the stick come afterwards, from the machine's loop.
 */

#include <stdint.h>
#include <stddef.h>

#include "aga/chipset.h"
#include "floppy_h6.h"
#include "chip_h6.h"
#include "gui_font.h"
#include "share_h6.h"
#include "usb_h6.h"
#include "support.h"

#define FOLDER      "baremetal/floppies"
#define DRIVES      2
#define DISKS_MOST  256
#define SHOWN       16                  /* rows of the list at once */
#define NAME_MOST   64

/* the dialog, in pixels of the picture */
#define BOX_W       760
#define BOX_H       620
#define BOX_X       ((TV_W - BOX_W) / 2)
#define BOX_Y       ((TV_H - BOX_H) / 2)
#define TITLE_H     40
#define ROW_H       22
#define LIST_X      (BOX_X + 24)
#define LIST_Y      (BOX_Y + 164)
#define LIST_W      (BOX_W - 48 - 36)   /* the scroll bar beside it */
#define LIST_H      (SHOWN * ROW_H + 8)

/* 0x00RRGGBB */
#define PANEL       0x002b2f36
#define LIGHT       0x005a616d
#define DARK        0x00121418
#define TITLE       0x00181a1f
#define FIELD       0x001c1f24
#define FACE        0x003b414b
#define ACCENT      0x00137c86
#define INK         0x00e8eaed
#define FAINT       0x009aa0aa

#define TV_W        1280
#define TV_H        720
#define KEY_RETURN  0x28
#define KEY_ESCAPE  0x29
#define KEY_TAB     0x2b
#define KEY_F12     0x45
#define KEY_HOME    0x4a                /* the side button */
#define KEY_RIGHT   0x4f
#define KEY_LEFT    0x50
#define KEY_DOWN    0x51
#define KEY_UP      0x52
#define KEY_ENTER   0x58

extern void *calloc(size_t n, size_t size);
extern void free(void *p);

static share_entry_t disks[DISKS_MOST];
static int count;
static int up, page;
static int chosen, top;                 /* the disk marked, and the first one shown */
static int drive;                       /* the one the list is filling */
static char in[DRIVES][NAME_MOST + 1];  /* the name of what each holds, "" for nothing */
static volatile int want_open, want_close, want_insert, want_eject, want_draw, want_restart, moved, clicked;
static uint8_t last[8];
static int swallow;                     /* keys still down from the popup are not for the Amiga */
static int swallow_mouse;               /* nor a mouse button */
static int px = TV_W / 2, py = TV_H / 2, held;
static int fresh;                       /* just opened: the picture behind is still to be dimmed */

/* what can be clicked, as the popup was last drawn */
enum { PICK, DRIVE, EJECT, PAGE, UP, DOWN, INSERT, RESTART_WITH, RESTART, CLOSE };
static struct spot { int16_t x, y, w, h, what, which; } spots[48];
static int spot_count;

static int raw_read(uint32_t lba, uint32_t n, void *data)
{
    return usb_h6_disk(lba, n, data, 0);
}

static int has(const uint8_t *report, uint8_t usage)
{
    for (int i = 2; i < 8; i++)
        if (report[i] == usage)
            return 1;
    return 0;
}

/* keep the marked disk among the rows shown */
static void follow(void)
{
    if (top > chosen)
        top = chosen;
    if (top < chosen - SHOWN + 1)
        top = chosen - SHOWN + 1;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* the next disk after the marked one whose name starts so */
static void jump(int letter)
{
    for (int i = 1; i <= count; i++) {
        int n = (chosen + i) % count;
        if (lower((uint8_t)disks[n].name[0]) == letter) {
            chosen = n;
            follow();
            want_draw = 1;
            return;
        }
    }
}

static void press(uint8_t k, int shift)
{
    if (k == KEY_ESCAPE) {
        want_close = 1;
    } else if (k == KEY_TAB) {
        page ^= 1;
        want_draw = 1;
    } else if (k == KEY_RETURN || k == KEY_ENTER) {
        if (page) {
            want_close = want_restart = 1;
        } else {
            want_insert = 1;
            want_restart = shift;
        }
    } else if (page) {
        return;
    } else if (k == KEY_LEFT || k == KEY_RIGHT) {
        drive ^= 1;
        want_draw = 1;
    } else if (count && (k == KEY_UP || k == KEY_DOWN)) {
        chosen = (chosen + (k == KEY_UP ? count - 1 : 1)) % count;
        follow();
        want_draw = 1;
    } else if (count && k >= 0x04 && k <= 0x1d) {
        jump('a' + k - 0x04);
    } else if (count && k >= 0x1e && k <= 0x27) {
        jump(k == 0x27 ? '0' : '1' + k - 0x1e);
    }
}

int h6_menu_keyboard(const uint8_t report[8])
{
    int any = report[0] != 0;
    for (int i = 2; i < 8; i++) {
        uint8_t k = report[i];
        any |= k != 0;
        if (k < 4 || has(last, k))
            continue;
        if (k == KEY_HOME || k == KEY_F12) {
            if (up)
                want_close = 1;
            else
                want_open = 1;
        } else if (up) {
            press(k, (report[0] & 0x22) != 0);
        }
    }
    for (int i = 0; i < 8; i++)
        last[i] = report[i];

    if (up || want_open)
        swallow = 1;
    else if (!any)
        swallow = 0;
    return swallow;
}

int h6_menu_mouse(int buttons, int dx, int dy)
{
    int was = held;
    held = buttons & 1;
    if (!up) {
        /* a button still down from closing the popup is not the Amiga's */
        static int closing;
        if (swallow_mouse)
            closing = 1, swallow_mouse = 0;
        if (closing && !buttons)
            closing = 0;
        return closing;
    }
    px += dx;
    py += dy;
    px = px < 0 ? 0 : px >= TV_W ? TV_W - 1 : px;
    py = py < 0 ? 0 : py >= TV_H ? TV_H - 1 : py;
    if (dx || dy)
        moved = 1;
    if (held && !was)
        clicked = 1;
    return 1;
}

static int is_adf(const char *name)
{
    int n = 0;
    while (name[n])
        n++;
    return n > 4 && name[n - 4] == '.' && lower(name[n - 3]) == 'a' && lower(name[n - 2]) == 'd' &&
           lower(name[n - 1]) == 'f';
}

static int before(const char *a, const char *b)
{
    while (*a && lower(*a) == lower(*b))
        a++, b++;
    return lower((uint8_t)*a) < lower((uint8_t)*b);
}

/* the folder's disks, by name */
static void scan(void)
{
    share_entry_t root, folder, entry;
    share_dir_t at;

    count = 0;
    if (!usb_h6_disk_sectors() || share_open(raw_read))
        return;
    share_root(&root);
    if (share_lookup(&root, FOLDER, &folder) != 1 || share_dir_open(&folder, &at))
        return;
    while (count < DISKS_MOST && share_dir_next(&at, &entry) == 1) {
        if (entry.directory || entry.hidden || !is_adf(entry.name))
            continue;
        int i = count++;
        while (i && before(entry.name, disks[i - 1].name)) {
            disks[i] = disks[i - 1];
            i--;
        }
        disks[i] = entry;
    }
}

/* read an image and put it in DF0, with the change of disk the Amiga can see */
static void note(int at, const char *name)
{
    int i = 0;
    for (; name[i] && i < NAME_MOST; i++)
        in[at][i] = name[i];
    in[at][i] = 0;
}

static int insert(int into, const share_entry_t *file)
{
    if (file->size != 901120 && file->size != 1802240) {
        kprintf("[H6] not a disk image: wrong size\n");
        return -1;
    }
    uint32_t size = (uint32_t)file->size;
    uint8_t *image = calloc(1, size);
    int ok = image && share_read(file, 0, image, size) == (int32_t)size;
    if (ok) {
        h6_disk_change(into, image, size);
        note(into, file->name);
    } else
        kprintf("[H6] could not read the disk image\n");
    free(image);
    return ok ? 0 : -1;
}

void h6_floppy_boot(void)
{
    share_entry_t root, file;

    if (!usb_h6_disk_sectors() || share_open(raw_read))
        return;
    share_root(&root);
    if (share_lookup(&root, "baremetal/df0.adf", &file) == 1 && !file.directory)
        insert(0, &file);
    if (share_lookup(&root, "baremetal/df1.adf", &file) == 1 && !file.directory)
        insert(1, &file);
}

/* the CPU runs big-endian; the display reads little-endian */
static inline uint32_t le(uint32_t x)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap32(x);
#else
    return x;
#endif
}

static void fill(volatile uint32_t *tv, int x, int y, int w, int h, uint32_t colour)
{
    uint32_t c = le(colour);
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++)
            tv[j * TV_W + i] = c;
}

/* a raised edge, or a sunk one */
static void bevel(volatile uint32_t *tv, int x, int y, int w, int h, int sunk)
{
    uint32_t top_left = sunk ? DARK : LIGHT, bottom_right = sunk ? LIGHT : DARK;
    fill(tv, x, y, w, 2, top_left);
    fill(tv, x, y, 2, h, top_left);
    fill(tv, x, y + h - 2, w, 2, bottom_right);
    fill(tv, x + w - 2, y, 2, h, bottom_right);
}

static void box(volatile uint32_t *tv, int x, int y, int w, int h, uint32_t colour, int sunk)
{
    fill(tv, x, y, w, h, colour);
    bevel(tv, x, y, w, h, sunk);
}

/* the picture behind, at a third of its light */
static void dim(volatile uint32_t *tv)
{
    for (int i = 0; i < TV_W * TV_H; i++) {
        uint32_t c = le(tv[i]);
        tv[i] = le(((c >> 2) & 0x003f3f3f) + ((c >> 4) & 0x000f0f0f));
    }
}

static const struct gui_glyph *glyph(const struct gui_glyph *face, char c)
{
    return &face[(uint8_t)c < 32 || (uint8_t)c > 126 ? '?' - 32 : c - 32];
}

static int width(const char *t, int bold)
{
    int w = 0;
    for (; *t; t++)
        w += glyph(bold ? gui_bold_glyphs : gui_regular_glyphs, *t)->wide;
    return w;
}

/* smooth text on a ground of one colour, cut off with dots where it would pass `wide` pixels */
static void text(volatile uint32_t *tv, int x, int y, int wide, const char *t, int bold, uint32_t ink,
                 uint32_t paper)
{
    const struct gui_glyph *face = bold ? gui_bold_glyphs : gui_regular_glyphs;
    const uint8_t *map = bold ? gui_bold_ink : gui_regular_ink;
    int cut = width(t, bold) > wide;
    int room = cut ? wide - width("...", bold) : wide;
    int at = 0;

    while (*t) {
        const struct gui_glyph *g = glyph(face, *t);
        if (at + g->wide > room) {
            if (!cut)
                return;
            t = "...";
            room = wide;
            cut = 0;
            continue;
        }
        t++;
        for (int j = 0; j < GUI_HIGH; j++) {
            for (int i = 0; i < g->wide; i++) {
                int n = g->at + j * g->wide + i;
                uint32_t a = n & 1 ? map[n / 2] & 15 : map[n / 2] >> 4;
                if (!a)
                    continue;
                uint32_t mixed = 0;
                for (int shift = 0; shift < 24; shift += 8)
                    mixed |= ((((ink >> shift) & 255) * a + ((paper >> shift) & 255) * (15 - a)) / 15) << shift;
                tv[(y + j) * TV_W + x + at + i] = le(mixed);
            }
        }
        at += g->wide;
    }
}

static void spot(int x, int y, int w, int h, int what, int which)
{
    if (spot_count < (int)(sizeof spots / sizeof spots[0]))
        spots[spot_count++] = (struct spot){ (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h, (int16_t)what,
                                             (int16_t)which };
}

/* a thing to click, its label in the middle; strong: the one Return would take */
static void button(volatile uint32_t *tv, int x, int y, int w, const char *label, int strong, int what, int which)
{
    uint32_t face = strong ? ACCENT : FACE;
    box(tv, x, y, w, 30, face, 0);
    text(tv, x + (w - width(label, 1)) / 2, y + (30 - GUI_HIGH) / 2, w - 8, label, 1, INK, face);
    spot(x, y, w, 30, what, which);
}

static void tab(volatile uint32_t *tv, int x, const char *label, int which)
{
    uint32_t face = page == which ? PANEL : TITLE;
    fill(tv, x, BOX_Y + TITLE_H + 8, 120, 30, face);
    if (page == which)
        fill(tv, x, BOX_Y + TITLE_H + 8, 120, 3, ACCENT);
    text(tv, x + (120 - width(label, 1)) / 2, BOX_Y + TITLE_H + 13, 110, label, 1,
         page == which ? INK : FAINT, face);
    spot(x, BOX_Y + TITLE_H + 8, 120, 30, PAGE, which);
}

static void draw(volatile uint32_t *tv)
{
    spot_count = 0;
    if (fresh) {
        fresh = 0;
        dim(tv);
        fill(tv, BOX_X + 10, BOX_Y + 10, BOX_W, BOX_H, 0);     /* its shadow */
    }
    box(tv, BOX_X, BOX_Y, BOX_W, BOX_H, PANEL, 0);
    fill(tv, BOX_X + 2, BOX_Y + 2, BOX_W - 4, TITLE_H - 2, TITLE);
    fill(tv, BOX_X + 2, BOX_Y + TITLE_H, BOX_W - 4, 2, ACCENT);
    text(tv, BOX_X + 18, BOX_Y + 11, 300, "BareMetal1200", 1, INK, TITLE);
    text(tv, BOX_X + 18 + width("BareMetal1200", 1) + 14, BOX_Y + 11, 360, "the machine's menu, not AmigaOS", 0,
         FAINT, TITLE);
    button(tv, BOX_X + BOX_W - 42, BOX_Y + 6, 32, "X", 0, CLOSE, 0);

    fill(tv, BOX_X + 2, BOX_Y + TITLE_H + 8, BOX_W - 4, 30, TITLE);
    tab(tv, BOX_X + 24, "Disks", 0);
    tab(tv, BOX_X + 148, "Machine", 1);

    int foot = BOX_Y + BOX_H - 34;
    if (page == 1) {
        button(tv, BOX_X + 24, BOX_Y + 100, 200, "Restart the Amiga", 1, RESTART, 0);
        text(tv, BOX_X + 24, BOX_Y + 144, BOX_W - 48, "Also: Ctrl and both Amiga keys", 0, FAINT, PANEL);
        text(tv, BOX_X + 24, foot, BOX_W - 48, "Tab turns the page, Esc closes", 0, FAINT, PANEL);
        return;
    }

    for (int d = 0; d < DRIVES; d++) {
        int y = BOX_Y + 90 + d * 34;
        uint32_t face = d == drive ? ACCENT : FACE;
        box(tv, BOX_X + 24, y, 56, 30, face, d == drive);
        text(tv, BOX_X + 36, y + 5, 40, d ? "DF1" : "DF0", 1, INK, face);
        box(tv, BOX_X + 86, y, BOX_W - 86 - 110, 30, FIELD, 1);
        text(tv, BOX_X + 96, y + 5, BOX_W - 86 - 130, in[d][0] ? in[d] : "(no disk)", 0, in[d][0] ? INK : FAINT,
             FIELD);
        spot(BOX_X + 24, y, BOX_W - 24 - 110, 30, DRIVE, d);
        if (in[d][0])
            button(tv, BOX_X + BOX_W - 104, y, 80, "Eject", 0, EJECT, d);
    }

    box(tv, LIST_X, LIST_Y, LIST_W, LIST_H, FIELD, 1);
    for (int i = 0; i < SHOWN && top + i < count; i++) {
        int y = LIST_Y + 4 + i * ROW_H;
        uint32_t face = top + i == chosen ? ACCENT : FIELD;
        fill(tv, LIST_X + 4, y, LIST_W - 8, ROW_H, face);
        text(tv, LIST_X + 12, y, LIST_W - 24, disks[top + i].name, 0, INK, face);
        spot(LIST_X + 4, y, LIST_W - 8, ROW_H, PICK, top + i);
    }
    if (!count)
        text(tv, LIST_X + 12, LIST_Y + 4, LIST_W - 24, "No .adf files in " FOLDER " on the stick", 0, FAINT, FIELD);

    if (count > SHOWN) {
        int x = LIST_X + LIST_W + 6, track = LIST_H - 68;
        int knob = track * SHOWN / count;
        knob = knob < 16 ? 16 : knob;
        button(tv, x, LIST_Y, 30, "^", 0, UP, 0);
        button(tv, x, LIST_Y + LIST_H - 30, 30, "v", 0, DOWN, 0);
        box(tv, x, LIST_Y + 34, 30, track, FIELD, 1);
        box(tv, x + 4, LIST_Y + 34 + (track - knob) * top / (count - SHOWN), 22, knob, FACE, 0);
    }

    int y = LIST_Y + LIST_H + 14;
    button(tv, BOX_X + 24, y, 120, "Insert", 1, INSERT, 0);
    button(tv, BOX_X + 156, y, 210, "Insert and restart", 0, RESTART_WITH, 0);
    button(tv, BOX_X + BOX_W - 144, y, 120, "Close", 0, CLOSE, 0);
    text(tv, BOX_X + 24, foot, BOX_W - 48,
         "Return inserts, Shift+Return restarts too, Left and Right pick the drive, Esc closes", 0, FAINT, PANEL);
}

/* the pointer, and what was under it */
#define ARROW_W 12
#define ARROW_H 19
static const char arrow[ARROW_H][ARROW_W + 1] = {
    "X", "XX", "X.X", "X..X", "X...X", "X....X", "X.....X", "X......X", "X.......X", "X........X", "X.....XXXXX",
    "X..X..X", "X.X X..X", "XX  X..X", "X    X..X", "     X..X", "      X..X", "      X..X", "       XX"
};
static uint32_t under[ARROW_H][ARROW_W];
static int at_x, at_y, drawn;

static void pointer_hide(volatile uint32_t *tv)
{
    if (!drawn)
        return;
    drawn = 0;
    for (int y = 0; y < ARROW_H && at_y + y < TV_H; y++)
        for (int x = 0; x < ARROW_W && at_x + x < TV_W; x++)
            tv[(at_y + y) * TV_W + at_x + x] = under[y][x];
}

static void pointer_show(volatile uint32_t *tv)
{
    at_x = px;
    at_y = py;
    drawn = 1;
    for (int y = 0; y < ARROW_H && at_y + y < TV_H; y++) {
        int length = 0;
        while (arrow[y][length])
            length++;
        for (int x = 0; x < ARROW_W && at_x + x < TV_W; x++) {
            volatile uint32_t *p = &tv[(at_y + y) * TV_W + at_x + x];
            under[y][x] = *p;
            if (x < length && arrow[y][x] != ' ')
                *p = arrow[y][x] == 'X' ? 0 : 0xffffffff;       /* black and white, either byte order */
        }
    }
}

static void click(void)
{
    for (int i = spot_count - 1; i >= 0; i--) {
        const struct spot *s = &spots[i];
        if (px < s->x || px >= s->x + s->w || py < s->y || py >= s->y + s->h)
            continue;
        want_draw = 1;
        switch (s->what) {
        case PICK:                      /* a second click on the marked disk puts it in */
            if (chosen == s->which)
                want_insert = 1, want_restart = 0;
            chosen = s->which;
            break;
        case DRIVE:
            drive = s->which;
            break;
        case EJECT:
            drive = s->which;
            want_eject = 1;
            break;
        case PAGE:
            page = s->which;
            break;
        case UP:
        case DOWN:
            top += s->what == UP ? -(SHOWN - 1) : SHOWN - 1;
            top = top > count - SHOWN ? count - SHOWN : top;
            top = top < 0 ? 0 : top;
            chosen = s->what == UP ? top : top + SHOWN - 1;
            break;
        case INSERT:
        case RESTART_WITH:
            want_insert = 1;
            want_restart = s->what == RESTART_WITH;
            break;
        case RESTART:
            want_close = want_restart = 1;
            break;
        case CLOSE:
            want_close = 1;
            break;
        }
        return;
    }
}

void h6_menu_close(void)
{
    if (up)
        want_close = 1, want_restart = 0;
}

int h6_menu_poll(volatile uint32_t *tv)
{
    if (want_open) {
        want_open = 0;
        if (tv) {
            scan();
            if (chosen >= count)
                chosen = 0;
            top = 0;
            follow();
            page = 0;
            drawn = 0;
            fresh = 1;
            want_insert = want_eject = want_restart = want_close = clicked = 0;
            up = 1;
            want_draw = 1;
        }
    }
    if (!up)
        return 0;
    if (clicked) {
        clicked = 0;
        click();
    }
    if (want_eject) {
        want_eject = 0;
        h6_disk_change(drive, 0, 0);
        note(drive, "");
        want_draw = 1;
    }
    if (want_insert) {
        want_insert = 0;
        if (count && !insert(drive, &disks[chosen])) {
            want_draw = 1;
            if (want_restart)
                want_close = 1;
        } else
            want_restart = 0;           /* never restart with the old disk still in */
    }
    if (want_close) {
        want_close = 0;
        up = 0;
        drawn = 0;
        swallow_mouse = held;
        if (want_restart)
            h6_reset_request();
        want_restart = 0;
        /* with every key already up, the next one is the Amiga's */
        int any = last[0];
        for (int i = 2; i < 8; i++)
            any |= last[i];
        if (!any)
            swallow = 0;
        return 0;
    }
    if (want_draw) {
        want_draw = 0;
        pointer_hide(tv);
        draw(tv);
        pointer_show(tv);
        moved = 0;
    } else if (moved) {
        moved = 0;
        pointer_hide(tv);
        pointer_show(tv);
    }
    return 1;
}
