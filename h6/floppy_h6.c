/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The popup on the side button (or F12): a dialog over the dimmed picture, with the configurations on the USB stick
 * and a page for the machine. It is made to look like no Amiga window, so that nobody takes it for the Amiga's. It has
 * its own pointer for the mouse, and works from the keyboard too. The floppy drives are settings of a configuration:
 * saving those of the running one changes the disks at once. What the Amiga writes is saved in the .adf file, unless it
 * is read-only (adf_h6.c). The Amiga runs on while the
 * popup is up, but its picture stands still and it gets no keys or mouse.
 *
 * The Machine page also has what belongs to the machine, not to a configuration: its name on the network
 * (baremetal/network.txt) and the Wi-Fi network and passphrase (baremetal/wifi.txt, secret_h6.c).
 *
 * Keys and mouse arrive while the USB driver looks at what has come in, so they only note what happened; drawing and
 * reading the stick come afterwards, from the machine's loop.
 */

#include <stdint.h>
#include <stddef.h>

#include "aga/chipset.h"
#include "clock_h6.h"
#include "floppy_h6.h"
#include "log_h6.h"
#include "audio_h6.h"
#include "chip_h6.h"
#include "gui_font.h"
#include "share_h6.h"
#include "checkpoint_h6.h"
#include "setup_h6.h"
#include "write_h6.h"
#include "store_h6.h"
#include "dosdir_h6.h"
#include "config_write_h6.h"
#include "usb_h6.h"
#include "wifi_h6.h"
#include "ecm_h6.h"
#include "access_h6.h"
#include "netfile_h6.h"
#include "secret_h6.h"
#include "net.h"
#include "net_host.h"
#include "support.h"

#define FOLDER      "baremetal/floppies"
#define AMIGA       "/Amiga/"           /* the user's own files at the top of the stick, for Linux and us alike */
#define DRIVES      4
#define DISKS_MOST  256
#define CONFIGS     16                  /* configurations listed */
#define SIDE_W      200                 /* the actions on the right of the list */
#define TABLE_ROWS  9                   /* configurations seen at once */
#define DLG_W       880                 /* the Settings window */
#define DLG_H       520
#define DLG_X       ((TV_W - DLG_W) / 2)
#define DLG_Y       (BOX_Y + 56)
#define CHOICES     400                 /* files offered for one setting */
#define TYPED_MOST  32                  /* characters of a name typed here */
#define HOST_MOST   31                  /* of the name on the network */
#define PAGES       3
#define NAME_MOST   64

/* the dialog, in pixels of the picture */
#define BOX_W       1100
#define BOX_H       620
#define BOX_X       ((TV_W - BOX_W) / 2)
#define BOX_Y       ((TV_H - BOX_H) / 2)
#define TITLE_H     40
#define FOOT_W      (BOX_W - 48 - SIDE_W - 16)  /* the bottom line, beside Return to trapdoor */
#define ROW_H       22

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
static char configs[CONFIGS][H6_CONFIG_NAME_MAX + 1];
static int config_count, config_chosen;
static char note_line[H6_CONFIG_ERR_MAX];
static volatile int want_hf_name;
static volatile int want_hf_scan;
static void hf_enter(int to);           /* to the Hard files page (0) or the Floppies page (3) */
static void list_configs(const char *mark);     /* the configurations on the stick, mark's kept chosen if still there */
static uint64_t side_since;             /* when the side button went down; 0: it is up, or its hold has been acted on */
static int leaving;                     /* it was held: for trapdoor, as soon as the stick is at rest */
static volatile int want_pick;           /* 1 to 4: the picker for DF0 to DF3, straight from the running Amiga */
static volatile int want_swap;           /* the settings' disks go into the running Amiga and are saved */
static int quick_return;                 /* and then back to the Amiga */
static volatile int want_lists;          /* read the files offered in Settings again */
static void scan_choices(void);
static int hf_cursor;
static volatile int want_stop, want_ok, want_use, want_load, want_save, want_default, want_named, want_delete;
static volatile int want_setup;         /* make the baremetal folder and what is below it */
static h6_config_t saved;               /* the chosen configuration as the stick has it */
static int on_stick;                    /* whether it is there at all */
static uint32_t stick_sectors;          /* usb_h6_disk_sectors(), to notice when the stick comes or goes while up */
static char default_name[H6_CONFIG_NAME_MAX + 1];
static int detail;                      /* the tab of the details that is open */
static int asking;                      /* 1 while Delete wants a yes */
static int exit_asking;                 /* 1 while the X, with no Amiga to go back to, wants a yes */
static int setup_asking;                /* 1 while "set up this stick?" wants a yes */
static int drop = -1;                   /* the setting whose list is down, or -1 */
static int drop_at, drop_top;           /* the option marked in it, and the first one shown */
#define DROP_ROWS   10
#define UNDRAWN     0x12345677u         /* no colour of ours */
#define PICK_ROWS   17                  /* the disk picker's, which has the room for more */

/* the settings as the Configs page shows them, and the name they are saved under */
static h6_config_t edit;
static char edit_name[H6_CONFIG_NAME_MAX + 1];
static int cursor;                      /* on Configs, 0: the list, then the actions. In Settings: -1 the tab names,
                                           the rows from 1, then OK, Cancel and Apply */
static int settings;                    /* the Settings window is open */
static int naming;                      /* a name is being typed, one of NAME_*: */
enum { NAME_NEW = 1, NAME_COPY, NAME_RENAME };
static int want_zone;                   /* the time zone to be moved by so many half hours, and saved */
static char typed[H6_WIFI_PASS_MOST + 1];       /* the longest thing typed here */
static int typed_length;
enum { SET_KICKSTART, SET_HARDDRIVE, SET_HARDDRIVE1, SET_DRIVES, SET_DF0, SET_DF1, SET_DF2, SET_DF3, SET_VIDEO, SET_GRAPHICS, SET_FASTMEM, SET_STEREO, SET_CLICK, SET_HDSOUND, SET_PORT0, SET_PORT1, SET_CPU, SET_NETWORK, SET_EXTROM, SET_SPEED, SET_CD, SET_TYPE, SET_RTGMEM, SET_CHIPMEM, SET_Z3MEM, SET_ACCESS, SET_ACCESS1, SETTINGS };
enum { TAB_SYSTEM, TAB_DRIVES, TAB_SOUND, TAB_NETWORK, DETAILS };
static const char *const detail_names[DETAILS] = { "System", "Drives", "Sound", "Network" };
enum { ACT_START, ACT_STOP, ACT_SETTINGS, ACT_DEFAULT, ACT_COPY, ACT_RENAME, ACT_DELETE, ACT_NEW, ACTIONS };
static const uint8_t detail_rows[DETAILS][12] = {
    { SET_TYPE, SET_CPU, SET_KICKSTART, SET_EXTROM, SET_CHIPMEM, SET_FASTMEM, SET_Z3MEM, SET_VIDEO, SET_GRAPHICS, SET_RTGMEM, SET_PORT0, SET_PORT1 },
    { SET_HARDDRIVE, SET_ACCESS, SET_HARDDRIVE1, SET_ACCESS1, SET_CD, SET_DRIVES, SET_SPEED, SET_DF0, SET_DF1, SET_DF2, SET_DF3 },
    { SET_STEREO, SET_CLICK, SET_HDSOUND },
    { SET_NETWORK },
};
static const int detail_count[DETAILS] = { 12, 7, 3, 1 };      /* plus the floppy drives there are */
/* where each of them is: its line, and whether it has the whole of it or shares it with another */
enum { WHOLE, LEFT_HALF, RIGHT_HALF, MOST_OF_IT, ITS_END };
#define AT(line, side) ((line) * 8 + (side))
static const uint8_t detail_places[DETAILS][12] = {
    { AT(0, LEFT_HALF), AT(0, RIGHT_HALF), AT(1, LEFT_HALF), AT(1, RIGHT_HALF), AT(2, LEFT_HALF), AT(2, RIGHT_HALF),
      AT(3, LEFT_HALF), AT(3, RIGHT_HALF), AT(4, LEFT_HALF), AT(4, RIGHT_HALF), AT(5, LEFT_HALF), AT(5, RIGHT_HALF) },
    { AT(0, MOST_OF_IT), AT(0, ITS_END), AT(1, MOST_OF_IT), AT(1, ITS_END), AT(2, WHOLE), AT(3, LEFT_HALF), AT(3, RIGHT_HALF), AT(4, WHOLE), AT(5, WHOLE), AT(6, WHOLE),
      AT(7, WHOLE) },
    { AT(0, WHOLE), AT(1, WHOLE), AT(2, WHOLE) },
    { AT(0, WHOLE) },
};

typedef struct {
    char path[CHOICES][H6_CONFIG_PATH_MAX + 1];         /* below baremetal/, UTF-8, as a configuration has it */
    int count;
} choices_t;
static choices_t roms, exts, drives, floppies, folders, discs, homes;    /* homes: the folders a drive can be */
static int units = 2;                   /* the floppy drives the running machine has */
static char in_path[DRIVES][H6_CONFIG_PATH_MAX + 1];    /* of the disks in the drives, likewise */
static int up, page;
static volatile int want_open, want_close, want_draw, want_restart, moved, clicked;
static uint8_t last[8];
static int swallow;                     /* keys still down from the popup are not for the Amiga */
static int swallow_mouse;               /* nor a mouse button */
static int px = TV_W / 2, py = TV_H / 2, held;
static int fresh;                       /* just opened: the picture behind is still to be dimmed */

/* what can be clicked, as the popup was last drawn */
enum { PAGE, CLOSE, CONFIG, ROW,
       SAVE, SECTION, YES, NO, OPTION, SHUT, SCROLL, ACTION, OK, CANCEL, HF_PICK, HF_ACT, HF_SIZE, HF_KIND, HF_READY, QUICK_PICK, QUICK_EJECT, QUICK_NEXT, SLIDER, ZONE, MACHINE, CP_SIZE, EXIT };
static struct spot { int16_t x, y, w, h, what, which; } spots[96];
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
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* the next disk after the marked one whose name starts so */
static void utf8_path(char *to, const char *folder, const char *name)
{
    int n = 0;
    while (*folder && n < H6_CONFIG_PATH_MAX)
        to[n++] = *folder++;
    for (const uint8_t *p = (const uint8_t *)name; *p && n < H6_CONFIG_PATH_MAX - 1; p++) {
        if (*p < 0x80) {
            to[n++] = (char)*p;
        } else {
            to[n++] = (char)(0xc0 | *p >> 6);
            to[n++] = (char)(0x80 | (*p & 0x3f));
        }
    }
    to[n] = 0;
}

static int same_text(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

/* the next of the choices and "none" (unless one is required), from what is there now */
static void cycle(char *value, const choices_t *from, int way, int none)
{
    int n = from->count + (none ? 1 : 0), at = -1;

    if (!n)
        return;
    for (int i = 0; i < from->count; i++)
        if (same_text(value, from->path[i]))
            at = i;
    if (at < 0)
        at = none && !value[0] ? from->count : way > 0 ? -1 : 0;
    at = (at + way + n) % n;
    utf8_path(value, "", "");
    if (at < from->count)
        for (int i = 0; i <= H6_CONFIG_PATH_MAX; i++)
            if (!(value[i] = from->path[at][i]))
                break;
}

static void ticks(uint64_t *now, uint64_t *hz)
{
#ifdef __aarch64__
    asm volatile("mrs %0, cntpct_el0; mrs %1, cntfrq_el0" : "=r"(*now), "=r"(*hz));
#else
    extern void test_ticks(uint64_t *now, uint64_t *hz);    /* a PC test's */
    test_ticks(now, hz);
#endif
}

static void say_note(const char *t);
static int stick_rw(uint32_t lba, uint32_t n, void *data, int write);
static void hf_convert(void);
static void button(volatile uint32_t *tv, int x, int y, int w, const char *label, int strong, int what, int which);

static int rows_of(int tab)
{
    return detail_count[tab] + (tab == TAB_DRIVES ? edit.floppydrives : 0);
}

static int line_of(int tab, int i) { return detail_places[tab][i] / 8; }
static int part_of(int tab, int i) { return detail_places[tab][i] % 8; }
static int side_of(int tab, int i)
{
    int part = part_of(tab, i);
    return part == MOST_OF_IT ? LEFT_HALF : part == ITS_END ? RIGHT_HALF : part;
}
static int lines_of(int tab) { return line_of(tab, rows_of(tab) - 1) + 1; }

/* the setting on this line, on this side if there is one there, or -1 */
static int setting_at(int tab, int line, int side)
{
    int found = -1;

    for (int i = 0; i < rows_of(tab); i++)
        if (line_of(tab, i) == line && (found < 0 || side_of(tab, i) == side))
            found = i;
    return found;
}

static char *disk_of(h6_config_t *c, int which)
{
    return which == 0 ? c->df0 : which == 1 ? c->df1 : which == 2 ? c->df2 : c->df3;
}

static int is_disk(int setting)
{
    return setting >= SET_DF0 && setting <= SET_DF3;
}

static const uint8_t stereo_steps[] = { 100, 75, 50, 25, 0 };
/* what can be in a port, as H6_PORT_* */
static const char *const port_names[] = { "none", "mouse", "joystick" };
static int is_port(int setting) { return setting == SET_PORT0 || setting == SET_PORT1; }
static const choices_t *files_of(int setting)
{
    return setting == SET_KICKSTART ? &roms : setting == SET_EXTROM ? &exts : setting == SET_HARDDRIVE || setting == SET_HARDDRIVE1 ? &drives :
           is_disk(setting) ? &floppies : setting == SET_CD ? &discs : 0;
}

static char *path_of(int setting)
{
    return setting == SET_KICKSTART ? edit.kickstart : setting == SET_EXTROM ? edit.extrom : setting == SET_HARDDRIVE ? edit.harddrive :
           setting == SET_HARDDRIVE1 ? edit.harddrive1 :
           is_disk(setting) ? disk_of(&edit, setting - SET_DF0) : edit.cd;
}

/* the settings chosen from the stick, in the picker */
static int picked(int setting)
{
    return is_disk(setting) || setting == SET_HARDDRIVE || setting == SET_HARDDRIVE1 || setting == SET_CD;
}

/* ---- the picker: one folder of the choices at a time, made from the paths already read from the stick ---- */

enum { ITEM_UP, ITEM_FOLDER, ITEM_AWAY, ITEM_HERE, ITEM_FILE, ITEM_NONE };   /* AWAY: the like folder in /Amiga */
static struct { uint8_t kind; uint16_t at; } view[2 * CHOICES + 7];
static int view_count;
static char pick_dir[H6_CONFIG_PATH_MAX + 2];          /* ends in '/' */

static const char *pick_root(int setting)
{
    return is_disk(setting) ? "floppies/" : setting == SET_CD ? "cdroms/" : "harddrives/";
}

/* the length of dir if path lies in it, else 0 */
static int inside(const char *path, const char *dir)
{
    int n = 0;
    while (dir[n] && path[n] == dir[n])
        n++;
    return dir[n] ? 0 : n;
}

/* is path the folder dir, which ends in '/'? */
static int is_folder(const char *path, const char *dir)
{
    while (*path && *path == *dir)
        path++, dir++;
    return !*path && dir[0] == '/' && !dir[1];
}

static int same_part(const char *a, const char *b)
{
    while (*a && *a != '/' && *a == *b)
        a++, b++;
    return (!*a || *a == '/') && (!*b || *b == '/');
}

static void view_add(int kind, int at)
{
    view[view_count].kind = (uint8_t)kind;
    view[view_count++].at = (uint16_t)at;
}

static int ends(const char *name, const char *suffix);
static int is_drive(int setting) { return setting == SET_HARDDRIVE || setting == SET_HARDDRIVE1; }

/*
 * The other places for the same, offered at the picker's top: the folder for it in /Amiga at the top of the stick, which
 * Linux uses too, and for a drive the folders for files that are shared. 0 after the last
 */
static const char *pick_away(int setting, int i)
{
    static const char *const shares[] = { "shared/", AMIGA "shared/" };

    if (!i)
        return is_disk(setting) ? AMIGA "floppies/" : setting == SET_CD ? AMIGA "cdroms/" : AMIGA "harddrives/";
    return is_drive(setting) && i <= 2 ? shares[i - 1] : 0;
}

/* which of them path lies in, or -1 */
static int away_at(int setting, const char *path)
{
    for (int i = 0; pick_away(setting, i); i++)
        if (inside(path, pick_away(setting, i)))
            return i;
    return -1;
}

/* what an item stands for: one of the files, or, counted on after those, of the folders a drive can be */
static const char *item_path(const choices_t *from, int at)
{
    return at < CHOICES ? from->path[at] : homes.path[at - CHOICES];
}

/* the next of both after at (begin with -1), or -1; homes are only for a drive */
static int item_next(int setting, int at)
{
    at++;
    if (at < CHOICES && at >= files_of(setting)->count)
        at = CHOICES;
    return at < CHOICES || (is_drive(setting) && at - CHOICES < homes.count) ? at : -1;
}

/* is there anything to choose in that place? */
static int away_any(int setting, int place)
{
    for (int i = -1; (i = item_next(setting, i)) >= 0; ) {
        const char *path = item_path(files_of(setting), i);
        if (inside(path, pick_away(setting, place)) || is_folder(path, pick_away(setting, place)))
            return 1;
    }
    return 0;
}

static int deeper(const char *path)
{
    while (*path && *path != '/')
        path++;
    return *path == '/';
}

static void view_build(int setting)
{
    const choices_t *from = files_of(setting);
    int at_top = same_text(pick_dir, pick_root(setting));

    view_count = 0;
    if (!at_top)
        view_add(ITEM_UP, 0);
    for (int i = 0; is_drive(setting) && i < homes.count; i++)
        if (is_folder(homes.path[i], pick_dir)) {
            view_add(ITEM_HERE, 0);
            break;
        }
    int first = view_count;
    for (int i = -1; (i = item_next(setting, i)) >= 0; ) {
        const char *path = item_path(from, i);
        int n = inside(path, pick_dir), seen = 0;
        if (!n || (i < CHOICES && !deeper(path + n)))
            continue;                   /* a file: after the folders */
        for (int v = first; v < view_count; v++)
            if (same_part(item_path(from, view[v].at) + n, path + n))
                seen = 1;
        if (!seen)
            view_add(ITEM_FOLDER, i);
    }
    if (at_top && away_any(setting, 0))
        view_add(ITEM_AWAY, 0);
    for (int i = 0; i < from->count; i++) {
        const char *path = from->path[i];
        int n = inside(path, pick_dir);
        if (is_drive(setting) && !ends(path, ".vhd") && !ends(path, ".hdf"))
            continue;                   /* a folder: it is among those */
        /* a drive or a CD may also lie in baremetal/ itself or at the top of the stick: shown at the top */
        if (n ? !deeper(path + n) : at_top && !is_disk(setting) && path[0] && !deeper(path + 1))
            view_add(ITEM_FILE, i);
    }
    for (int place = 1; at_top && pick_away(setting, place); place++)
        if (away_any(setting, place))
            view_add(ITEM_AWAY, place);
    for (int i = 0; at_top && is_drive(setting) && i < homes.count; i++)
        if (same_text(homes.path[i], "/"))
            view_add(ITEM_FILE, CHOICES + i);
    view_add(ITEM_NONE, 0);
}

/* the name shown for an item, without the folder it is in */
static void item_name(int i, char *to, int room)
{
    const choices_t *from = files_of(drop);
    int kind = view[i].kind, k = 0;
    const char *p = kind == ITEM_UP ? ".. (up a folder)" : kind == ITEM_AWAY ? pick_away(drop, view[i].at) :
                    kind == ITEM_HERE ? "use this folder as the drive" : kind == ITEM_NONE ? "none" : item_path(from, view[i].at);

    if (kind == ITEM_FOLDER || kind == ITEM_FILE)
        p += inside(p, pick_dir);
    if (kind == ITEM_FILE && same_text(p, "/"))
        p = "/ (the whole stick)";
    for (const uint8_t *q = (const uint8_t *)p; *q && !(kind == ITEM_FOLDER && *q == '/') && k < room - 2; q++)
        if ((*q & 0xc0) != 0x80)
            to[k++] = *q < 0x80 ? (char)*q : '?';
    if (kind == ITEM_FOLDER)
        to[k++] = '/';
    to[k] = 0;
}

static void pick_go(const char *dir)
{
    int n = 0;
    for (; dir[n]; n++)
        pick_dir[n] = dir[n];
    pick_dir[n] = 0;
    view_build(drop);
    drop_top = 0;
    drop_at = view_count > 1 && view[1].kind == ITEM_HERE;
}

static void pick_up(void)
{
    int n = 0;
    for (int i = 0; pick_away(drop, i); i++)
        if (same_text(pick_dir, pick_away(drop, i))) {
            pick_go(pick_root(drop));
            return;
        }
    while (pick_dir[n])
        n++;
    for (n -= 1; n > 0 && pick_dir[n - 1] != '/'; n--)
        ;
    pick_dir[n] = 0;
    view_build(drop);
    drop_at = drop_top = 0;
}

static void pick_into(const char *path)
{
    int n = inside(path, pick_dir);
    while (path[n] && path[n] != '/')
        n++;
    for (int i = 0; i < n; i++)
        pick_dir[i] = path[i];
    pick_dir[n] = '/';
    pick_dir[n + 1] = 0;
    view_build(drop);
    drop_top = 0;
    drop_at = view_count > 1 && view[1].kind == ITEM_HERE;
}

static int pick_at_top(void)
{
    return !view_count || view[0].kind != ITEM_UP;
}

/* how many there are to choose from: the files, and "none" for all but the Kickstart */
/* none, 1 MB, 2 MB ... 128 MB: 0 to 8 */
static int mem_step(int megabytes)
{
    int step = 0;

    for (; megabytes; megabytes /= 2)
        step++;
    return step;
}

/* the Z3 sizes offered: none, 16, 32, 64, 128 MB. A file may have a smaller one: it is then at the end of the list, to keep */
#define Z3_OFFERED  5

static int z3_choice(void)
{
    int step = mem_step(edit.z3mem);

    return step > 4 ? step - 4 : step ? Z3_OFFERED : 0;
}

static int options(int setting)
{
    const choices_t *from = files_of(setting);

    if (picked(setting))
        return view_count;
    if (from)
        return from->count + (setting != SET_KICKSTART);
    return setting == SET_Z3MEM ? Z3_OFFERED + (z3_choice() == Z3_OFFERED) : setting == SET_FASTMEM ? 5 : setting == SET_STEREO ? (int)sizeof stereo_steps : setting == SET_DRIVES || setting == SET_SPEED ? 4 : is_port(setting) || setting == SET_CPU || setting == SET_RTGMEM || setting == SET_CHIPMEM ? 3 : setting == SET_TYPE ? 1 : 2;
}

/* 1, 2, 4 or 8 times a real drive's speed: which of the four */
static int speed_step(int times)
{
    return times >= 8 ? 3 : times >= 4 ? 2 : times >= 2;
}

static int drop_rows(void);
static void network_status(char out[96]);

/* ---- the volume sliders: heard as they move, when the configuration is the running one ---- */

static int running_machine(void);
static int drag;                        /* the setting whose knob the mouse has, or 0 */
static int slide_x, slide_w;            /* where the tracks are */

static int is_slider(int setting) { return setting == SET_CLICK || setting == SET_HDSOUND; }

static void slide(int setting, int value)
{
    uint8_t *volume = setting == SET_CLICK ? &edit.floppyclick : &edit.hardsound;

    value = value < 0 ? 0 : value > 100 ? 100 : value;
    if (*volume == value)
        return;
    *volume = (uint8_t)value;
    want_draw = 1;
    if (running_machine()) {
        h6_audio_sounds(edit.floppyclick, edit.hardsound);
        if (setting == SET_CLICK)
            h6_audio_step();            /* a sample of it */
        else
            h6_audio_disk();
    }
}

static int name_ends(const char *name, const char *end);

static int is_access(int setting) { return setting == SET_ACCESS || setting == SET_ACCESS1; }
static uint8_t *access_of(int setting) { return setting == SET_ACCESS ? &edit.harddrivereadonly : &edit.harddrive1readonly; }

/* a device that is a folder, not a drive's image */
static int folder_drive(const char *path)
{
    return path[0] && !name_ends(path, ".vhd") && !name_ends(path, ".hdf");
}

/* why a setting has no effect as the others are, and so cannot be changed: 0 when it can. What it was set to is kept */
static const char *setting_off(int setting)
{
    if (setting == SET_RTGMEM && !edit.graphicscard)
        return "the graphics card is off";
    if (is_access(setting) && !folder_drive(setting == SET_ACCESS ? edit.harddrive : edit.harddrive1))
        return "only a folder can be read only";
    return 0;
}

static void open_list(int setting)
{
    if (is_slider(setting))
        return;
    if (setting_off(setting)) {
        say_note(setting_off(setting));
        return;
    }
    const choices_t *from = files_of(setting);

    if (picked(setting)) {              /* begin in the folder of what is chosen now; with nothing chosen, in /Amiga */
        const char *value = path_of(setting), *root = pick_root(setting);
        int n = inside(value, root) || away_at(setting, value) >= 0 ? 0 : -1;
        if (n == 0)
            for (int i = 0; value[i]; i++)
                if (value[i] == '/')
                    n = i + 1;
        const char *dir = n > 0 ? value : !value[0] && away_any(setting, 0) ? pick_away(setting, 0) : root;
        int length = 0;
        while (n > 0 ? length < n : dir[length] != 0)
            length++;
        for (int i = 0; i < length; i++)
            pick_dir[i] = dir[i];
        pick_dir[length] = 0;
        view_build(setting);
    }
    int n = options(setting);

    if (!n) {
        say_note("there is nothing on the stick to choose from");
        return;
    }
    drop = setting;
    drop_at = 0;
    if (picked(setting)) {
        drop_at = view[0].kind == ITEM_UP;      /* what is in the folder, not the way out of it */
        for (int i = 0; i < view_count; i++)
            if ((view[i].kind == ITEM_FILE && same_text(path_of(setting), item_path(from, view[i].at))) ||
                (view[i].kind == ITEM_FOLDER && inside(path_of(setting), pick_dir) &&
                 same_part(path_of(setting) + inside(path_of(setting), pick_dir), item_path(from, view[i].at) + inside(path_of(setting), pick_dir))) ||
                (view[i].kind == ITEM_AWAY && path_of(setting)[0] && is_folder(path_of(setting), pick_away(setting, view[i].at))))
                drop_at = i;
    } else if (from) {
        drop_at = setting != SET_KICKSTART && !path_of(setting)[0] ? from->count : 0;
        for (int i = 0; i < from->count; i++)
            if (same_text(path_of(setting), from->path[i]))
                drop_at = i;
    } else if (setting == SET_STEREO) {
        for (int i = 0; i < (int)sizeof stereo_steps; i++)
            if (edit.stereo == stereo_steps[i])
                drop_at = i;
    } else if (is_port(setting)) {
        drop_at = setting == SET_PORT0 ? edit.port0 : edit.port1;
    } else if (setting == SET_DRIVES) {
        drop_at = edit.floppydrives - 1;
    } else if (setting == SET_VIDEO) {
        drop_at = edit.ntsc;
    } else if (setting == SET_CPU) {
        drop_at = edit.cpuspeed;
    } else if (setting == SET_SPEED) {
        drop_at = speed_step(edit.floppyspeed);
    } else if (setting == SET_NETWORK) {
        drop_at = !edit.network;
    } else if (is_access(setting)) {
        drop_at = *access_of(setting);
    } else if (setting == SET_TYPE) {
        drop_at = 0;
    } else if (setting == SET_CHIPMEM) {
        drop_at = edit.chipmem / 1024;          /* 512, 1024, 2048 */
    } else if (setting == SET_Z3MEM) {
        drop_at = z3_choice();
    } else if (setting == SET_FASTMEM) {
        drop_at = mem_step(edit.fastmem);
    } else if (setting == SET_RTGMEM) {
        drop_at = edit.rtgmem / 8;              /* 4, 8, 16 */
    } else {
        drop_at = !edit.graphicscard;
    }
    drop_top = drop_at >= drop_rows() ? drop_at - drop_rows() + 1 : 0;
}

static void choose(int i)
{
    const choices_t *from = files_of(drop);

    if (picked(drop)) {
        if (i < 0 || i >= view_count)
            return;
        int kind = view[i].kind;
        if (kind == ITEM_UP) {
            pick_up();
            return;
        }
        if (kind == ITEM_FOLDER) {
            pick_into(item_path(from, view[i].at));
            return;
        }
        if (kind == ITEM_AWAY) {
            pick_go(pick_away(drop, view[i].at));
            return;
        }
        char *value = path_of(drop);
        int k = 0;
        if (kind == ITEM_FILE) {
            const char *path = item_path(from, view[i].at);
            for (; k < H6_CONFIG_PATH_MAX && path[k]; k++)
                value[k] = path[k];
        } else if (kind == ITEM_HERE) {
            for (; pick_dir[k] && pick_dir[k + 1]; k++)
                value[k] = pick_dir[k];
        }
        value[k] = 0;
    } else if (from) {
        char *value = path_of(drop);
        value[0] = 0;
        if (i < from->count)
            for (int k = 0; k <= H6_CONFIG_PATH_MAX; k++)
                if (!(value[k] = from->path[i][k]))
                    break;
    } else if (drop == SET_STEREO) {
        edit.stereo = stereo_steps[i];
    } else if (drop == SET_PORT0) {
        edit.port0 = (uint8_t)i;
    } else if (drop == SET_PORT1) {
        edit.port1 = (uint8_t)i;
    } else if (drop == SET_DRIVES) {
        edit.floppydrives = (uint8_t)(i + 1);
    } else if (drop == SET_VIDEO) {
        edit.ntsc = (uint8_t)i;
    } else if (drop == SET_CPU) {
        edit.cpuspeed = (uint8_t)i;
    } else if (drop == SET_SPEED) {
        edit.floppyspeed = (uint8_t)(1 << i);
    } else if (drop == SET_GRAPHICS) {
        edit.graphicscard = !i;
    } else if (drop == SET_NETWORK) {
        edit.network = !i;
    } else if (is_access(drop)) {
        *access_of(drop) = (uint8_t)i;
    } else if (drop == SET_CHIPMEM) {
        edit.chipmem = (uint16_t)(512 << i);
    } else if (drop == SET_Z3MEM) {
        if (i < Z3_OFFERED)
            edit.z3mem = (uint8_t)(i ? 8 << i : 0);
    } else if (drop == SET_RTGMEM) {
        edit.rtgmem = (uint8_t)(4 << i);
    } else if (drop == SET_FASTMEM) {
        edit.fastmem = (uint8_t)(i ? 1 << (i - 1) : 0);
    } else {
        /* SET_TYPE: the only one there is */
    }
    if (!settings && (is_disk(drop) || drop == SET_CD))
        want_swap = 1;
    drop = -1;
    note_line[0] = 0;
}

/* up and down in the list that is down */
static int drop_rows(void) { return picked(drop) ? PICK_ROWS : DROP_ROWS; }

static void walk(int way)
{
    int n = options(drop);

    drop_at = drop_at + way < 0 ? 0 : drop_at + way >= n ? n - 1 : drop_at + way;
    if (drop_top > drop_at)
        drop_top = drop_at;
    if (drop_top < drop_at - drop_rows() + 1)
        drop_top = drop_at - drop_rows() + 1;
}

/* ---- the machine's own settings: its name on the network, and Wi-Fi ---- */

enum { NAME_HOST = 7, NAME_SSID, NAME_PASS, NAME_ACCESS, NAME_IP, NAME_MASK, NAME_GATE, NAME_DNS };  /* naming, after the Hard files page's */
enum { AT_ZONE, AT_HOST, AT_SSID, AT_PASS, AT_LEAVING, AT_API, AT_FTP, AT_ACCESS, AT_JOIN, AT_LEAVE, AT_ETHER, AT_AIR, AT_DETAILS, AT_SAVE, AT_SHUT,
       AT_AUTO, AT_MANUAL, AT_IP, AT_MASK, AT_GATE, AT_DNS,
       AT_SCAN, AT_UNSCAN, AT_LOG, AT_NET };         /* AT_NET and on: the rows of the list */
#define AT_FORGET   (AT_NET + 100)              /* and on: the Forget beside a row */  /* what is marked, on the Machine or Network page */
/* each page's, from the top down */
static const uint8_t machine_rows[] = { AT_ZONE, AT_API, AT_FTP, AT_ACCESS, AT_HOST, AT_LEAVING };
static const uint8_t network_rows[] = { AT_ETHER, AT_AIR, AT_SSID, AT_PASS, AT_SCAN, AT_JOIN, AT_LEAVE, AT_DETAILS,
                                        AT_AUTO, AT_MANUAL, AT_IP, AT_MASK, AT_GATE, AT_DNS };
static int machine_cursor;
static volatile int want_machine;               /* what has been typed is to be taken */
static volatile int want_access;                /* AT_API or AT_FTP: to be switched over, and saved */
static volatile int want_link;                  /* the adapter picked, to be saved */
static int link_choice;                         /* 0 none picked, 1 Ethernet, 2 Wi-Fi */
static int details;                             /* the Wi-Fi details popup is up: AT_SAVE or AT_SHUT marked */
static volatile int want_report;                /* to be written to the drive */
static int listing;                             /* the list of networks is up: the row or button marked */
#define LIST_ROWS   10
#define SAVED_MOST  8                           /* the saved networks: fewer than the rows, so all can be shown */
struct list_row { int found, saved; };          /* which one heard, which one saved; -1: neither */
static void draw_list(volatile uint32_t *tv);
static int list_rows(struct list_row row[LIST_ROWS]);
static int row_joins(const struct list_row *row);
static struct { char ssid[H6_WIFI_SSID_MOST + 1], pass[H6_WIFI_PASS_MOST + 1]; } nets[SAVED_MOST];
static int saved_count;                         /* the last used first */
static int want_forget;                         /* 1 and on: the saved network to drop */
static int manual;                              /* the address is set by hand */
static char by_hand[4][16];                     /* IP address, netmask, gateway, DNS server: "" for none */
static void dotted(char out[16], uint32_t address);
static int address_of(const char *text, uint32_t *out);
static void report_write(void);
static int report_make(void);
static int log_view, log_from;                  /* the popup shows the log, which begins here in the report */
static void draw_details(volatile uint32_t *tv);
static int access_bad;                          /* the file is there and could not be read */
static h6_access_t access_now;                  /* the network settings (netfile_h6.h), the password as a hash */
static char machine_note[H6_CONFIG_ERR_MAX];
static const char *typed_why;                   /* why what is typed was not taken */
static char host[HOST_MOST + 1] = "a1200";
static char ssid[H6_WIFI_SSID_MOST + 1], passphrase[H6_WIFI_PASS_MOST + 1];
static uint8_t chip_id[H6_CHIP_ID];
static int have_chip_id;
static uint64_t wifi_seed;
static int machine_loaded;                      /* a stick has been looked at */

void h6_menu_secret(const uint8_t id[16], uint64_t seed)
{
    int any = 0;

    for (int i = 0; i < H6_CHIP_ID; i++)
        any |= chip_id[i] = id[i];
    have_chip_id = any != 0;            /* all zeros: it was not there to be read */
    wifi_seed = seed;
}

/* start_h6.c's takes the new name to the network at once */
__attribute__((weak)) void h6_network_renamed(void)
{
}

static int host_ok(const char *name, int n)
{
    return n > 0 && h6_host_ok(name, (uint32_t)n);
}

/* a whole file of baremetal/, share_open() done: its size, or -1 if it is not there or is more than room */
static int read_small(const char *path, void *to, uint32_t room)
{
    share_entry_t file;

    if (share_lookup(0, path, &file) != 1 || file.directory || file.size > room ||
        share_read(&file, 0, to, (uint32_t)file.size) != (int32_t)file.size)
        return -1;
    return (int)file.size;
}

/* start_h6.c closes the API and FTP and opens them again, as the settings now say */
__attribute__((weak)) void h6_access_changed(void)
{
}

/* something that differs from one time to the next, from this machine */
static void new_salt(uint8_t salt[H6_SALT])
{
    h6_sha256_t s;
    uint8_t out[32];
    uint64_t now, hz;

    ticks(&now, &hz);
    h6_sha256_init(&s);
    h6_sha256_add(&s, chip_id, sizeof chip_id);
    h6_sha256_add(&s, &wifi_seed, sizeof wifi_seed);
    h6_sha256_add(&s, &now, sizeof now);
    h6_sha256_done(&s, out);
    for (int i = 0; i < H6_SALT; i++)
        salt[i] = out[i];
}

/* share_open() done: 0, or -1 when the file is there and cannot be read, and so is not to be written either */
static int access_load(const uint8_t *salt)
{
    static char text[H6_NET_ROOM];
    int size = h6_netfile_read(text);

    h6_access_parse(&access_now, text, size < 0 ? 0 : (uint32_t)size, salt);
    access_bad = size < 0;
    return access_bad ? -1 : 0;
}

/* before a change: as the file is now, a password in the clear in it hashed as it should be */
static int access_fresh(void)
{
    uint8_t salt[H6_SALT];

    if (!usb_h6_disk_sectors() || share_open(raw_read))
        return -1;
    new_salt(salt);
    return access_load(salt);
}

static int machine_write(const char *path, const void *data, uint32_t size);

/* a file of trapdoor/config/, which a stick made without trapdoor does not have yet */
static int config_write(const char *path, const void *data, uint32_t size)
{
    share_entry_t folder;

    if (usb_h6_disk_sectors() && !share_open(raw_read) && !share_lookup(0, "/trapdoor/config", &folder)) {
        const h6_store_t *store = h6_store(stick_rw, usb_h6_disk_flush, 0);
        store->make_dir("/trapdoor");
        store->make_dir("/trapdoor/config");
    }
    return machine_write(path, data, size);
}

static int netfile_write(void)
{
    static char text[H6_ACCESS_FILE];

    if (access_bad) {
        const char *why = "network.txt on the stick cannot be read";
        for (int i = 0; i == 0 || why[i - 1]; i++)
            machine_note[i] = why[i];
        return -1;
    }
    return config_write(H6_NET_FILE, text, h6_access_write(&access_now, text));
}

static int saved_index(const char *name)
{
    for (int i = 0; i < saved_count; i++)
        if (same_text(nets[i].ssid, name))
            return i;
    return -1;
}

/* to the front of the list; past the end the one used longest ago is dropped */
static void saved_front(const char *name, const char *pass)
{
    char n[H6_WIFI_SSID_MOST + 1], p[H6_WIFI_PASS_MOST + 1];
    int i, at = saved_index(name);

    for (i = 0; (n[i] = name[i]); i++)
        ;
    for (i = 0; (p[i] = pass[i]); i++)
        ;
    if (at < 0)
        at = saved_count < SAVED_MOST ? saved_count++ : SAVED_MOST - 1;
    for (; at; at--)
        nets[at] = nets[at - 1];
    for (i = 0; (nets[0].ssid[i] = n[i]); i++)
        ;
    for (i = 0; (nets[0].pass[i] = p[i]); i++)
        ;
}

/* baremetal/wifinets.txt: each one sealed as wifi.txt is, one after another. wifi.txt is the one in use */
static uint8_t saved_file[SAVED_MOST * H6_WIFI_FILE];

static void saved_load(void)
{
    int size = read_small("baremetal/wifinets.txt", saved_file, sizeof saved_file);

    saved_count = 0;
    for (int at = 0; have_chip_id && at + H6_WIFI_FILE <= size && saved_count < SAVED_MOST; at += H6_WIFI_FILE)
        if (!h6_wifi_open(chip_id, saved_file + at, H6_WIFI_FILE, nets[saved_count].ssid, nets[saved_count].pass) &&
            nets[saved_count].ssid[0])
            saved_count++;
    if (ssid[0] && passphrase[0] && saved_index(ssid) < 0)      /* one saved before there was a list */
        saved_front(ssid, passphrase);
}

static int saved_write(void)
{
    uint64_t now, hz;
    int count = saved_count ? saved_count : 1;  /* none: one empty one */

    ticks(&now, &hz);
    for (int i = 0; i < count; i++)
        h6_wifi_seal(chip_id, (now ^ wifi_seed) + (uint64_t)i, saved_count ? nets[i].ssid : "",
                     saved_count ? nets[i].pass : "", saved_file + i * H6_WIFI_FILE);
    return machine_write("baremetal/wifinets.txt", saved_file, (uint32_t)(count * H6_WIFI_FILE));
}

/* the name and passphrase in use, both to the stick and, when both are set, into the saved ones */
static int wifi_keep(const char *name, const char *pass)
{
    static uint8_t file[H6_WIFI_FILE];
    char n[H6_WIFI_SSID_MOST + 1], p[H6_WIFI_PASS_MOST + 1];
    uint64_t now, hz;
    int i;

    for (i = 0; (n[i] = name[i]); i++)
        ;
    for (i = 0; (p[i] = pass[i]); i++)
        ;
    ticks(&now, &hz);
    h6_wifi_seal(chip_id, now ^ wifi_seed, n, p, file);
    if (config_write(H6_AIR_FILE, file, sizeof file))
        return -1;
    for (i = 0; (ssid[i] = n[i]); i++)
        ;
    for (i = 0; (passphrase[i] = p[i]); i++)
        ;
    if (!n[0] || !p[0])
        return 0;
    saved_front(n, p);
    return saved_write();
}

static void forget(int which)
{
    if (which < 0 || which >= saved_count)
        return;
    int current = same_text(nets[which].ssid, ssid);
    for (int i = which; i + 1 < saved_count; i++)
        nets[i] = nets[i + 1];
    saved_count--;
    if (saved_write() || !current || wifi_keep("", ""))
        return;
    if (h6_wifi_joined())
        h6_wifi_join_now();                     /* leaves it, for another saved one if there is one */
}

/* what the stick says, or with no such file the defaults. tell: the network is told of a new name */
static void machine_load(int tell)
{
    static uint8_t data[256];
    char name[HOST_MOST + 1] = "a1200";

    ssid[0] = passphrase[0] = 0;                /* they are the stick's; the name stays while there is none */
    h6_access_parse(&access_now, "", 0, 0);
    if (!usb_h6_disk_sectors() || share_open(raw_read))
        return;
    machine_loaded = 1;
    access_load(0);
    if (access_now.host[0])
        for (int i = 0; i <= HOST_MOST; i++)
            name[i] = access_now.host[i];
    link_choice = access_now.use;
    manual = access_now.manual;
    const uint32_t address[4] = { access_now.ip, access_now.mask, access_now.gateway, access_now.dns };
    for (int i = 0; i < 4; i++) {
        by_hand[i][0] = 0;
        if (address[i])
            dotted(by_hand[i], address[i]);
    }
    h6_link_choose(link_choice);
    share_entry_t air;
    int size = read_small(share_lookup(0, H6_AIR_FILE, &air) ? H6_AIR_FILE : "baremetal/wifi.txt", data, sizeof data);
    if (size >= 0 && have_chip_id)
        h6_wifi_open(chip_id, data, (uint32_t)size, ssid, passphrase);
    saved_load();
    if (!same_text(name, host)) {
        for (int i = 0; i <= HOST_MOST; i++)
            host[i] = name[i];
        if (tell)
            h6_network_renamed();
    }
}

const char *h6_menu_hostname(void)
{
    if (!machine_loaded)
        machine_load(0);
    return host;
}

/* a file of baremetal/: 0, or -1 with why in machine_note */
static int machine_write(const char *path, const void *data, uint32_t size)
{
    const char *why = 0;

    if (!usb_h6_disk_sectors() || share_open(raw_read))
        why = "there is no stick";
    else if (h6_write_file(stick_rw, path, data, size, machine_note, sizeof machine_note))
        return -1;
    else if (usb_h6_disk_flush())
        why = "the stick did not take the flush";
    if (!why) {
        const char *done = "Saved.";
        for (int i = 0; i == 0 || done[i - 1]; i++)
            machine_note[i] = done[i];
        return 0;
    }
    for (int i = 0; i == 0 || why[i - 1]; i++)
        machine_note[i] = why[i];
    return -1;
}

static int access_write(void)
{
    if (netfile_write()) {
        /* the screen is to show what is on the stick, not what was wanted; the reason stays on the bottom line */
        if (!share_open(raw_read))
            access_load(0);
        return -1;
    }
    h6_access_changed();
    return 0;
}

/*
 * At power on, before the API and FTP read them: a password found in the clear is written back as its hash, and settings
 * that are still in our own old files are put where trapdoor finds them too
 */
void h6_menu_access_convert(void)
{
    static uint8_t air[H6_WIFI_FILE];
    share_entry_t file;

    if (access_fresh())
        return;
    int there = share_lookup(0, H6_NET_FILE, &file);
    int ours = share_lookup(0, "baremetal/api.txt", &file) == 1;
    int old = !there && (ours || share_lookup(0, "baremetal/network.txt", &file) == 1 ||
                         share_lookup(0, "baremetal/time.txt", &file) == 1);
    int plain = access_now.plain && access_now.password.rounds;
    if (old || plain)
        if (!netfile_write() && old && plain && ours) {     /* nor is it to stay in the old one */
            static char text[H6_ACCESS_FILE];
            machine_write("baremetal/api.txt", text, h6_access_write(&access_now, text));
        }
    if (!share_open(raw_read) && !share_lookup(0, H6_AIR_FILE, &file) &&
        read_small("baremetal/wifi.txt", air, sizeof air) == (int)sizeof air)
        config_write(H6_AIR_FILE, air, sizeof air);
    machine_note[0] = 0;
}

static void ask_machine(int what)
{
    const char *now = what == NAME_HOST ? host : what == NAME_SSID ? ssid : what == NAME_PASS ? passphrase :
                      what >= NAME_IP ? by_hand[what - NAME_IP] : "";

    if (!usb_h6_disk_sectors())
        return;
    naming = what;
    typed_why = 0;
    machine_note[0] = 0;
    for (typed_length = 0; now[typed_length]; typed_length++)
        typed[typed_length] = now[typed_length];
    typed[typed_length] = 0;
    want_draw = 1;
}

/* "a.b.c.d" as a number: 1, or 0 when it is no address */
static int address_of(const char *text, uint32_t *out)
{
    uint32_t value = 0;

    for (int part = 0; part < 4; part++) {
        uint32_t n = 0;
        int digits = 0;
        while (*text >= '0' && *text <= '9' && digits < 3)
            n = n * 10 + (uint32_t)(*text++ - '0'), digits++;
        if (!digits || n > 255 || (part < 3 && *text++ != '.'))
            return 0;
        value = value << 8 | n;
    }
    *out = value;
    return !*text;
}

/* the name, the adapter if one has been picked, and an address set by hand; the numbers are kept while automatic */
static int network_write(const char *name)
{
    if (access_fresh())
        return netfile_write();
    for (int i = 0; i <= HOST_MOST; i++)
        access_now.host[i] = 0;
    if (!same_text(name, "a1200"))
        for (int i = 0; name[i] && i < HOST_MOST; i++)
            access_now.host[i] = name[i];
    access_now.use = (uint8_t)link_choice;
    access_now.manual = (uint8_t)manual;
    uint32_t address[4];
    for (int i = 0; i < 4; i++)
        if (!address_of(by_hand[i], &address[i]))
            address[i] = 0;
    access_now.ip = address[0];
    access_now.mask = address[1];
    access_now.gateway = address[2];
    access_now.dns = address[3];
    return netfile_write();
}

/* what has been typed: checked, saved, and only then shown as the machine's */
static void machine_accept(void)
{
    int what = naming, n = typed_length;

    want_draw = 1;
    if (what == NAME_HOST) {
        const char *name = n ? typed : "a1200";

        if (n && !host_ok(typed, n)) {
            typed_why = "A name cannot start or end with a hyphen";
            return;
        }
        naming = 0;
        if (network_write(name) || same_text(name, host))
            return;
        int i = 0;
        for (; name[i]; i++)
            host[i] = name[i];
        host[i] = 0;
        h6_network_renamed();
    } else if (what >= NAME_IP) {
        uint32_t unused;

        if (n && !address_of(typed, &unused)) {
            typed_why = "Four numbers from 0 to 255, with dots: 192.168.1.50";
            return;
        }
        naming = 0;
        for (int i = 0; i <= n; i++)
            by_hand[what - NAME_IP][i] = typed[i];
        if (!network_write(host))
            h6_network_renamed();               /* start_h6.c: configured afresh */
    } else if (what == NAME_ACCESS) {
        uint8_t salt[H6_SALT];

        if (n < H6_PASSWORD_LEAST) {
            typed_why = "A password is 8 to 63 characters";
            return;
        }
        naming = 0;
        access_fresh();
        new_salt(salt);
        /* the first password turns the web page and API on, if neither switch has been touched */
        if (!access_now.password.rounds && !access_now.api && !access_now.ftp)
            access_now.api = 1;
        h6_password_set(&access_now.password, typed, salt);
        access_write();
        for (int i = 0; i < (int)sizeof typed; i++)
            typed[i] = 0;
    } else if (what == NAME_SSID || what == NAME_PASS) {
        if (what == NAME_PASS && n && n < 8) {
            typed_why = "A passphrase is 8 to 63 characters";
            return;
        }
        naming = 0;
        if (!have_chip_id) {
            const char *why = "Not saved: this machine's chip ID could not be read";
            for (int i = 0; i == 0 || why[i - 1]; i++)
                machine_note[i] = why[i];
            return;
        }
        if (what == NAME_PASS) {
            wifi_keep(ssid, typed);
        } else {
            int at = saved_index(typed);
            /* another network: its own passphrase, or none. The first name given keeps what was typed before it */
            wifi_keep(typed, at >= 0 ? nets[at].pass : !ssid[0] || same_text(typed, ssid) ? passphrase : "");
        }
    }
}

/* the character of a key, as a US keyboard has it, or 0 */
static char character(uint8_t k, int shift)
{
    static const char digits[] = "1234567890", shifted[] = "!@#$%^&*()";
    /* from 0x2d: - = [ ] \, the international key, ; ' ` , . / */
    static const char marks[] = "-=[]\\\\;'`,./", marks_shifted[] = "_+{}||:\"~<>?";

    if (k >= 0x04 && k <= 0x1d)
        return (char)((shift ? 'A' : 'a') + k - 0x04);
    if (k >= 0x1e && k <= 0x27)
        return shift ? shifted[k - 0x1e] : digits[k - 0x1e];
    if (k >= 0x2d && k <= 0x38)
        return shift ? marks_shifted[k - 0x2d] : marks[k - 0x2d];
    return k == 0x2c ? ' ' : 0;
}

/* the zone is in force at once; this keeps it */
static int zone_save(void)
{
    if (!access_fresh())
        access_now.zone = (int16_t)h6_clock_zone();
    return netfile_write();
}

int h6_menu_address(uint32_t address[4])
{
    for (int i = 0; i < 4; i++)
        if (!address_of(by_hand[i], &address[i]))
            address[i] = 0;
    return manual && address[0] && address[1];
}

const char *h6_menu_time_server(void)
{
    return access_now.ntp[0] ? access_now.ntp : "pool.ntp.org";
}

int h6_menu_link(void)
{
    machine_load(0);
    return link_choice;
}

/* before joining: when the one in use was not heard, the last used of the saved ones that was */
void h6_menu_wifi_choose(const h6_wifi_network_t *heard, int count)
{
    machine_load(0);
    for (int i = 0; ssid[0] && passphrase[0] && i < count; i++)
        if (same_text(heard[i].ssid, ssid))
            return;
    for (int k = 0; k < saved_count; k++)
        for (int i = 0; i < count; i++)
            if (heard[i].security == H6_WIFI_WPA2 && same_text(heard[i].ssid, nets[k].ssid)) {
                wifi_keep(nets[k].ssid, nets[k].pass);
                return;
            }
}

int h6_menu_wifi(const char **name, const char **pass)
{
    machine_load(0);
    *name = ssid;
    *pass = passphrase;
    return ssid[0] && passphrase[0];
}

void h6_settings_get(h6_settings_t *out)
{
    machine_load(1);
    out->zone = h6_clock_zone();
    int i = 0;
    for (; host[i] && i < (int)sizeof out->host - 1; i++)
        out->host[i] = host[i];
    out->host[i] = 0;
    for (i = 0; ssid[i] && i < (int)sizeof out->ssid - 1; i++)
        out->ssid[i] = ssid[i];
    out->ssid[i] = 0;
    out->passphrase_set = passphrase[0] != 0;
    out->api = access_now.api;
    out->ftp = access_now.ftp;
    out->password_set = access_now.password.rounds != 0;
    out->key_set = access_now.password.key_rounds != 0;
}

static int settings_no(char *err, uint32_t room, const char *why, int r)
{
    uint32_t i = 0;

    for (; why[i] && i + 1 < room; i++)
        err[i] = why[i];
    if (room)
        err[i] = 0;
    return r;
}

int h6_settings_set(const char *name, const char *value, char *err, uint32_t room)
{
    int n = 0, what = 0, most = 0;

    while (value[n])
        n++;
    if (!usb_h6_disk_sectors())
        return settings_no(err, room, "there is no stick", -2);
    if (naming)
        return settings_no(err, room, "something is being typed on the A1200's screen", -2);
    machine_load(0);

    if (same_text(name, "api") || same_text(name, "ftp")) {
        if (!same_text(value, "on") && !same_text(value, "off"))
            return settings_no(err, room, "on or off", -1);
        if (name[0] == 'a')
            access_now.api = value[1] == 'n';
        else
            access_now.ftp = value[1] == 'n';
        return access_write() ? settings_no(err, room, machine_note, -2) : 0;
    }
    if (same_text(name, "timezone")) {
        int minus = value[0] == '-', minutes = 0, i = minus;
        for (; value[i] >= '0' && value[i] <= '9' && minutes < 10000; i++)
            minutes = minutes * 10 + value[i] - '0';
        if (minus)
            minutes = -minutes;
        if (value[i] || i == minus || minutes < -720 || minutes > 840 || minutes % 30)
            return settings_no(err, room, "minutes from UTC, -720 to 840 in steps of 30", -1);
        h6_clock_zone_set(minutes);
        want_draw = 1;
        return zone_save() ? settings_no(err, room, machine_note, -2) : 0;
    }

    if (same_text(name, "hostname"))
        what = NAME_HOST, most = HOST_MOST;
    else if (same_text(name, "ssid"))
        what = NAME_SSID, most = H6_WIFI_SSID_MOST;
    else if (same_text(name, "passphrase"))
        what = NAME_PASS, most = H6_WIFI_PASS_MOST;
    else if (same_text(name, "password"))
        what = NAME_ACCESS, most = H6_WIFI_PASS_MOST;
    else
        return settings_no(err, room, "no such setting", -1);
    if (n > most)
        return settings_no(err, room, "that is too long", -1);

    /* as if typed on the screen and Return pressed */
    naming = what;
    typed_why = 0;
    machine_note[0] = 0;
    for (typed_length = 0; typed_length < n; typed_length++)
        typed[typed_length] = value[typed_length];
    typed[n] = 0;
    machine_accept();
    for (int i = 0; i < n; i++)
        typed[i] = 0;
    typed_length = 0;
    if (typed_why) {
        naming = 0;
        return settings_no(err, room, typed_why, -1);
    }
    return same_text(machine_note, "Saved.") ? 0 : settings_no(err, room, machine_note, -2);
}

/* a key while one of the machine's fields is being typed */
static void type_machine(uint8_t k, int shift)
{
    int most = naming == NAME_HOST ? HOST_MOST : naming == NAME_SSID ? H6_WIFI_SSID_MOST :
               naming >= NAME_IP ? 15 : H6_WIFI_PASS_MOST;

    if (k == KEY_ESCAPE) {
        naming = 0;
    } else if (k == KEY_RETURN || k == KEY_ENTER) {
        want_machine = 1;
    } else if (k == 0x2a || k == 0x4c) {        /* Backspace; Del takes it all */
        if (typed_length)
            typed[typed_length = k == 0x4c ? 0 : typed_length - 1] = 0;
        typed_why = 0;
    } else {
        char c = character(k, shift);
        if (naming == NAME_HOST && !host_ok((const char[]){ 'a', c, 'a' }, 3))
            c = 0;
        if (naming >= NAME_IP && c != '.' && (c < '0' || c > '9'))
            c = 0;
        if (c && typed_length < most) {
            typed[typed_length++] = c;
            typed[typed_length] = 0;
            typed_why = 0;
        }
    }
    want_draw = 1;
}

static void shut(void);
static void ask_leave(void);

static int ethernet_found(void)
{
    struct ecm_h6_stats wired;

    ecm_h6_stats(&wired);
    return wired.present;
}

/* whether Wi-Fi is the one in use (net_ecm.c): the preferred one, or standing in for it */
static int wifi_picked(void)
{
    return h6_link_now() == 2;
}

/* one of the page's fields or switches, clicked or Return pressed on it */
/* neither mark is filled, there being nothing for it: then no address is to be set */
static int none_marked(void)
{
    return wifi_picked() ? !usb_h6_wifi_present() : !ethernet_found();
}

/* a row of the Network page that cannot be chosen just now */
static int row_off(int which)
{
    if (which == AT_AIR)
        return !usb_h6_wifi_present();          /* nothing to switch to */
    if (which == AT_ETHER)
        return !ethernet_found();
    if (which >= AT_AUTO && which <= AT_DNS && none_marked())
        return 1;
    if (which >= AT_IP && which <= AT_DNS)
        return !manual;
    if (which == AT_SCAN)
        return !wifi_picked() || !usb_h6_wifi_present() || !usb_h6_disk_sectors();
    return (which == AT_JOIN || which == AT_LEAVE) && (!wifi_picked() || !usb_h6_wifi_present());
}

static void choose_machine(int which)
{
    if ((which == AT_JOIN || which == AT_LEAVE) && row_off(which))
        return;
    if (which == AT_SCAN) {
        if (!row_off(AT_SCAN)) {
            h6_wifi_scan_now();
            listing = AT_UNSCAN;                /* until there is a row to mark */
        }
        return;
    }
    if (which == AT_UNSCAN) {
        listing = 0;
        return;
    }
    if (which >= AT_NET && which < AT_NET + LIST_ROWS) {
        struct list_row row[LIST_ROWS];
        if (which - AT_NET >= list_rows(row) || row[which - AT_NET].found < 0)
            return;
        const h6_wifi_network_t *n = h6_wifi_found(row[which - AT_NET].found);
        listing = 0;
        machine_note[0] = 0;
        for (typed_length = 0; n->ssid[typed_length]; typed_length++)
            typed[typed_length] = n->ssid[typed_length];
        typed[typed_length] = 0;
        naming = NAME_SSID;                     /* as if typed and Return pressed */
        want_machine = 1;
        if (row[which - AT_NET].saved >= 0) {   /* nothing to type: join it */
            h6_wifi_join_now();
            machine_cursor = AT_JOIN;
        } else {
            machine_cursor = AT_PASS;
        }
        return;
    }
    if (which >= AT_FORGET && which < AT_FORGET + LIST_ROWS) {
        struct list_row row[LIST_ROWS];
        if (which - AT_FORGET < list_rows(row) && row[which - AT_FORGET].saved >= 0) {
            want_forget = 1 + row[which - AT_FORGET].saved;
            listing = AT_UNSCAN;
        }
        return;
    }
    if (which >= AT_AUTO && which <= AT_DNS && none_marked())
        return;
    if ((which == AT_AIR && !usb_h6_wifi_present()) || (which == AT_ETHER && !ethernet_found()))
        return;
    if (which == AT_DETAILS) {
        machine_note[0] = 0;
        details = AT_SAVE;
        log_view = 0;
        return;
    }
    if (which == AT_LOG) {                      /* to the log, and back */
        log_view = !log_view;
        details = AT_LOG;
        if (log_view)
            log_from = report_make();
        return;
    }
    if (which == AT_SHUT) {
        details = 0;
        return;
    }
    if (which == AT_SAVE) {
        if (usb_h6_disk_sectors())
            want_report = 1;
        return;
    }
    if ((which == AT_JOIN || which == AT_LEAVE) && !wifi_picked())
        return;
    if (which == AT_JOIN) {
        if (usb_h6_wifi_present())
            h6_wifi_join_now();
        return;
    }
    if (which == AT_LEAVE) {
        h6_wifi_disconnect();
        return;
    }
    if (which == AT_ETHER || which == AT_AIR) {
        link_choice = which == AT_ETHER ? 1 : 2;
        h6_link_choose(link_choice);
        if (which == AT_AIR && usb_h6_wifi_present() && !h6_wifi_joined())     /* Ethernet: start_h6.c drops it */
            h6_wifi_join_now();
        if (usb_h6_disk_sectors())
            want_link = 1;                      /* saved where the other writes are done */
        return;
    }
    if (which == AT_AUTO || which == AT_MANUAL) {
        if (which == AT_MANUAL && !manual && !by_hand[0][0] && net_present()) {
            net_status_t got;               /* start from what the router gave, so nothing changes until typed */
            ns_status(&got);
            if (got.up) {
                dotted(by_hand[0], got.ip);
                dotted(by_hand[1], got.mask);
                dotted(by_hand[2], got.gateway);
                dotted(by_hand[3], got.dns[0]);
            }
        }
        manual = which == AT_MANUAL;
        want_link = 2;                          /* saved and applied where the other writes are done */
        return;
    }
    if (!usb_h6_disk_sectors())
        return;
    if (which >= AT_IP && which <= AT_DNS) {
        ask_machine(NAME_IP + which - AT_IP);
        return;
    }
    if (which == AT_API || which == AT_FTP)
        want_access = which;
    else if (which == AT_ACCESS)
        ask_machine(NAME_ACCESS);
    else
        ask_machine(NAME_HOST + which - AT_HOST);
}

/* switch the API or FTP over; without a password first there is nothing to switch */
static void access_switch(int which)
{
    if (access_fresh() && !access_bad)
        return;
    if (which == AT_API)
        access_now.api = !access_now.api;
    else
        access_now.ftp = !access_now.ftp;
    access_write();
}

static int row_off(int which);

/* to the Machine or the Network page, its first row marked */
static void machine_show(int to)
{
    page = to;
    machine_cursor = to == 4 ? network_rows[0] : machine_rows[0];
    for (int i = 1; to == 4 && i < (int)sizeof network_rows && row_off(machine_cursor); i++)
        machine_cursor = network_rows[i];
    details = listing = 0;
}

/* a key on the Machine or the Network page */
static void press_machine(uint8_t k)
{
    const uint8_t *rows = page == 4 ? network_rows : machine_rows;
    int count = page == 4 ? (int)sizeof network_rows : (int)sizeof machine_rows, at = 0;

    while (at < count - 1 && rows[at] != machine_cursor)
        at++;
    if (listing) {                              /* as has the list */
        struct list_row row[LIST_ROWS];
        int shown = list_rows(row);
        int forgetting = listing >= AT_FORGET;
        int on = listing == AT_UNSCAN ? shown : listing - (forgetting ? AT_FORGET : AT_NET);
        if (k == KEY_ESCAPE) {
            listing = 0;
        } else if (k == KEY_UP || k == KEY_DOWN) {
            int step = k == KEY_UP ? -1 : 1, next = on;
            do                                  /* round and round: the rows, then Close */
                next = (next + step + shown + 1) % (shown + 1);
            while (next < shown && !row_joins(&row[next]) && row[next].saved < 0);
            listing = next == shown ? AT_UNSCAN : (row_joins(&row[next]) ? AT_NET : AT_FORGET) + next;
        } else if (k == KEY_RIGHT && on < shown && row[on].saved >= 0) {
            listing = AT_FORGET + on;
        } else if (k == KEY_LEFT && on < shown && row_joins(&row[on])) {
            listing = AT_NET + on;
        } else if (k == KEY_RETURN || k == KEY_ENTER) {
            choose_machine(listing);
        }
        want_draw = 1;
        return;
    }
    if (details) {                              /* the popup has the keys until it is shut */
        if (log_view) {
            if (k == KEY_ESCAPE || k == KEY_RETURN || k == KEY_ENTER)
                choose_machine(AT_LOG);
        } else if (k == KEY_ESCAPE)
            details = 0;
        else if (k == KEY_RIGHT || k == KEY_TAB)
            details = details == AT_SAVE ? AT_LOG : details == AT_LOG ? AT_SHUT : AT_SAVE;
        else if (k == KEY_LEFT)
            details = details == AT_SAVE ? AT_SHUT : details == AT_SHUT ? AT_LOG : AT_SAVE;
        else if (k == KEY_RETURN || k == KEY_ENTER)
            choose_machine(details);
        want_draw = 1;
        return;
    }
    if (k == KEY_ESCAPE) {
        shut();
    } else if (k == KEY_TAB) {
        if (page == 4) {
            machine_show(1);
        } else {
            page = 2;
            cursor = 0;
            list_configs(edit_name);    /* the stick may have changed since this page was last up */
        }
        want_draw = 1;
    } else if (machine_cursor == AT_LEAVING && (k == KEY_RETURN || k == KEY_ENTER)) {
        ask_leave();                    /* wants no stick */
    } else if (k == KEY_UP || k == KEY_DOWN) {
        at += k == KEY_UP ? -1 : 1;
        at = at < 0 ? 0 : at >= count ? count - 1 : at;
        while (row_off(rows[at])) {             /* greyed or not there: passed over */
            if (k == KEY_DOWN && at == count - 1)
                k = KEY_UP;
            else if (k == KEY_UP && at == 0)
                k = KEY_DOWN;
            at += k == KEY_UP ? -1 : 1;
        }
        machine_cursor = rows[at];
        want_draw = 1;
    } else if ((machine_cursor == AT_JOIN || machine_cursor == AT_LEAVE || machine_cursor == AT_ETHER ||
                machine_cursor == AT_AIR || machine_cursor == AT_DETAILS || machine_cursor == AT_AUTO ||
                machine_cursor == AT_MANUAL || machine_cursor == AT_SCAN) && (k == KEY_RETURN || k == KEY_ENTER)) {
        choose_machine(machine_cursor);        /* none of these wants a stick */
        want_draw = 1;
    } else if (!usb_h6_disk_sectors()) {
        return;
    } else if ((k == KEY_LEFT || k == KEY_RIGHT) && machine_cursor == AT_ZONE) {
        want_zone = k == KEY_LEFT ? -1 : 1;
    } else if ((k == KEY_RETURN || k == KEY_ENTER) && machine_cursor != AT_ZONE) {
        choose_machine(machine_cursor);
    }
}

/* a key while a name is being typed */
static void type(uint8_t k, int shift)
{
    char c = 0;

    if (k == KEY_ESCAPE) {
        naming = 0;
    } else if (k == KEY_RETURN || k == KEY_ENTER) {
        if (typed_length) {
            if (naming >= 4)        /* the Hard files page's names */
                want_hf_name = 1;
            else
                want_named = 1;
        }
    } else if (k == 0x2a) {
        if (typed_length)
            typed[--typed_length] = 0;
    } else if (k >= 0x04 && k <= 0x1d) {
        c = (char)((shift ? 'A' : 'a') + k - 0x04);
    } else if (k >= 0x1e && k <= 0x27) {
        c = k == 0x27 ? '0' : (char)('1' + k - 0x1e);
    } else if (k == 0x2c) {
        c = typed_length ? ' ' : 0;
    } else if (k == 0x2d) {
        c = shift ? '_' : '-';
    }
    if (c && typed_length < TYPED_MOST) {
        typed[typed_length++] = c;
        typed[typed_length] = 0;
    }
    want_draw = 1;
}

static void ask_name(int what)
{
    naming = what;
    typed_length = 0;
    if (what == NAME_RENAME)
        while (configs[config_chosen][typed_length] && typed_length < TYPED_MOST) {
            typed[typed_length] = configs[config_chosen][typed_length];
            typed_length++;
        }
    typed[typed_length] = 0;
    want_draw = 1;
}

static int running(const char *name)
{
    return !h6_machine_stopped() && h6_setup_active() && same_text(name, h6_setup_name());
}

static void take_disks(void);
static int strip_shown(void);
static int drive_rows(void);
static int drives_offered(void);
static int running_machine(void);

static void open_settings(void)
{
    if (!config_count)
        return;
    /* disks changed since the start belong to the running configuration's settings */
    if (running_machine())
        take_disks();
    settings = 1;
    want_lists = 1;
    detail = 0;
    cursor = 1;
    note_line[0] = 0;
}

static void shut_settings(int keep)
{
    if (!keep) {
        if (!h6_config_same(&edit, &saved))
            say_note("Not saved.");
        edit = saved;
        if (running_machine())
            h6_audio_sounds(edit.floppyclick, edit.hardsound);
        if (strip_shown())
            take_disks();           /* as load_chosen() */
    }
    drag = 0;
    settings = cursor = 0;
    drop = -1;
}

/* whether an action can be used now: with no configuration there is little to do, and a stopped Amiga has nothing to
 * stop */
static int can(int what)
{
    if (what == ACT_STOP)
        return !h6_machine_stopped();
    if (what == ACT_NEW)
        return usb_h6_disk_sectors() != 0;
    return config_count;
}

/* the next usable action from `from` going `way`, as a cursor (from 1); `from` if there is none */
static int next_action(int from, int way)
{
    for (int i = from + way; i >= 1 && i <= ACTIONS; i += way)
        if (can(i - 1))
            return i;
    return from;
}

static void act(int what)
{
    if (what == ACT_NEW)
        ask_name(NAME_NEW);
    else if (what == ACT_STOP)
        want_stop = 1;
    else if (!config_count)
        return;
    else if (what == ACT_START)
        want_use = 1;
    else if (what == ACT_SETTINGS)
        open_settings();
    else if (what == ACT_DEFAULT)
        want_default = 1;
    else if (what == ACT_COPY)
        ask_name(NAME_COPY);
    else if (what == ACT_RENAME)
        ask_name(NAME_RENAME);
    else if (what == ACT_DELETE)
        asking = 1;
    want_draw = 1;
}

static void jump(int letter)
{
    const choices_t *from = files_of(drop);

    if (!from)
        return;
    if (picked(drop)) {
        for (int i = 1; i <= view_count; i++) {
            int n = (drop_at + i) % view_count;
            char name[64];
            item_name(n, name, sizeof name);
            if (view[n].kind != ITEM_UP && view[n].kind != ITEM_NONE && lower((uint8_t)name[0]) == letter) {
                walk(n - drop_at);
                return;
            }
        }
        return;
    }
    for (int i = 1; i <= from->count; i++) {
        int n = (drop_at + i) % from->count;
        const char *name = from->path[n];
        for (const char *p = name; *p; p++)
            if (*p == '/')
                name = p + 1;
        if (lower((uint8_t)name[0]) == letter) {
            walk(n - drop_at);
            return;
        }
    }
}

/* a key while a list or the picker is up */
static void press_drop(uint8_t k)
{
    if (k == KEY_UP || k == KEY_DOWN)
        walk(k == KEY_UP ? -1 : 1);
    else if (k == KEY_RETURN || k == KEY_ENTER)
        choose(drop_at);
    else if ((k == KEY_LEFT || k == 0x2a) && picked(drop) && !pick_at_top())
        pick_up();
    else if (k == KEY_ESCAPE || k == KEY_LEFT)
        drop = -1;
    else if (k >= 0x04 && k <= 0x1d)
        jump('a' + k - 0x04);
    else if (k >= 0x1e && k <= 0x27)
        jump(k == 0x27 ? '0' : '1' + k - 0x1e);
}

/* up or down in the Settings window: by lines among the settings, staying on the same side, then along the buttons */
static void step_settings(int way)
{
    int rows = rows_of(detail);

    if (cursor > 0 && cursor <= rows) {
        int line = line_of(detail, cursor - 1) + way;
        cursor = line < 0 ? -1 : line >= lines_of(detail) ? rows + 1 : setting_at(detail, line, side_of(detail, cursor - 1)) + 1;
    } else if (cursor == rows + 1 && way < 0) {
        cursor = setting_at(detail, lines_of(detail) - 1, LEFT_HALF) + 1;
    } else {
        cursor += way;
        if (!cursor)
            cursor += way;
        cursor = cursor < -1 ? -1 : cursor > rows + 3 ? rows + 3 : cursor;
    }
}

/* a key in the Settings window */
static void press_settings(uint8_t k)
{
    int rows = rows_of(detail), way = k == KEY_UP || k == KEY_LEFT ? -1 : 1;

    if (drop >= 0) {
        press_drop(k);
    } else if (k == KEY_ESCAPE) {
        shut_settings(0);
    } else if (k == KEY_TAB) {
        detail = (detail + 1) % DETAILS;
        cursor = rows_of(detail) ? 1 : -1;
    } else if (k == KEY_UP || k == KEY_DOWN) {
        step_settings(way);
    } else if ((k == KEY_LEFT || k == KEY_RIGHT) && cursor > 0 && cursor <= rows &&
               is_slider(detail_rows[detail][cursor - 1])) {
        int setting = detail_rows[detail][cursor - 1];
        slide(setting, (setting == SET_CLICK ? edit.floppyclick : edit.hardsound) + way * 10);
    } else if (k == KEY_LEFT || k == KEY_RIGHT) {
        if (cursor < 0)
            detail = (detail + way + DETAILS) % DETAILS;
        else if (cursor > rows)
            cursor = cursor + way <= rows ? rows + 1 : cursor + way > rows + 3 ? rows + 3 : cursor + way;
        else if (side_of(detail, cursor - 1) != WHOLE)
            cursor = setting_at(detail, line_of(detail, cursor - 1), way < 0 ? LEFT_HALF : RIGHT_HALF) + 1;
        else if (k == KEY_RIGHT)
            open_list(detail_rows[detail][cursor - 1]);
    } else if (k == KEY_RETURN || k == KEY_ENTER) {
        if (cursor < 0)
            cursor = 1;
        else if (cursor <= rows)
            open_list(detail_rows[detail][cursor - 1]);
        else if (cursor == rows + 1)
            want_ok = 1;
        else if (cursor == rows + 2)
            shut_settings(0);
        else
            want_save = 1;
    }
}

/* a key on the Configurations screen */
static int strip_shown(void)
{
    return config_count && !h6_machine_stopped() && running(edit_name);
}

/* the disk after this one in its set: the number after "disk" in the name (or else its last number) one higher, or 1
 * again after the last */
static int next_disk(const char *path, char *out)
{
    int length = 0, name = 0, at = -1, end;

    while (path[length]) {
        if (path[length] == '/')
            name = length + 1;
        length++;
    }
    for (int i = name; i + 4 < length; i++)
        if (lower((uint8_t)path[i]) == 'd' && lower((uint8_t)path[i + 1]) == 'i' && lower((uint8_t)path[i + 2]) == 's' &&
            lower((uint8_t)path[i + 3]) == 'k') {
            int k = i + 4;
            while (path[k] == ' ' || path[k] == '_' || path[k] == '-')
                k++;
            if (path[k] >= '0' && path[k] <= '9')
                at = k;
        }
    if (at < 0)
        for (int i = length - 5; i >= name; i--)
            if (path[i] >= '0' && path[i] <= '9') {
                at = i;
                while (at > name && path[at - 1] >= '0' && path[at - 1] <= '9')
                    at--;
                break;
            }
    if (at < 0)
        return 0;
    int number = 0;
    for (end = at; path[end] >= '0' && path[end] <= '9' && number < 1000; end++)
        number = number * 10 + path[end] - '0';
    for (int attempt = 0; attempt < 2; attempt++) {
        int want = attempt ? 1 : number + 1, n = 0, digits[6], count = 0;
        for (int v = want; v || !count; v /= 10)
            digits[count++] = v % 10;
        for (int i = 0; i < at; i++)
            out[n++] = path[i];
        for (int i = count; i < end - at; i++)
            out[n++] = '0';
        while (count && n < H6_CONFIG_PATH_MAX)
            out[n++] = (char)('0' + digits[--count]);
        for (int i = end; path[i] && n < H6_CONFIG_PATH_MAX; i++)
            out[n++] = path[i];
        out[n] = 0;
        for (int i = 0; i < floppies.count; i++) {
            const char *a = floppies.path[i], *b = out;
            while (*a && lower((uint8_t)*a) == lower((uint8_t)*b))
                a++, b++;
            if (!*a && !*b && !same_text(floppies.path[i], path)) {
                for (int k = 0; k <= H6_CONFIG_PATH_MAX; k++)
                    if (!(out[k] = floppies.path[i][k]))
                        break;
                return 1;
            }
        }
    }
    return 0;
}

static void press_configs(uint8_t k)
{
    int way = k == KEY_UP || k == KEY_LEFT ? -1 : 1;

    if (drop >= 0 && !settings) {
        press_drop(k);
    } else if (!settings && !asking && !setup_asking && k >= 0x1e && k <= 0x27 && drives_offered() &&
               (k == 0x27 ? 0 : k - 0x1e + 1) < drive_rows()) {
        want_pick = (k == 0x27 ? 0 : k - 0x1e + 1) + 1;
    } else if (setup_asking) {
        if (k == KEY_RETURN || k == KEY_ENTER)
            want_setup = 1;
        else if (k == KEY_ESCAPE)
            setup_asking = 0;
    } else if (asking) {
        if (k == KEY_RETURN || k == KEY_ENTER)
            want_delete = 1;
        else if (k == KEY_ESCAPE)
            asking = 0;
    } else if (settings) {
        press_settings(k);
    } else if (k == KEY_ESCAPE) {
        shut();
    } else if (k == KEY_TAB) {
        hf_enter(0);
        cursor = 0;
    } else if (k == KEY_UP || k == KEY_DOWN) {
        if (!cursor) {
            if (config_chosen + way >= 0 && config_chosen + way < config_count) {
                config_chosen += way;
                want_load = 1;
            }
        } else {
            cursor = next_action(cursor, way);
        }
    } else if (k == KEY_LEFT) {
        cursor = 0;
    } else if (k == KEY_RIGHT) {
        if (!cursor)
            cursor = next_action(0, 1);
    } else if (k == KEY_RETURN || k == KEY_ENTER) {
        act(cursor ? cursor - 1 : ACT_SETTINGS);
    } else if (k == 0x04 + 'd' - 'a') {
        act(ACT_DEFAULT);
    } else if (k == 0x04 + 'n' - 'a') {
        act(ACT_NEW);
    } else if (k == 0x04 + 'r' - 'a') {
        act(ACT_RENAME);
    } else if (k == 0x4c) {                         /* Delete */
        act(ACT_DELETE);
    }
    want_draw = 1;
}

/* ---- the Hard files page: what is in /Amiga/harddrives and baremetal/harddrives, made, copied, renamed and deleted
 * there. A file of the first goes by its whole path, one of the second by its name alone ---- */

#define HF_MOST     192
#define HF_NAME     (sizeof AMIGA "harddrives/" - 1 + H6_WRITE_NAME_MOST)
#define HF_FOLDER   "baremetal/harddrives/"      /* the longest of them */
/* from HF_CHECKPOINT on: a hard file's checkpoint (checkpoint_h6.c), only with the Amiga off */
enum { HF_NEW, HF_COPY, HF_RENAME, HF_DELETE, HF_CHECKPOINT, HF_REVERT, HF_MERGE, HF_CONVERT, HF_ACTIONS };
enum { NAME_HF_NEW = 4, NAME_HF_COPY, NAME_HF_RENAME };
static const uint32_t hf_sizes[] = { 100, 250, 500, 1000, 2000 };          /* MB */
static const char *const hf_size_names[] = { "100 MB", "250 MB", "500 MB", "1 GB", "2 GB" };
#define HF_SIZES    5
static struct hardfile {
    char name[HF_NAME + 1];
    uint32_t mb;
    char used[64];                      /* the configurations that name it */
    uint8_t live;                       /* and whether the running Amiga has it */
    uint8_t keep;                       /* it has a checkpoint or is one: not to be copied, renamed or deleted */
    h6_cp_info_t cp;
} hf[HF_MOST];
static int hf_hdf;                          /* a new file is a .vhd, or with this a .hdf */
static int hf_ready = 1;                    /* and holds a formatted partition, or without this only a partition table */
static int hf_count, hf_chosen, hf_asking, hf_size = 2;
static int hf_adf;                          /* the page shows floppy images, not hard files */
/* the page shows one folder of them at a time, as the picker does: hf_chosen is the marked row's file, or -1 */
static struct { uint8_t kind; uint16_t at; } hf_view[HF_MOST + 2];
#define HF_SEEN     16                      /* rows seen at once */
static int hf_rows, hf_row, hf_top;         /* hf_top: the first row seen */
static char hf_dir[HF_NAME + 2];            /* "" for the one in baremetal/, else ends in '/' */
static int hf_placed;                       /* hf_dir has been chosen since the page was opened */

static void put_text(char *to, int room, const char *from)
{
    int n = 0;
    while (to[n])
        n++;
    while (*from && n < room - 1)
        to[n++] = *from++;
    to[n] = 0;
}

/* where the page's files are, as a configuration writes it */
static const char *hf_root(void)
{
    return hf_adf ? "floppies/" : "harddrives/";
}

/* and in /Amiga, where new ones go */
static const char *hf_away(void)
{
    return hf_adf ? AMIGA "floppies/" : AMIGA "harddrives/";
}

/* the name without its folder */
static const char *hf_leaf(const char *name)
{
    const char *leaf = name;

    for (; *name; name++)
        if (*name == '/')
            leaf = name + 1;
    return leaf;
}

/* where the rest of a file's name begins if it is in hf_dir or a folder there, else -1 */
static int hf_in(const char *name)
{
    if (!hf_dir[0])
        return name[0] == '/' ? -1 : 0;
    int n = inside(name, hf_dir);
    return n ? n : -1;
}

static void hf_mark(int row)
{
    hf_row = row >= hf_rows ? hf_rows - 1 : row;
    if (hf_row < 0)
        hf_row = 0;
    if (hf_top > hf_rows - HF_SEEN)
        hf_top = hf_rows > HF_SEEN ? hf_rows - HF_SEEN : 0;
    if (hf_top > hf_row)
        hf_top = hf_row;
    if (hf_top < hf_row - HF_SEEN + 1)
        hf_top = hf_row - HF_SEEN + 1;
    hf_chosen = hf_row < hf_rows && hf_view[hf_row].kind == ITEM_FILE ? hf_view[hf_row].at : -1;
}

static void hf_row_add(int kind, int at)
{
    hf_view[hf_rows].kind = (uint8_t)kind;
    hf_view[hf_rows++].at = (uint16_t)at;
}

/* the rows of hf_dir: the way up, its folders, its files */
static void hf_look(void)
{
    int away = 0, own = 0, fresh_dir = !hf_placed;

    for (int i = 0; i < hf_count; i++)
        if (hf[i].name[0] == '/')
            away = 1;
        else
            own = 1;
    if (fresh_dir) {
        hf_dir[0] = 0;
        if (away || !own)
            put_text(hf_dir, sizeof hf_dir, hf_away());
        hf_placed = 1;
        hf_top = 0;
    }
    hf_rows = 0;
    if (!hf_dir[0])
        hf_row_add(ITEM_AWAY, 0);
    else if (own || !same_text(hf_dir, hf_away()))
        hf_row_add(ITEM_UP, 0);
    for (int files = 0; files < 2; files++) {
        int first = hf_rows;
        for (int i = 0; i < hf_count; i++) {
            int n = hf_in(hf[i].name), seen = 0;
            if (n < 0 || (hf_leaf(hf[i].name) == hf[i].name + n) != files)
                continue;
            for (int v = first; !files && v < hf_rows; v++)
                seen |= same_part(hf[hf_view[v].at].name + n, hf[i].name + n);
            if (!seen)
                hf_row_add(files ? ITEM_FILE : ITEM_FOLDER, i);
        }
    }
    hf_mark(fresh_dir ? hf_rows > 1 && hf_view[0].kind != ITEM_FOLDER && hf_view[0].kind != ITEM_FILE : hf_row);
}

/* into the folder of a row, or up from this one; 0 if the row is a file */
static int hf_open(int row)
{
    static char was[sizeof hf_dir];
    int n = 0;

    if (row < 0 || row >= hf_rows || hf_view[row].kind == ITEM_FILE)
        return 0;
    if (hf_view[row].kind == ITEM_FOLDER && (hf_view[row].at >= hf_count || hf_in(hf[hf_view[row].at].name) < 0))
        return 0;                       /* the list has just been read for something else */
    int kind = hf_view[row].kind, up_from = kind == ITEM_UP;
    was[0] = 0;
    put_text(was, sizeof was, hf_dir);
    if (kind == ITEM_AWAY) {
        hf_dir[0] = 0;
        put_text(hf_dir, sizeof hf_dir, hf_away());
    } else if (kind == ITEM_FOLDER) {
        const char *name = hf[hf_view[row].at].name;
        for (n = hf_in(name); name[n] != '/'; n++)
            ;
        for (int i = 0; i <= n; i++)
            hf_dir[i] = name[i];
        hf_dir[n + 1] = 0;
    } else if (same_text(hf_dir, hf_away())) {
        hf_dir[0] = 0;
    } else {
        while (hf_dir[n])
            n++;
        for (n--; n > 0 && hf_dir[n - 1] != '/'; n--)
            ;
        hf_dir[n] = 0;
    }
    hf_look();
    hf_top = 0;
    hf_mark(hf_rows > 1 && hf_view[0].kind == ITEM_UP);
    for (int v = 0; up_from && v < hf_rows; v++)        /* on the folder just left */
        if (hf_view[v].kind == ITEM_FOLDER && inside(hf[hf_view[v].at].name, was))
            hf_mark(v);
    hf_cursor = 0;
    note_line[0] = 0;
    want_draw = 1;
    return 1;
}

/* the Hard files or the Floppies page, from another one */
static void hf_enter(int to)
{
    page = to;
    hf_adf = to == 3;
    hf_count = hf_chosen = hf_cursor = hf_rows = hf_row = hf_placed = 0;
    note_line[0] = 0;
    want_hf_scan = 1;
}
static volatile int want_hf_delete, want_hf_cancel;     /* want_hf_delete: the question asked was answered yes */
static h6_job_t job;
static int job_on, job_shown;
static int job_opened;                  /* the menu is up for a job asked for elsewhere, and goes when it is done */
static int cp_job;                      /* with job_on: HF_CHECKPOINT or HF_MERGE, 0 for a file job */
static char cp_path[H6_CONFIG_PATH_MAX + 1];            /* the drive it is of, or the last one was */
static char cp_error[H6_CONFIG_ERR_MAX];                /* why the last one failed, "" if it did not */
static const uint32_t cp_sizes[] = { 64, 256, 1024, 2048 };            /* MB */
static const char *const cp_size_names[] = { "64 MB", "256 MB", "1 GB", "2 GB" };
#define CP_SIZES    4
static int cp_size = 1;
static char cp_note[H6_CONFIG_ERR_MAX];                 /* what the marked configuration's drives have */
static int menu_wrote;                  /* the menu has written the stick: Shared: must look again */

/* start_h6.c's lets go of the drives' files */
__attribute__((weak)) void h6_drives_release(void)
{
}
static int before(const char *a, const char *b);
static int write_file(const char *name, const char *suffix, const char *text, int length);

/* a file of the list as a configuration writes it: "harddrives/NAME" or "/Amiga/harddrives/NAME" */
static void hf_setting(char *to, int room, const char *name)
{
    to[0] = 0;
    if (name[0] != '/')
        put_text(to, room, hf_root());
    put_text(to, room, name);
}

/* that, against a file of the list */
static int names_file(const char *path, const char *name)
{
    const char *f = name[0] == '/' ? "" : hf_root();

    while (*f)
        if (lower((uint8_t)*path++) != *f++)
            return 0;
    while (*path && lower((uint8_t)*path) == lower((uint8_t)*name))
        path++, name++;
    return !*path && !*name;
}

static int name_ends(const char *name, const char *end)
{
    int n = 0, m = 0;

    while (name[n])
        n++;
    while (end[m])
        m++;
    if (n < m)
        return 0;
    for (int i = 0; i < m; i++)
        if (lower((uint8_t)name[n - m + i]) != end[i])
            return 0;
    return 1;
}

/* is a file of the list in the folder that a configuration names as a drive? */
static int folder_holds(const char *path, const char *name)
{
    const char *f = name[0] == '/' ? "" : hf_root();

    if (!path[0])
        return 0;
    for (; *path; path++) {
        char c = *f ? *f++ : *name ? *name++ : 0;
        if (lower((uint8_t)*path) != lower((uint8_t)c))
            return 0;
    }
    return !*f && *name == '/';
}

/* a folder's files into the list, in order, and the images in its folders, as "folder/name" */
static void hf_list(const share_entry_t *folder, const char *prefix, int depth)
{
    share_dir_t at;
    share_entry_t entry;

    share_dir_open(folder, &at);
    while (hf_count < HF_MOST && share_dir_next(&at, &entry) == 1) {
        char name[HF_NAME + 1];
        int n = 0, plain = 1, length = 0;

        if (entry.name[0] == '.')
            continue;
        for (; prefix[n] && n < (int)HF_NAME; n++)
            name[n] = prefix[n];
        for (; entry.name[length] && n < (int)HF_NAME; length++, n++) {
            plain &= (uint8_t)entry.name[length] >= 0x20 && (uint8_t)entry.name[length] < 0x7f;
            name[n] = entry.name[length];
        }
        name[n] = 0;
        if (!plain || entry.name[length])
            continue;
        if (entry.directory) {
            if (depth < 3 && n < (int)HF_NAME) {
                name[n] = '/';
                name[n + 1] = 0;
                hf_list(&entry, name, depth + 1);
            }
            continue;
        }
        if (hf_adf && !(length > 4 && entry.name[length - 4] == '.' && lower((uint8_t)entry.name[length - 3]) == 'a' &&
                        lower((uint8_t)entry.name[length - 2]) == 'd' && lower((uint8_t)entry.name[length - 1]) == 'f'))
            continue;
        /* a folder can be a drive itself: of what is in it, only images are ours to list */
        if (!hf_adf && depth && !name_ends(name, ".vhd") && !name_ends(name, ".avhd") && !name_ends(name, ".hdf"))
            continue;
        int i = hf_count++;
        while (i && before(name, hf[i - 1].name)) {
            hf[i] = hf[i - 1];
            i--;
        }
        for (int k = 0; k <= n; k++)
            hf[i].name[k] = name[k];
        hf[i].mb = (uint32_t)(entry.size >> (hf_adf ? 10 : 20));
        hf[i].used[0] = hf[i].live = hf[i].keep = 0;
        hf[i].cp = (h6_cp_info_t){ H6_CP_NONE, 0, 0, "" };
    }
}

/* is there a folder at path? The stick has been opened */
static int folder_there(const char *path)
{
    share_entry_t e;

    return share_lookup(0, path, &e) == 1 && e.directory;
}

/* the user's folders in /Amiga and the one of the configurations, those that are not there yet, on a stick that has ours */
static void make_folders(void)
{
    static const char *const dirs[] = {
        AMIGA "roms", AMIGA "harddrives", AMIGA "floppies", AMIGA "shared", AMIGA "cdroms", "baremetal/configs"
    };
    const h6_store_t *store = 0;
    share_entry_t e;

    if (job_on || !usb_h6_disk_sectors() || share_open(raw_read) || !folder_there("baremetal"))
        return;
    for (uint32_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
        if (share_lookup(0, dirs[i], &e))       /* there, or the stick cannot be read */
            continue;
        if (!store) {
            store = h6_store(stick_rw, usb_h6_disk_flush, 0);
            store->make_dir("/Amiga");
        }
        int r = store->make_dir(dirs[i]);
        if (r && r != H6_STORE_EXISTS && !note_line[0]) {
            say_note("could not make the folder ");
            put_text(note_line, sizeof note_line, dirs[i]);
        }
        if (share_open(raw_read))
            break;
    }
    if (store) {
        usb_h6_disk_flush();
        menu_wrote = 1;
        want_lists = 1;
    }
}

static void hf_scan(void)
{
    share_entry_t folder;
    static h6_config_t other;
    static char names[CONFIGS][H6_CONFIG_NAME_MAX + 1];
    char err[H6_CONFIG_ERR_MAX];

    int shown = page == (hf_adf ? 3 : 0);       /* else the list is for the API, and the page's folder stays */

    hf_count = 0;
    make_folders();
    if (!usb_h6_disk_sectors() || share_open(raw_read)) {
        hf_rows = hf_placed = 0;
        hf_chosen = -1;
        return;
    }
    if (share_lookup(0, hf_adf ? AMIGA "floppies" : AMIGA "harddrives", &folder) == 1 && folder.directory)
        hf_list(&folder, hf_away(), 0);
    if (share_lookup(0, hf_adf ? "baremetal/floppies" : "baremetal/harddrives", &folder) == 1 && folder.directory)
        hf_list(&folder, "", 0);
    int configs_there = h6_config_list(names, CONFIGS, err, sizeof err);
    for (int c = 0; c < configs_there && c < CONFIGS; c++) {
        h6_config_load(names[c], &other, err, sizeof err);
        for (int i = 0; i < hf_count; i++)
            if (names_file(other.harddrive, hf[i].name) || names_file(other.harddrive1, hf[i].name) ||
                names_file(other.df0, hf[i].name) || names_file(other.df1, hf[i].name) ||
                names_file(other.df2, hf[i].name) || names_file(other.df3, hf[i].name)) {
                if (hf[i].used[0])
                    put_text(hf[i].used, sizeof hf[i].used, ", ");
                put_text(hf[i].used, sizeof hf[i].used, names[c]);
            }
    }
    if (!h6_machine_stopped())
        for (int i = 0; i < hf_count; i++)
            hf[i].live = names_file(h6_setup()->harddrive, hf[i].name) || names_file(h6_setup()->harddrive1, hf[i].name) ||
                         folder_holds(h6_setup()->harddrive, hf[i].name) || folder_holds(h6_setup()->harddrive1, hf[i].name);
    /* a floppy's file in this folder is in use too: it is written to */
    if (!h6_machine_stopped())
        for (int i = 0; i < hf_count; i++)
            for (int d = 0; d < units; d++)
                hf[i].live |= names_file(in_path[d], hf[i].name);
    /* last: these open the stick anew */
    for (int i = 0; !hf_adf && i < hf_count; i++) {
        static char path[sizeof "harddrives/" + HF_NAME];
        int vhd = name_ends(hf[i].name, ".vhd");
        if (!vhd && !name_ends(hf[i].name, ".avhd"))
            continue;
        hf_setting(path, sizeof path, hf[i].name);
        if (vhd)
            h6_cp_info(path, &hf[i].cp);
        hf[i].keep = (uint8_t)h6_cp_protected(path);
    }
    if (shown)
        hf_look();
    else
        hf_chosen = hf_count ? 0 : -1;
    want_lists = 1;
}

/* what the running Amiga has open must stay as it is, and none of this works without a stick to hold it on */
static int hf_can(int what)
{
    if (!usb_h6_disk_sectors())
        return 0;
    if (what == HF_NEW)
        return 1;
    if (hf_chosen < 0 || hf_chosen >= hf_count)
        return 0;
    const struct hardfile *h = &hf[hf_chosen];
    if (what == HF_CONVERT)          /* an .hdf to a .vhd */
        return !hf_adf && !h->live && !h->keep && name_ends(h->name, ".hdf");
    if (what < HF_CHECKPOINT)
        return !h->live && !h->keep;
    if (hf_adf || !h6_machine_stopped() || !name_ends(h->name, ".vhd"))
        return 0;
    return what == HF_CHECKPOINT ? h->cp.state == H6_CP_NONE
         : what == HF_REVERT ? h->cp.state == H6_CP_ACTIVE
         : h->cp.state == H6_CP_ACTIVE || h->cp.state == H6_CP_MERGING;
}

static void hf_act(int what)
{
    want_draw = 1;
    if (job_on || !hf_can(what))
        return;
    note_line[0] = 0;
    if (what >= HF_DELETE) {
        hf_asking = what;               /* a question first */
        cp_size = 1;
        return;
    }
    naming = what == HF_NEW ? NAME_HF_NEW : what == HF_COPY ? NAME_HF_COPY : NAME_HF_RENAME;
    typed_length = 0;
    if (what == HF_RENAME)              /* the name without its folder and ending, which stay */
        for (const char *leaf = hf_leaf(hf[hf_chosen].name); leaf[typed_length] && typed_length < TYPED_MOST;
             typed_length++)
            typed[typed_length] = leaf[typed_length];
    for (int i = typed_length - 1; i > 0; i--)
        if (typed[i] == '.') {
            typed_length = i;
            break;
        }
    typed[typed_length] = 0;
}

static void press_hardfiles(uint8_t k)
{
    int way = k == KEY_UP || k == KEY_LEFT ? -1 : 1;

    want_draw = 1;
    if (job_on) {
        if (k == KEY_ESCAPE && cp_job != HF_MERGE)
            want_hf_cancel = 1;
    } else if (hf_asking) {
        if (hf_asking == HF_CHECKPOINT && (k == KEY_LEFT || k == KEY_RIGHT))
            cp_size = (cp_size + (k == KEY_LEFT ? CP_SIZES - 1 : 1)) % CP_SIZES;
        else if (k == KEY_RETURN || k == KEY_ENTER)
            want_hf_delete = 1;
        else if (k == KEY_ESCAPE)
            hf_asking = 0;
    } else if (k == KEY_ESCAPE) {
        shut();
    } else if (k == KEY_TAB) {
        if (hf_adf)
            machine_show(4);
        else
            hf_enter(3);
    } else if (k == KEY_UP || k == KEY_DOWN) {
        if (!hf_cursor) {
            if (hf_row + way >= 0 && hf_row + way < hf_rows)
                hf_mark(hf_row + way);
        } else {
            for (int i = hf_cursor + way; i >= 1 && i <= HF_ACTIONS; i += way)
                if (hf_can(i - 1)) {
                    hf_cursor = i;
                    break;
                }
        }
    } else if (k == 0x2a || (k == KEY_LEFT && !hf_cursor)) {
        if (hf_rows && hf_view[0].kind == ITEM_UP)
            hf_open(0);
    } else if (k == KEY_LEFT) {
        hf_cursor = 0;
    } else if ((k == KEY_RETURN || k == KEY_ENTER) && !hf_cursor) {
        hf_open(hf_row);
    } else if (k == KEY_RIGHT) {
        if (!hf_cursor)
            hf_cursor = 1;
    } else if ((k == KEY_RETURN || k == KEY_ENTER) && hf_cursor) {
        hf_act(hf_cursor - 1);
    } else if (k == 0x04 + 'n' - 'a') {
        hf_act(HF_NEW);
    } else if (k == 0x04 + 'r' - 'a') {
        hf_act(HF_RENAME);
    } else if (k == 0x4c) {
        hf_act(HF_DELETE);
    }
}

/* the path on the stick of a file in the list, or of the typed name with an ending */
static void hf_path(char *to, int room, const char *name)
{
    to[0] = 0;
    if (name[0] != '/') {
        put_text(to, room, "baremetal/");
        put_text(to, room, hf_root());
    }
    put_text(to, room, name);
}

/* the typed name with the chosen file's ending, or .hdf */
static void hf_typed_name(char *to, int room, const char *like)
{
    const char *end = ".hdf";

    for (const char *p = like; p && *p; p++)
        if (*p == '.')
            end = p;
    to[0] = 0;
    put_text(to, room, typed);
    /* not twice, if it was typed */
    int n = 0, m = 0;
    while (typed[n])
        n++;
    while (end[m])
        m++;
    int i = 0;
    while (n > m && i < m && lower((uint8_t)typed[n - m + i]) == lower((uint8_t)end[i]))
        i++;
    if (!(n > m && i == m))
        put_text(to, room, end);
}

/* the configurations that name a renamed file follow it */
static void hf_follow(const char *was, const char *now)
{
    static h6_config_t other;
    static char names[CONFIGS][H6_CONFIG_NAME_MAX + 1], text[H6_CONFIG_FILE_MAX + 1];
    char err[H6_CONFIG_ERR_MAX];

    if (share_open(raw_read))
        return;
    int n = h6_config_list(names, CONFIGS, err, sizeof err);
    for (int c = 0; c < n && c < CONFIGS; c++) {
        if (share_open(raw_read))
            return;
        h6_config_load(names[c], &other, err, sizeof err);
        int changed = 0;
        for (int unit = 0; unit < 6; unit++) {
            char *path = unit == 0 ? other.harddrive : unit == 1 ? other.harddrive1 : disk_of(&other, unit - 2);
            if (!names_file(path, was))
                continue;
            hf_setting(path, H6_CONFIG_PATH_MAX + 1, now);
            changed = 1;
        }
        if (changed) {
            int length = h6_config_format(&other, text, sizeof text);
            if (length > 0 && write_file(names[c], ".cfg", text, length))
                return;
        }
    }
}

/* something of the checkpoint's was written, or may have been */
static void cp_wrote(void)
{
    menu_wrote = 1;
    h6_wrote();
}

static void cp_failed(void)
{
    int i = 0;

    for (; note_line[i] && i + 1 < H6_CONFIG_ERR_MAX; i++)
        cp_error[i] = note_line[i];
    cp_error[i] = 0;
}

/*
 * Take (mb), revert or merge the checkpoint of the drive at path. 0: done, or begun and hf_work() goes on with it; -1
 * not, with why in note_line. Only with the Amiga off
 */
static int cp_start(int what, const char *path, uint32_t mb)
{
    static uint64_t serial;
    uint8_t id[16];
    uint64_t now, hz;
    int r = -1;

    note_line[0] = 0;
    if (!h6_machine_stopped()) {
        say_note("the Amiga is running: stop it first");
        return -1;
    }
    if (job_on) {
        say_note("a file is still being made");
        return -1;
    }
    int n = 0;
    for (; path[n] && n < H6_CONFIG_PATH_MAX; n++)
        cp_path[n] = path[n];
    cp_path[n] = 0;
    cp_error[0] = 0;
    h6_drives_release();
    if (what == HF_CHECKPOINT) {
        /* sixteen bytes that differ from one checkpoint to the next: the time, this machine and a count, stirred */
        ticks(&now, &hz);
        uint64_t x = now ^ wifi_seed ^ ++serial << 48;
        for (int i = 0; i < 16; i++) {
            if (!(i & 7))
                x += 0x9e3779b97f4a7c15ull;
            uint64_t z = (x ^ x >> 30) * 0xbf58476d1ce4e5b9ull;
            z = (z ^ z >> 27) * 0x94d049bb133111ebull;
            id[i] = (uint8_t)((z ^ z >> 31) >> 8 * (i & 7));
        }
        /* the clock counts from 1978, a VHD from 2000 */
        uint32_t since = h6_clock_seconds();
        r = h6_cp_take(cp_path, mb, id, since > 694224000u ? since - 694224000u : 0, note_line, sizeof note_line);
    } else if (what == HF_REVERT) {
        r = h6_cp_revert(cp_path, note_line, sizeof note_line);
    } else if (what == HF_MERGE) {
        r = h6_cp_merge(cp_path, note_line, sizeof note_line);
    }
    cp_wrote();
    if (r)
        ;                               /* refused: the caller says why */
    else if (what == HF_REVERT)
        say_note("Reverted.");
    else {
        job_on = 1;
        cp_job = what;
        job_shown = 0;
    }
    return r;
}

/* a piece of the checkpoint action under way */
static void cp_work(void)
{
    int r = h6_cp_step(note_line, sizeof note_line);

    cp_wrote();
    if (r == 1) {
        if (++job_shown % 4 == 0)
            want_draw = 1;
        return;
    }
    if (r)
        cp_failed();
    else
        say_note(cp_job == HF_MERGE ? "Merged." : "Checkpoint taken.");
    job_on = cp_job = 0;
    if (page == 0)
        want_hf_scan = 1;
    want_draw = 1;
}

/* NAME.vhd may not be made where a NAME.avhd lies: the new drive would be taken for the one it belonged to */
static int name_has_checkpoint(const char *name)
{
    static char path[sizeof "harddrives/" + HF_NAME + 8];
    h6_cp_info_t cp;

    if (hf_adf)
        return 0;
    hf_setting(path, sizeof path, name);
    h6_cp_info(path, &cp);
    return cp.state != H6_CP_NONE;
}

/* asked again at the last moment: what the list showed may be old */
static int checkpointed(const char *name)
{
    static char path[sizeof "harddrives/" + HF_NAME + 8];

    if (hf_adf)
        return 0;
    hf_setting(path, sizeof path, name);
    if (!h6_cp_protected(path))
        return 0;
    say_note("It has a checkpoint: merge or revert that first");
    return 1;
}

static int job_converts;                    /* the file being written is the VHD of one that has no partition table */

static void hf_named(int what)
{
    static char path[sizeof HF_FOLDER + HF_NAME + 8], file[HF_NAME + 8], was[HF_NAME + 1];
    static char full[HF_NAME + 8];
    const char *like = what == NAME_HF_NEW ? (hf_adf ? ".adf" : hf_hdf ? ".hdf" : ".vhd")
                                           : !hf_count || hf_chosen < 0 ? 0 : hf[hf_chosen].name;

    if (!usb_h6_disk_sectors() || share_open(raw_read)) {
        say_note("there is no stick");
        return;
    }
    hf_typed_name(file, sizeof file, what == NAME_HF_NEW || !like ? like : hf_leaf(like));
    full[0] = 0;
    if (hf_chosen < 0) {                /* none is marked: into the folder shown */
        put_text(full, sizeof full, hf_dir);
    } else if (hf_count) {
        const char *marked = hf[hf_chosen].name;
        int folder = (int)(hf_leaf(marked) - marked);
        for (int i = 0; i < folder; i++)
            full[i] = marked[i];
        full[folder] = 0;
    } else {
        put_text(full, sizeof full, hf_away());
    }
    put_text(full, sizeof full, file);
    for (int i = 0; i < hf_count; i++) {
        const char *a = hf[i].name, *b = full;
        while (*a && lower((uint8_t)*a) == lower((uint8_t)*b))
            a++, b++;
        if (!*a && !*b) {
            say_note("there is one with that name already");
            return;
        }
    }
    note_line[0] = 0;
    if ((what != NAME_HF_NEW && like && checkpointed(hf[hf_chosen].name)))
        return;
    if (name_has_checkpoint(full)) {
        say_note("there is a checkpoint file for that name");
        return;
    }
    if (share_open(raw_read))
        return;
    if (what == NAME_HF_NEW) {
        hf_path(path, sizeof path, full);
        if (hf_adf ? h6_create_adf_begin(&job, stick_rw, path, h6_clock_seconds(), note_line, sizeof note_line)
            : h6_create_drive_begin(&job, stick_rw, path, hf_sizes[hf_size] * 1048576u, !hf_hdf, hf_ready,
                                    h6_clock_seconds(), note_line, sizeof note_line))
            return;
        job_on = 1;
        job_converts = 0;
        job_shown = 0;
        return;
    }
    if (!like)
        return;
    hf_path(path, sizeof path, like);
    if (what == NAME_HF_COPY) {
        if (h6_copy_begin(&job, stick_rw, path, file, note_line, sizeof note_line))
            return;
        job_on = 1;
        job_converts = 0;
        job_shown = 0;
        return;
    }
    for (uint32_t i = 0; i <= HF_NAME; i++)
        was[i] = like[i];
    if (h6_rename_file(stick_rw, path, file, note_line, sizeof note_line))
        return;
    if (usb_h6_disk_flush()) {
        say_note("the stick did not take the flush");
        return;
    }
    hf_follow(was, full);
    say_note("Renamed.");
    hf_scan();
}

static void hf_delete(void)
{
    static char path[sizeof HF_FOLDER + HF_NAME + 8];

    if (!hf_count || hf_chosen < 0 || !usb_h6_disk_sectors() || share_open(raw_read))
        return;
    note_line[0] = 0;
    if (checkpointed(hf[hf_chosen].name) || share_open(raw_read))
        return;
    hf_path(path, sizeof path, hf[hf_chosen].name);
    if (h6_delete_file(stick_rw, path, note_line, sizeof note_line))
        return;
    if (usb_h6_disk_flush())
        say_note("the stick did not take the flush");
    else
        say_note("Deleted.");
    hf_scan();
}

/* a name a file can have, as the screen's typing would give it: its length, or 0 */
static int disk_name(const char *name)
{
    int n = 0;

    for (; name[n]; n++) {
        char c = name[n];
        if (c < 32 || c > 126 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
            c == '>' || c == '|' || n >= H6_WIFI_PASS_MOST - 4)
            return 0;
    }
    return !n || name[0] == '.' || name[0] == ' ' || name[n - 1] == '.' || name[n - 1] == ' ' ? 0 : n;
}

/* the list's entry of that name, a floppy's with or without ".adf", or -1 */
static int disk_at(const char *name)
{
    for (int i = 0; i < hf_count; i++) {
        const char *a = hf[i].name, *b = name;
        while (*a && lower((uint8_t)*a) == lower((uint8_t)*b))
            a++, b++;
        if (!*b && (!*a || (hf_adf && lower((uint8_t)a[0]) == '.' && lower((uint8_t)a[1]) == 'a' &&
                            lower((uint8_t)a[2]) == 'd' && lower((uint8_t)a[3]) == 'f' && !a[4])))
            return i;
    }
    return -1;
}

static void type_name(const char *name, int n)
{
    for (typed_length = 0; typed_length < n; typed_length++)
        typed[typed_length] = name[typed_length];
    typed[n] = 0;
}

/* an empty folder in /Amiga/harddrives, for a drive that is a folder: for the API and the web page */
static int new_folder(const char *name, char *err, uint32_t room)
{
    static char path[sizeof HF_FOLDER + HF_NAME + 8];
    share_entry_t e;

    if (!disk_name(name) || name_ends(name, ".vhd") || name_ends(name, ".hdf") || name_ends(name, ".avhd"))
        return settings_no(err, room, "that cannot be the name of a folder", -1);
    make_folders();
    if (share_open(raw_read))
        return settings_no(err, room, "there is no stick", -2);
    path[0] = 0;
    put_text(path, sizeof path, AMIGA "harddrives/");
    put_text(path, sizeof path, name);
    if (share_lookup(0, path, &e) == 1)
        return settings_no(err, room, "there is one with that name already", -2);
    const h6_store_t *store = h6_store(stick_rw, usb_h6_disk_flush, 0);
    if (store->make_dir(path) || usb_h6_disk_flush())
        return settings_no(err, room, "the folder could not be made", -2);
    want_lists = 1;
    want_draw = 1;
    return 0;
}

int h6_disk_file(int hard, const char *what, const char *name, const char *to, uint32_t mb, char *err, uint32_t room)
{
    int copy = same_text(what, "copy"), rename = same_text(what, "rename"), new = same_text(what, "new");
    int table = hard && same_text(what, "newtable");    /* the same, not formatted: for HDToolBox */

    new |= table;
    int convert = hard && same_text(what, "tovhd");

    if (!usb_h6_disk_sectors())
        return settings_no(err, room, "there is no stick", -2);
    if (naming || hf_asking || job_on)
        return settings_no(err, room, "the A1200's screen is busy with a file", -2);
    if (hard && same_text(what, "mkdir"))
        return new_folder(name, err, room);
    const char *typing = new ? name : to;
    int n = new || copy || rename ? disk_name(typing) : 0;
    if ((new || copy || rename) && !n)
        return settings_no(err, room, "that cannot be the name of a file", -1);
    int size = 0;
    while (size < HF_SIZES && hf_sizes[size] != mb)
        size++;
    if (new && hard && size == HF_SIZES)
        return settings_no(err, room, "a new drive is 100, 250, 500, 1000 or 2000 MB", -1);

    /* the screen page's list and actions, whatever page the screen is on */
    int was_adf = hf_adf, r = 0, at = -1;
    hf_adf = !hard;
    hf_scan();
    note_line[0] = 0;
    if (new) {
        static char full[HF_NAME + 8], leaf[HF_NAME + 8];
        int length = 0;
        while (name[length])
            length++;
        hf_hdf = length > 4 && name[length - 4] == '.' && lower((uint8_t)name[length - 3]) == 'h' &&
                 lower((uint8_t)name[length - 2]) == 'd' && lower((uint8_t)name[length - 1]) == 'f';
        type_name(name, n);
        hf_typed_name(leaf, sizeof leaf, !hard ? ".adf" : hf_hdf ? ".hdf" : ".vhd");
        full[0] = 0;
        put_text(full, sizeof full, hf_away());
        put_text(full, sizeof full, leaf);
        if (disk_at(full) >= 0)
            r = settings_no(err, room, "there is one with that name already", -2);
        hf_count = 0;               /* beside no other: in the folder itself */
        hf_chosen = 0;
        if (hard) {
            hf_size = size;
            hf_ready = !table;
        }
    } else {
        at = disk_at(name);
        if (at < 0)
            r = settings_no(err, room, hard ? "no such drive file" : "no such disk", -3);
        else if (hf[at].live)
            r = settings_no(err, room, hard ? "the running Amiga has it open: stop it first"
                                            : "it is in a drive of the running Amiga: eject it first", -2);
        else if (hf[at].keep)
            r = settings_no(err, room, "it has a checkpoint: merge or revert that first", -2);
        else
            hf_chosen = at;
    }

    int going = 0;
    if (!r) {
        if (convert) {
            hf_convert();
        } else if (same_text(what, "delete")) {
            hf_delete();
        } else {
            type_name(typing, n);
            hf_named(new ? NAME_HF_NEW : copy ? NAME_HF_COPY : NAME_HF_RENAME);
            if (job_on && !hard) {
                /* a floppy's disk is small: it is written here and now */
                int step;
                while ((step = h6_job_step(&job, note_line, sizeof note_line)) == 1)
                    ;
                job_on = 0;
                if (!step)
                    say_note(usb_h6_disk_flush() ? "the stick did not take the flush" : "Done.");
            }
        }
        going = job_on;
        if (!going && !same_text(note_line, "Done.") && !same_text(note_line, "Renamed.") &&
            !same_text(note_line, "Deleted.") && !same_text(note_line, "Converted."))
            r = settings_no(err, room, note_line[0] ? note_line : "it could not be done", -2);
    }

    if (going) {
        /* a drive's file takes a while: the screen shows it, as when it is asked for there */
        note_line[0] = 0;
        job_opened = !up;
        if (up) {
            if (page)
                hf_placed = 0;
            page = 0, hf_count = hf_rows = 0;
        }
        else
            want_open = 1;
    } else {
        /* the screen's own list again */
        hf_adf = was_adf;
        if (page == 0 || page == 3)
            want_hf_scan = 1;
    }
    want_lists = 1;
    want_draw = 1;
    return r;
}

int h6_file_job(int *percent, char *message, uint32_t room)
{
    int busy = job_on && !cp_job;
    uint32_t i = 0;

    *percent = 0;
    if (busy) {
        uint32_t size = h6_job_size(&job) >> 10, done = h6_job_done(&job) >> 10;
        if (size)
            *percent = (int)((uint64_t)done * 100 / size);
    }
    for (; !busy && note_line[i] && i + 1 < room; i++)
        message[i] = note_line[i];
    if (room)
        message[i] = 0;
    return busy;
}

/* the chosen .hdf gets a VHD's footer and name; the configurations that name it follow. One without a partition table is
 * copied behind one instead, and stays */
static void hf_convert(void)
{
    static char path[sizeof HF_FOLDER + HF_NAME + 8], was[HF_NAME + 8], full[HF_NAME + 8];

    note_line[0] = 0;
    if (!hf_count || !usb_h6_disk_sectors() || share_open(raw_read))
        return;
    if (!hf_can(HF_CONVERT)) {
        say_note("only an .hdf that is not in use can be converted");
        return;
    }
    int n = 0;
    for (; hf[hf_chosen].name[n] && n < (int)HF_NAME; n++)
        was[n] = full[n] = hf[hf_chosen].name[n];
    was[n] = full[n] = 0;
    full[n - 3] = 'v', full[n - 2] = 'h', full[n - 1] = 'd';
    if (name_has_checkpoint(full)) {
        say_note("there is a checkpoint file for that name");
        return;
    }
    if (share_open(raw_read))
        return;
    hf_path(path, sizeof path, was);
    int r = h6_table_vhd_begin(&job, stick_rw, path, hf_leaf(full), note_line, sizeof note_line);
    if (r < 0)
        return;
    if (!r) {
        job_on = job_converts = 1;
        job_shown = 0;
        return;
    }
    note_line[0] = 0;
    if (h6_make_vhd(stick_rw, path, hf_leaf(full), note_line, sizeof note_line))
        return;
    if (usb_h6_disk_flush()) {
        say_note("the stick did not take the flush");
        return;
    }
    hf_follow(was, full);
    say_note("Converted.");
    hf_scan();
}

static void hf_work(void)
{
    if (want_lists && drop < 0) {
        want_lists = 0;
        scan_choices();
        want_draw = 1;
    }
    if (want_hf_scan) {
        want_hf_scan = 0;
        hf_scan();
        want_draw = 1;
    }
    if (want_hf_name) {
        int what = naming;
        want_hf_name = 0;
        naming = 0;
        hf_named(what);
        want_draw = 1;
    }
    if (want_hf_delete) {
        int what = hf_asking;
        want_hf_delete = hf_asking = 0;
        if (what == HF_DELETE) {
            hf_delete();
        } else if (what == HF_CONVERT) {
            hf_convert();
        } else if (what > HF_DELETE && hf_count && hf_can(what)) {
            static char path[sizeof "harddrives/" + HF_NAME];
            hf_setting(path, sizeof path, hf[hf_chosen].name);
            cp_start(what, path, cp_sizes[cp_size]);
            if (!job_on)
                hf_scan();
        }
        want_draw = 1;
    }
    if (want_hf_cancel) {
        want_hf_cancel = 0;
        if (job_on && cp_job != HF_MERGE) {     /* a merge is not to be left half done */
            if (cp_job) {
                h6_cp_cancel();
                cp_wrote();
                cp_job = 0;
            } else {
                h6_job_cancel(&job);
            }
            job_on = 0;
            say_note("Cancelled.");
            hf_scan();
            want_draw = 1;
        }
    }
    if (cp_job) {
        cp_work();
        return;
    }
    if (job_on) {
        int r = h6_job_step(&job, note_line, sizeof note_line);
        if (r == 1) {
            if (++job_shown % 4 == 0)
                want_draw = 1;
            return;
        }
        job_on = 0;
        if (!r) {
            say_note(usb_h6_disk_flush() ? "the stick did not take the flush" : job_converts
                     ? "Converted: the .vhd is new, and the .hdf is still there." : "Done.");
        }
        hf_scan();
        want_draw = 1;
        if (job_opened)
            want_close = 1;
        job_opened = 0;
    }
}

/* the X and Esc: back to the Amiga, or with none running back to trapdoor, which is asked first */
static void shut(void)
{
    if (!h6_machine_stopped())
        want_close = 1;
    else if (!job_on)
        exit_asking = 1;
    want_draw = 1;
}

/* its own button, on every page, asks whether an Amiga is running or not */
static void ask_leave(void)
{
    if (!job_on)
        exit_asking = 1;
    want_draw = 1;
}

static void leave_now(void)
{
    exit_asking = 0;
    leaving = 1;
    h6_linux_request();
}

static void press(uint8_t k, int shift)
{
    if (exit_asking) {
        if (k == KEY_RETURN || k == KEY_ENTER)
            leave_now();
        else if (k == KEY_ESCAPE)
            exit_asking = 0;
        want_draw = 1;
        return;
    }
    if (naming && (page == 1 || page == 4)) {
        type_machine(k, shift);
    } else if (naming) {
        if (naming >= NAME_HF_NEW && !hf_adf && (k == KEY_LEFT || k == KEY_RIGHT)) {
            hf_size = (hf_size + (k == KEY_LEFT ? HF_SIZES - 1 : 1)) % HF_SIZES;
            want_draw = 1;
        } else if (naming == NAME_HF_NEW && !hf_adf && (k == KEY_UP || k == KEY_DOWN)) {
            hf_hdf = !hf_hdf;
            want_draw = 1;
        } else if (naming == NAME_HF_NEW && !hf_adf && k == 0x2b) {      /* Tab */
            hf_ready = !hf_ready;
            want_draw = 1;
        } else {
            type(k, shift);
        }
    } else if (page == 2) {
        press_configs(k);
    } else if (page == 0 || page == 3) {
        press_hardfiles(k);
        if (page == 1)
            want_draw = 1;
    } else {
        press_machine(k);
    }
}

int h6_menu_showing(void)
{
    return up;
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
            static uint64_t opened;
            uint64_t now, hz;
            ticks(&now, &hz);
            if (k == KEY_HOME)
                side_since = now;
            if (opened && now - opened < hz / 2) {
                want_pick = 1;              /* twice: DF0's picker */
                quick_return = 1;
                opened = 0;
            } else if (up) {
                want_close = 1;
            } else {
                want_open = 1;
                opened = now;
            }
        } else if (up) {
            press(k, (report[0] & 0x22) != 0);
        }
    }
    for (int i = 0; i < 8; i++)
        last[i] = report[i];
    if (!has(last, KEY_HOME))
        side_since = 0;

    if (up || want_open)
        swallow = 1;
    else if (!any)
        swallow = 0;
    return swallow;
}

static volatile int wheeled;            /* notches not yet acted on */

void h6_menu_wheel(int notches)
{
    if (up)
        wheeled += notches;
}

/* a list of n rows, seen of them shown from *top: three rows a notch, the marked one kept in sight. 1 if it moved */
static int scrolled(int n, int seen, int *top, int *at, int notches)
{
    int to = *top - 3 * notches, most = n > seen ? n - seen : 0;

    to = to > most ? most : to < 0 ? 0 : to;
    if (to == *top)
        return 0;
    *top = to;
    *at = *at < to ? to : *at >= to + seen ? to + seen - 1 : *at;
    want_draw = 1;
    return 1;
}

static void turn(int notches)
{
    if (drop >= 0) {
        scrolled(options(drop), drop_rows(), &drop_top, &drop_at, notches);
    } else if (naming || asking || setup_asking || settings) {
        ;
    } else if ((page == 0 || page == 3) && !hf_asking && !job_on) {
        int row = hf_row;
        if (scrolled(hf_rows, HF_SEEN, &hf_top, &row, notches)) {
            hf_cursor = 0;
            hf_mark(row);
        }
    } else if (page == 2 && config_count > TABLE_ROWS) {
        /* the marked one moves: the list follows it */
        int to = config_chosen - notches;
        to = to < 0 ? 0 : to >= config_count ? config_count - 1 : to;
        if (to != config_chosen) {
            config_chosen = to;
            cursor = 0;
            want_load = 1;
            want_draw = 1;
        }
    }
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

static int disk_kept;                   /* the drives whose disk could not be saved and has stayed, a bit each */

static void kept(int d)
{
    static char t[] = "DF0 could not be saved and keeps its disk. Eject twice to lose the changes";
    t[2] = (char)('0' + d);
    disk_kept |= 1 << d;
    say_note(t);
    kprintf("[H6] %s\n", t);
}

static int eject(int d)
{
    if (h6_disk_eject(d)) {
        kept(d);
        return -1;
    }
    in_path[d][0] = 0;
    return 0;
}

/* an image that has been read from file goes into a ready drive */
static void put_in(int into, const share_entry_t *file, const void *image, uint32_t size, int at_once)
{
    h6_disk_change(into, file, image, size, at_once);
    utf8_path(in_path[into], "floppies/", file->name);
}

/* read an image and put it in DF0, with the change of disk the Amiga can see. -2: the disk in there has to stay */
static int insert(int into, const share_entry_t *file, int at_once)
{
    if (file->size != 901120 && file->size != 1802240) {
        kprintf("[H6] not a disk image: wrong size\n");
        return -1;
    }
    /* saved first: the new file may be the old one */
    if (h6_floppy_ready(into)) {
        kept(into);
        return -2;
    }
    uint32_t size = (uint32_t)file->size;
    uint8_t *image = calloc(1, size);
    int ok = image && share_read(file, 0, image, size) == (int32_t)size;
    if (ok)
        put_in(into, file, image, size, at_once);
    else
        kprintf("[H6] could not read the disk image\n");
    free(image);
    return ok ? 0 : -1;
}

void h6_floppy_drives(int count)
{
    units = count < 1 ? 1 : count > DRIVES ? DRIVES : count;
    h6_disk_connect(units);
    for (int d = units; d < DRIVES; d++)
        h6_floppy_set(d, 0);
}

void h6_floppy_set(int into, const share_entry_t *file)
{
    int r = file ? insert(into, file, 1) : -1;
    if (r == -2)
        return;
    if (!r) {
        /* it may be from another folder than the popup's: keep the configuration's own path */
        h6_config_t *now = (h6_config_t *)h6_setup();
        const char *path = disk_of(now, into);
        for (int i = 0; i <= H6_CONFIG_PATH_MAX; i++)
            if (!(in_path[into][i] = path[i]))
                break;
        return;
    }
    eject(into);
}

static int ends(const char *name, const char *suffix)
{
    int n = 0, m = 0;
    while (name[n])
        n++;
    while (suffix[m])
        m++;
    if (n <= m)
        return 0;
    for (int i = 0; i < m; i++)
        if (lower((uint8_t)name[n - m + i]) != suffix[i])
            return 0;
    return 1;
}

/* one of the stock system's own drives at the top of the stick, thea1200_system and thea1200_work? */
static int stock_drive(const char *name)
{
    static const char start[] = "thea1200_";

    for (int i = 0; start[i]; i++)
        if (lower((uint8_t)name[i]) != start[i])
            return 0;
    return 1;
}

/* a folder as a setting names it, for share_lookup(): plain ASCII, short */
static const char *stick_path(const char *folder)
{
    static char path[64];
    int n = 0;

    for (const char *p = folder[0] == '/' ? "" : "baremetal/"; *p; p++)
        path[n++] = *p;
    for (const char *p = folder; *p && n < 62; p++)
        path[n++] = *p;
    path[n] = 0;
    return path;
}

/*
 * The files of a folder below baremetal/ ("" or ending in '/'), or from the top of the stick ('/' first), that a setting
 * could name. want_roms: 0 drives or CD images, 1 Kickstarts, -1 the stock system's drives
 */
static int offers(const choices_t *to, const char *name);
static void offer(choices_t *to, const char *below, int want_roms)
{
    share_entry_t folder, entry;
    share_dir_t at;

    if (share_lookup(0, stick_path(below), &folder) != 1 || !folder.directory || share_dir_open(&folder, &at))
        return;
    while (to->count < CHOICES && share_dir_next(&at, &entry) == 1) {
        if (entry.directory || entry.hidden || entry.name[0] == '.')
            continue;
        if (want_roms < 0 && !stock_drive(entry.name))
            continue;
        if (want_roms > 0 ? entry.size != 0x40000 && entry.size != 0x80000 && entry.size != 0x100000
                      : !offers(to, entry.name))
            continue;
        utf8_path(to->path[to->count++], below, entry.name);
        if (want_roms > 0 && entry.size != 0x100000 && exts.count < CHOICES)
            utf8_path(exts.path[exts.count++], below, entry.name);  /* which of the two it is, its name must tell */
    }
}

/* is a file of this name one for that list? */
static int offers(const choices_t *to, const char *name)
{
    return to == &floppies ? is_adf(name) : to == &discs ? ends(name, ".iso") : ends(name, ".vhd") || ends(name, ".hdf");
}

/* the disks, drives or CDs in a folder and the folders in it, by path */
static void offer_tree(choices_t *to, const share_entry_t *folder, const char *prefix, int depth)
{
    char path[H6_CONFIG_PATH_MAX + 1];
    share_entry_t entry;
    share_dir_t at;

    if (share_dir_open(folder, &at))
        return;
    while (to->count < CHOICES && share_dir_next(&at, &entry) == 1) {
        if (entry.hidden || entry.name[0] == '.')
            continue;
        utf8_path(path, prefix, entry.name);
        if (entry.directory) {
            int n = 0;
            while (path[n])
                n++;
            if (depth && n < H6_CONFIG_PATH_MAX - 2) {
                path[n] = '/';
                path[n + 1] = 0;
                offer_tree(to, &entry, path, depth - 1);
            }
            continue;
        }
        if (!offers(to, entry.name))
            continue;
        int i = to->count++;
        while (i && before(path, to->path[i - 1])) {
            for (int k = 0; k <= H6_CONFIG_PATH_MAX; k++)
                to->path[i][k] = to->path[i - 1][k];
            i--;
        }
        for (int k = 0; k <= H6_CONFIG_PATH_MAX; k++)
            if (!(to->path[i][k] = path[k]))
                break;
    }
}

/* "shared" and the folders in it */
static void offer_folders(choices_t *to, const share_entry_t *folder, const char *prefix, int depth)
{
    char path[H6_CONFIG_PATH_MAX + 1];
    share_entry_t entry;
    share_dir_t at;

    if (share_dir_open(folder, &at))
        return;
    while (to->count < CHOICES && share_dir_next(&at, &entry) == 1) {
        if (!entry.directory || entry.hidden || entry.name[0] == '.')
            continue;
        utf8_path(path, prefix, entry.name);
        int n = 0;
        while (path[n])
            n++;
        for (int k = 0; k <= n; k++)
            to->path[to->count][k] = path[k];
        to->count++;
        if (depth && n < H6_CONFIG_PATH_MAX - 2) {
            path[n] = '/';
            path[n + 1] = 0;
            offer_folders(to, &entry, path, depth - 1);
        }
    }
}

/* the folders directly in harddrives/ (or its like: prefix) that are not there to hold images: each can be a drive */
static void offer_drives(choices_t *to, const share_entry_t *folder, const char *prefix)
{
    share_entry_t entry, inside;
    share_dir_t at, in;

    if (share_dir_open(folder, &at))
        return;
    while (to->count < CHOICES && share_dir_next(&at, &entry) == 1) {
        if (!entry.directory || entry.hidden || entry.name[0] == '.' || share_dir_open(&entry, &in))
            continue;
        int images = 0;
        while (!images && share_dir_next(&in, &inside) == 1)
            images = !inside.directory && (ends(inside.name, ".vhd") || ends(inside.name, ".hdf"));
        if (!images)
            utf8_path(to->path[to->count++], prefix, entry.name);
    }
}

/* the drives, disks or folders for them in a folder, if it is there */
static void offer_all(choices_t *to, const char *prefix)
{
    share_entry_t folder;

    if (to->count >= CHOICES || share_lookup(0, stick_path(prefix), &folder) != 1 || !folder.directory)
        return;
    if (to == &folders) {
        int n = 0;
        utf8_path(to->path[to->count], prefix, "");
        while (to->path[to->count][n])
            n++;
        to->path[to->count++][n - 1] = 0;           /* without its '/' */
        offer_folders(to, &folder, prefix, 2);
        return;
    }
    offer_tree(to, &folder, prefix, 3);
    if (to == &drives)
        offer_drives(to, &folder, prefix);
}

/* the folders in both harddrives/, so many levels down: the nearest first, as there can be more than are kept */
static void offer_homes(int depth)
{
    static const char *const in[] = { "harddrives/", AMIGA "harddrives/" };
    share_entry_t folder;

    for (int i = 0; i < 2; i++)
        if (share_lookup(0, stick_path(in[i]), &folder) == 1 && folder.directory)
            offer_folders(&homes, &folder, in[i], depth);
}

static void scan_choices(void)
{
    roms.count = exts.count = drives.count = floppies.count = folders.count = discs.count = homes.count = 0;
    if (!usb_h6_disk_sectors() || share_open(raw_read))
        return;
    offer(&roms, "roms/", 1);
    offer(&roms, "", 1);
    offer(&roms, AMIGA "roms/", 1);
    offer(&roms, "/THEA1200/Kickstarts/", 1);
    offer_all(&drives, "harddrives/");
    offer(&drives, "", 0);
    offer_all(&drives, AMIGA "harddrives/");
    offer(&drives, "/", -1);
    offer_all(&floppies, "floppies/");
    offer_all(&floppies, AMIGA "floppies/");
    offer_all(&discs, "cdroms/");
    offer(&discs, "", 0);
    offer_all(&discs, AMIGA "cdroms/");
    offer(&discs, "/", 0);
    offer_all(&folders, "shared/");
    offer_all(&folders, AMIGA "shared/");
    if (folders.count < CHOICES)
        utf8_path(folders.path[folders.count++], "", "/");
    offer_homes(0);
    for (int i = 0; i < folders.count && homes.count < CHOICES; i++)
        utf8_path(homes.path[homes.count++], folders.path[i], "");
    offer_homes(1);
}

static void name_edit(const char *name)
{
    int i = 0;
    for (; name[i] && i < H6_CONFIG_NAME_MAX; i++)
        edit_name[i] = name[i];
    edit_name[i] = 0;
}

static void say_note(const char *t)
{
    int i = 0;
    for (; t[i] && i < H6_CONFIG_ERR_MAX - 1; i++)
        note_line[i] = t[i];
    note_line[i] = 0;
}

static void utf8_same(char *to, const char *from)
{
    for (int i = 0; i <= H6_CONFIG_PATH_MAX; i++)
        if (!(to[i] = from[i]))
            break;
}

/* the disc in CD0:, by the name a configuration has for it */
const char *h6_menu_cd(void)
{
    static char path[H6_CONFIG_PATH_MAX + 1];

    if (!h6_dosdir_cd_path()[0] || !share_short(h6_dosdir_cd_path(), path, sizeof path))
        path[0] = 0;
    return path;
}

static int cd_put(const char *path)
{
    static char full[2 * H6_CONFIG_PATH_MAX];

    full[0] = 0;
    if (path[0] && !share_full(path, full, sizeof full))
        return -1;
    return h6_dosdir_cd_change(full);
}

/* the disks in the drives now are part of what is saved */
static void take_disks(void)
{
    for (int d = 0; d < units; d++) {
        char *to = disk_of(&edit, d);
        for (int i = 0; i <= H6_CONFIG_PATH_MAX; i++)
            if (!(to[i] = in_path[d][i]))
                break;
    }
    if (h6_dosdir_cd_drive())
        utf8_same(edit.cd, h6_menu_cd());
}

/* the names on the stick, the marked one kept on `mark` if it is there, and which one the machine starts with */
static void list_configs(const char *mark)
{
    char err[H6_CONFIG_ERR_MAX];

    config_count = config_chosen = 0;
    default_name[0] = 0;
    if (!usb_h6_disk_sectors() || share_open(raw_read))
        return;
    int n = h6_config_list(configs, CONFIGS, err, sizeof err);
    config_count = n < 0 ? 0 : n > CONFIGS ? CONFIGS : n;
    for (int i = 0; i < config_count; i++)
        if (same_text(configs[i], mark))
            config_chosen = i;
    if (h6_config_default(default_name, err, sizeof err) != 1)
        default_name[0] = 0;
}

/* a stick that mounts but has no baremetal folder: one we could offer to set up */
static int stick_needs_setup(void)
{
    share_entry_t e;

    if (!usb_h6_disk_sectors() || share_open(raw_read))
        return 0;
    return share_lookup(0, "baremetal", &e) != 1 || !e.directory;
}

/* the baremetal folder and what goes below it, on the stick that mounted for stick_needs_setup() */
static void do_stick_setup(void)
{
    static const char *const dirs[] = {
        "baremetal", "baremetal/configs"
    };
    const h6_store_t *store = h6_store(stick_rw, usb_h6_disk_flush, 0);
    int r = 0;

    for (uint32_t i = 0; i < sizeof dirs / sizeof *dirs && !r; i++) {
        r = store->make_dir(dirs[i]);
        if (r == H6_STORE_EXISTS)
            r = 0;
    }
    note_line[0] = 0;
    make_folders();                     /* the rest are in /Amiga */
    if (r || !note_line[0])
        say_note(r ? "Could not set it up." : "Set up.");
    list_configs(edit_name);
}

static int strip_shown(void);

static void cp_look(const h6_config_t *c);

static void load_chosen(void)
{
    if (!config_count || !usb_h6_disk_sectors() || share_open(raw_read))
        return;
    note_line[0] = 0;
    h6_config_load(configs[config_chosen], &edit, note_line, sizeof note_line);
    name_edit(configs[config_chosen]);
    saved = edit;
    on_stick = 1;
    /* the drives of the running Amiga show what is in them, which may have been changed over the network */
    if (strip_shown())
        take_disks();
    cp_look(&edit);
}

/* the configurations on the stick, the one in use marked */
static void scan_configs(void)
{
    cursor = naming = asking = detail = settings = 0;
    drop = -1;
    note_line[0] = 0;
    make_folders();
    scan_choices();
    edit = *h6_setup();
    name_edit(h6_setup_name()[0] ? h6_setup_name() : "Workbench");
    saved = edit;
    list_configs(edit_name);
    load_chosen();
    setup_asking = stick_needs_setup();
    if (!setup_asking)
        say_note(h6_setup_error());
}


static int stick_rw(uint32_t lba, uint32_t n, void *data, int write)
{
    menu_wrote |= write;
    return usb_h6_disk(lba, n, data, write);
}

/* a file of baremetal/configs: 0, or -1 with why in note_line */
static int write_file(const char *name, const char *suffix, const char *text, int length)
{
    char path[sizeof "baremetal/configs/" + H6_CONFIG_NAME_MAX + 4];
    int n = 0;

    for (const char *p = "baremetal/configs/"; *p; p++)
        path[n++] = *p;
    while (*name)
        path[n++] = *name++;
    while (*suffix)
        path[n++] = *suffix++;
    path[n] = 0;
    if (h6_write_file(stick_rw, path, text, (uint32_t)length, note_line, sizeof note_line))
        return -1;
    if (usb_h6_disk_flush()) {
        say_note("the stick did not take the flush");
        return -1;
    }
    return 0;
}

/* the settings on the screen into NAME.cfg: 0, or -1 */
static int running_machine(void)
{
    return !h6_setup_active() || running(edit_name);
}

static int cd_failed;                   /* apply_disks() could not change the disc */

/* put into the drives what the saved settings name, where that differs from what is in them */
static void apply_disks(void)
{
    static char path[H6_CONFIG_PATH_MAX + 1];

    if (!running_machine() || !usb_h6_disk_sectors())
        return;
    disk_kept = 0;
    /* the files that are leaving let go of first, so that one can move from a drive to another and stay writable */
    for (int d = 0; d < units; d++) {
        const char *want = disk_of(&edit, d);
        if (same_text(want, in_path[d]))
            continue;
        if (want[0])
            h6_floppy_release(d);
        else
            eject(d);
    }
    for (int d = 0; d < units; d++) {
        const char *want = disk_of(&edit, d);
        share_entry_t file;
        if (!want[0] || same_text(want, in_path[d]))
            continue;
        for (int i = 0; i <= H6_CONFIG_PATH_MAX; i++)
            if (!(path[i] = want[i]))
                break;
        int r = path[0] && !share_open(raw_read) && h6_config_file(path, &file) == 1 ? insert(d, &file, 0) : -1;
        if (!r) {
            /* insert() takes it to be from floppies/: keep the path the settings have */
            for (int i = 0; i <= H6_CONFIG_PATH_MAX; i++)
                if (!(in_path[d][i] = path[i]))
                    break;
        } else if (r != -2) {
            eject(d);
        }
    }
    /* what stayed is what the settings show, so that its Eject button is still there for the second time */
    for (int d = 0; d < units; d++) {
        char *to = disk_of(&edit, d);
        if (disk_kept & 1 << d) {
            for (int i = 0; i <= H6_CONFIG_PATH_MAX; i++)
                if (!(to[i] = in_path[d][i]))
                    break;
            kept(d);                    /* said last */
        }
    }
    int r = same_text(edit.cd, h6_menu_cd()) ? 0 : cd_put(edit.cd);
    if (r < 0) {
        utf8_same(edit.cd, h6_menu_cd());
        say_note("that CD image cannot be read");
    } else if (r) {
        say_note("Saved. The CD drive is there at the next start.");
    }
    cd_failed = r < 0;
}

/* does the running Amiga go on with something else than was saved? Disks and drive sounds are put in at once; the rest is
 * taken by Restart, and not by the Amiga's own reset */
static int waits_for_restart(void)
{
    static h6_config_t as_runs;

    if (!running(edit_name))
        return 0;
    as_runs = *h6_setup();
    for (int d = 0; d < 4; d++)
        utf8_same(disk_of(&as_runs, d), disk_of(&saved, d));
    utf8_same(as_runs.cd, saved.cd);
    as_runs.floppyclick = saved.floppyclick;
    as_runs.hardsound = saved.hardsound;
    return !h6_config_same(&as_runs, &saved);
}

static int save(void)
{
    static char text[H6_CONFIG_FILE_MAX + 1];

    note_line[0] = 0;
    if (!usb_h6_disk_sectors() || share_open(raw_read)) {
        say_note("there is no stick");
        return -1;
    }
    if (h6_config_validate(&edit, 0, note_line, sizeof note_line))
        return -1;
    int length = h6_config_format(&edit, text, sizeof text);
    if (length < 0) {
        say_note("these settings cannot be written to a file");
        return -1;
    }
    if (write_file(edit_name, ".cfg", text, length))
        return -1;
    saved = edit;
    on_stick = 1;
    list_configs(edit_name);
    say_note(waits_for_restart() ? "Saved. Restart applies it; Ctrl-Amiga-Amiga does not." : "Saved.");
    if (settings) {
        apply_disks();
        if (running_machine())
            h6_audio_sounds(edit.floppyclick, edit.hardsound);
    }
    return 0;
}

static int delete_file(const char *name, const char *suffix);

static void save_default(void)
{
    static char text[2 * H6_CONFIG_NAME_MAX + 16];

    if (!usb_h6_disk_sectors() || share_open(raw_read)) {
        say_note("there is no stick");
        return;
    }
    if (same_text(edit_name, default_name)) {
        if (!delete_file("default.txt", "")) {
            list_configs(edit_name);
            say_note("No default: the machine will wait at this screen.");
        }
        return;
    }
    int length = h6_config_format_default(edit_name, text, sizeof text);
    if (length < 0)
        say_note("that name cannot be the default");
    else if (!write_file("default.txt", "", text, length)) {
        list_configs(edit_name);
        say_note("This is what the machine starts with now.");
    }
}

static int delete_file(const char *name, const char *suffix)
{
    char path[sizeof "baremetal/configs/" + H6_CONFIG_NAME_MAX + 4];
    int n = 0;

    for (const char *p = "baremetal/configs/"; *p; p++)
        path[n++] = *p;
    while (*name)
        path[n++] = *name++;
    while (*suffix)
        path[n++] = *suffix++;
    path[n] = 0;
    if (h6_delete_file(stick_rw, path, note_line, sizeof note_line))
        return -1;
    if (usb_h6_disk_flush()) {
        say_note("the stick did not take the flush");
        return -1;
    }
    return 0;
}

/* the marked configuration off the stick; a default.txt that named it goes first, so it never names nothing */
static void delete_chosen(void)
{
    if (!config_count || !usb_h6_disk_sectors() || share_open(raw_read))
        return;
    note_line[0] = 0;
    if (same_text(configs[config_chosen], default_name) && delete_file("default.txt", ""))
        return;
    if (delete_file(configs[config_chosen], ".cfg"))
        return;
    int was = config_chosen;
    list_configs("");
    config_chosen = was < config_count ? was : config_count ? config_count - 1 : 0;
    if (config_count)
        load_chosen();
    else
        on_stick = 0;
    say_note("Deleted.");
}

/* "NAME.cfg" or its path below the stick's root */
static void config_path(char *path, const char *prefix, const char *name)
{
    int n = 0;

    while (*prefix)
        path[n++] = *prefix++;
    while (*name)
        path[n++] = *name++;
    for (const char *p = ".cfg"; *p; p++)
        path[n++] = *p;
    path[n] = 0;
}

static void rename_chosen(void)
{
    static char path[sizeof "baremetal/configs/" + H6_CONFIG_NAME_MAX + 4];
    static char file[H6_CONFIG_NAME_MAX + 5], was[H6_CONFIG_NAME_MAX + 1];
    static char text[2 * H6_CONFIG_NAME_MAX + 16];

    if (!config_count || !usb_h6_disk_sectors() || share_open(raw_read))
        return;
    for (int i = 0; i <= H6_CONFIG_NAME_MAX; i++)
        was[i] = configs[config_chosen][i];
    config_path(path, "baremetal/configs/", was);
    config_path(file, "", typed);
    if (h6_rename_file(stick_rw, path, file, note_line, sizeof note_line))
        return;
    if (usb_h6_disk_flush()) {
        say_note("the stick did not take the flush");
        return;
    }
    if (running(was))
        h6_setup_renamed(typed);
    if (same_text(was, default_name)) {
        int length = h6_config_format_default(typed, text, sizeof text);
        if (length < 0 || write_file("default.txt", "", text, length))
            return;
    }
    name_edit(typed);
    list_configs(edit_name);
    load_chosen();
    say_note("Renamed.");
}

/* the typed name has been accepted: rename, copy the marked one, or make a new one */
static void named(int what)
{
    for (int i = 0; i < config_count; i++) {
        const char *a = configs[i], *b = typed;
        while (*a && lower((uint8_t)*a) == lower((uint8_t)*b))
            a++, b++;
        if (!*a && !*b) {
            say_note("there is one with that name already");
            return;
        }
    }
    if (!usb_h6_disk_sectors() || share_open(raw_read)) {
        say_note("there is no stick");
        return;
    }
    if (what == NAME_RENAME) {
        rename_chosen();
        return;
    }
    if (what == NAME_NEW) {
        h6_config_defaults(&edit);
        scan_choices();
        /* the first that it can start from, or else the first */
        for (int i = 0; i < roms.count; i++) {
            char err[H6_CONFIG_ERR_MAX];
            cycle(edit.kickstart, &roms, 1, 0);
            if (!h6_config_validate(&edit, 1, err, sizeof err))
                break;
            if (i == roms.count - 1)
                cycle(edit.kickstart, &roms, 1, 0);
        }
    } else {
        edit = saved;
    }
    name_edit(typed);
    if (save()) {
        load_chosen();                  /* leave the screen on one that exists */
        return;
    }
    if (what == NAME_NEW)
        open_settings();
}

void h6_floppy_boot(void)
{
    share_entry_t root, file;

    if (!usb_h6_disk_sectors() || share_open(raw_read))
        return;
    share_root(&root);
    if (share_lookup(&root, "baremetal/df0.adf", &file) == 1 && !file.directory)
        insert(0, &file, 1);
    if (share_lookup(&root, "baremetal/df1.adf", &file) == 1 && !file.directory)
        insert(1, &file, 1);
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

#define SPLASH_W    520
#define SPLASH_X    ((TV_W - SPLASH_W) / 2)
#define SPLASH_Y    300

void h6_menu_splash(volatile uint32_t *tv, const char *step, int percent)
{
    static int there, done;
    static const char name[] = "BareMetal1200";

    if (percent <= 0) {
        fill(tv, 0, 0, TV_W, TV_H, 0);
        there = 0;
        return;
    }
    if (!there) {
        fill(tv, 0, 0, TV_W, TV_H, 0);
        text(tv, (TV_W - width(name, 1)) / 2, SPLASH_Y, SPLASH_W, name, 1, INK, 0);
        fill(tv, SPLASH_X, SPLASH_Y + 50, SPLASH_W, 8, PANEL);
        there = 1;
        done = 0;
    }
    if (percent > 100)
        percent = 100;
    if (percent > done) {
        int from = SPLASH_W * done / 100, to = SPLASH_W * percent / 100;
        fill(tv, SPLASH_X + from, SPLASH_Y + 50, to - from, 8, ACCENT);
        done = percent;
    }
    if (step) {
        fill(tv, SPLASH_X, SPLASH_Y + 76, SPLASH_W, GUI_HIGH, 0);
        text(tv, (TV_W - width(step, 0)) / 2, SPLASH_Y + 76, SPLASH_W, step, 0, FAINT, 0);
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

static const char *const cpu_names[] = { "full speed", "apx A1200 (14 MHz)", "apx A500 (7 MHz)" };
static const char *const type_names[] = { "A1200 68040+JIT" };
static const char *const chipmem_names[] = { "512 KB", "1 MB", "2 MB" };
static const char *const mem_names[] = { "none", "1 MB", "2 MB", "4 MB", "8 MB", "16 MB", "32 MB", "64 MB", "128 MB" };
static const char *const rtgmem_names[] = { "4 MB", "8 MB", "16 MB" };
static const char *const access_names[] = { "read and write", "read only" };
static const char *const speed_names[] = { "1x, as a real drive", "2x", "4x", "8x" };

/* a setting's value as the screen can show it */
static const char *value_of(int setting)
{
    static char shown[NAME_MOST * 2];
    const char *value = "";
    int n = 0;

    if (setting == SET_VIDEO)
        return edit.ntsc ? "NTSC, 60 Hz" : "PAL, 50 Hz";
    if (is_port(setting))
        return port_names[setting == SET_PORT0 ? edit.port0 : edit.port1];
    if (setting == SET_DRIVES)
        return edit.floppydrives == 4 ? "4" : edit.floppydrives == 3 ? "3" : edit.floppydrives == 2 ? "2" : "1";
    if (setting == SET_CPU)
        return cpu_names[edit.cpuspeed];
    if (setting == SET_TYPE)
        return type_names[0];
    if (setting == SET_CHIPMEM)
        return chipmem_names[edit.chipmem / 1024];
    if (setting == SET_Z3MEM)
        return mem_names[mem_step(edit.z3mem)];
    if (setting == SET_RTGMEM)
        return rtgmem_names[edit.rtgmem / 8];
    if (setting == SET_SPEED)
        return speed_names[speed_step(edit.floppyspeed)];
    if (files_of(setting))
        value = path_of(setting);

    if (setting == SET_GRAPHICS)
        return edit.graphicscard ? "uaegfx" : "off";
    if (is_access(setting))
        return access_names[!setting_off(setting) && *access_of(setting)];
    if (setting == SET_NETWORK)
        return edit.network ? "on" : "off";
    if (setting == SET_FASTMEM)
        return mem_names[mem_step(edit.fastmem)];
    if (setting == SET_STEREO) {
        int v = edit.stereo;
        if (v >= 100)
            shown[n++] = '1';
        if (v >= 10)
            shown[n++] = (char)('0' + v / 10 % 10);
        shown[n++] = (char)('0' + v % 10);
        shown[n++] = '%';
    } else {
        /* the screen's letters are ASCII */
        for (const uint8_t *s = (const uint8_t *)value; *s && n < (int)sizeof shown - 1; s++)
            if ((*s & 0xc0) != 0x80)
                shown[n++] = *s < 0x80 ? (char)*s : '?';
    }
    shown[n] = 0;
    return shown;
}

/* the labels of the settings */
static const char *const labels[SETTINGS] = {
    "Kickstart", "Device 0", "Device 1", "Floppy drives", "DF0", "DF1", "DF2", "DF3", "Video", "Graphics card",
    "Fast memory", "Stereo", "Floppy click", "Disk sounds", "Amiga port 1", "Amiga port 2", "CPU speed", "Network", "Extended ROM", "Floppy speed", "CD0",
    "Amiga type", "RTG memory", "Chip memory", "Z3 memory", "", ""     /* whether a device can be written: beside it */
};

/* a box that shows what will be settable one day */
static void off_row(volatile uint32_t *tv, int x, int y, int w, const char *label, const char *value)
{
    text(tv, x, y + 5, 170, label, 0, FAINT, PANEL);
    box(tv, x + 180, y, w - 180, 30, PANEL, 1);
    text(tv, x + 190, y + 5, w - 200, value, 0, FAINT, PANEL);
}

/* a button of the Wi-Fi row: faint, with nothing to click, while it cannot be chosen */
static void row_button(volatile uint32_t *tv, int x, int y, int w, const char *label, int which)
{
    if (!row_off(which)) {
        button(tv, x, y, w, label, machine_cursor == which, MACHINE, which);
        return;
    }
    box(tv, x, y, w, 30, PANEL, 0);
    text(tv, x + (w - width(label, 1)) / 2, y + (30 - GUI_HIGH) / 2, w - 8, label, 1, FAINT, PANEL);
}

/* a row of the Network page that only tells: its label as bright as the typed fields' beside it */
static void told_row(volatile uint32_t *tv, int x, int y, int w, const char *label, const char *value, int greyed)
{
    off_row(tv, x, y, w, label, value);
    if (!greyed)
        text(tv, x, y + 5, 170, label, 0, INK, PANEL);
}

/* the rows of the Settings window: from one to the next, a row's height, and where the first is */
#define ROW_STEP    40
#define ROW_HIGH    30
#define ROW_FIRST   48

/* a setting's label and box, across: the whole width, or half of it */
static void row_across(int i, int right, int right_w, int *label, int *x, int *w)
{
    int side = side_of(detail, i), half = right_w / 2 - 24;

    *label = right + 16 + (side == RIGHT_HALF ? half + 16 : 0);
    *x = side == RIGHT_HALF ? *label + 130 : right + (side == LEFT_HALF && detail == TAB_SYSTEM ? 146 : 176);
    *w = side == WHOLE ? right_w - 192 : *label + half - *x;
    int part = part_of(detail, i), end = 170;
    if (part == MOST_OF_IT) {
        *x = right + 176;
        *w = right_w - 192 - end - 8;
    } else if (part == ITS_END) {
        *label = *x = right + right_w - 16 - end;
        *w = end;
    }
}

/* the Settings window, over the list */
static void draw_drop(volatile uint32_t *tv, int right, int right_w, int top)
{
    /* a list that is down, over the rows below its own; a click anywhere else shuts it */
    if (drop >= 0) {
        const choices_t *from = files_of(drop);
        int n = options(drop), rows = n < drop_rows() ? n : drop_rows(), row = 0;
        for (int i = 0; i < rows_of(detail); i++)
            if (detail_rows[detail][i] == drop)
                row = i;
        int label_x, x, w, at = top + ROW_FIRST + line_of(detail, row) * ROW_STEP + ROW_HIGH;
        row_across(row, right, right_w, &label_x, &x, &w);
        if (from && w < 520) {                      /* files' names want more room than half a line has */
            w = 520;
            x = x + w > right + right_w - 16 ? right + right_w - 16 - w : x;
        }

        if (at + rows * ROW_H + 8 > TV_H - 8)
            at -= rows * ROW_H + 8 + 30;            /* no room below: open upwards */
        spot_count = 0;
        spot(0, 0, TV_W, TV_H, SHUT, 0);
        if (picked(drop)) {                         /* a picker of its own, in the middle */
            static const char *const titles[DRIVES] = { "Disk for DF0", "Disk for DF1", "Disk for DF2", "Disk for DF3" };
            w = 640;
            x = (TV_W - w) / 2;
            at = (TV_H - PICK_ROWS * ROW_H - 8) / 2 + 20;
            box(tv, x, at - 40, w, PICK_ROWS * ROW_H + 48, PANEL, 0);
            text(tv, x + 14, at - 31, 300, is_disk(drop) ? titles[drop - SET_DF0] : drop == SET_HARDDRIVE ? "Device 0" :
                 drop == SET_HARDDRIVE1 ? "Device 1" : "CD for CD0", 1, INK, PANEL);
            text(tv, x + 180, at - 31, 400, pick_dir, 0, FAINT, PANEL);
            button(tv, x + w - 38, at - 34, 32, "X", 0, SHUT, 0);
            box(tv, x, at, w, PICK_ROWS * ROW_H + 8, TITLE, 0);
        } else {
            box(tv, x, at, w, rows * ROW_H + 8, TITLE, 0);
        }
        for (int i = 0; i < rows; i++) {
            int option = drop_top + i;
            uint32_t face = option == drop_at ? ACCENT : TITLE;
            char label[NAME_MOST * 2];
            const char *value = "none";
            int k = 0;

            if (picked(drop)) {
                item_name(option, label, sizeof label);
                value = label;
            } else if (from && option < from->count) {
                const char *shown = from->path[option];
                for (const uint8_t *c = (const uint8_t *)shown; *c && k < (int)sizeof label - 1; c++)
                    if ((*c & 0xc0) != 0x80)
                        label[k++] = *c < 0x80 ? (char)*c : '?';
                label[k] = 0;
                value = label;
            } else if (drop == SET_STEREO) {
                static const char *const names[] = { "100%", "75%", "50%", "25%", "0% (mono)" };
                value = names[option];
            } else if (is_port(drop)) {
                value = port_names[option];
            } else if (drop == SET_DRIVES) {
                value = option == 3 ? "4" : option == 2 ? "3" : option == 1 ? "2" : "1";
            } else if (drop == SET_CPU) {
                value = cpu_names[option];
            } else if (drop == SET_TYPE) {
                value = type_names[option];
            } else if (drop == SET_CHIPMEM) {
                value = chipmem_names[option];
            } else if (drop == SET_Z3MEM) {
                value = mem_names[option == Z3_OFFERED ? mem_step(edit.z3mem) : option ? option + 4 : 0];
            } else if (drop == SET_RTGMEM) {
                value = rtgmem_names[option];
            } else if (drop == SET_SPEED) {
                value = speed_names[option];
            } else if (drop == SET_VIDEO) {
                value = option ? "NTSC, 60 Hz" : "PAL, 50 Hz";
            } else if (drop == SET_GRAPHICS) {
                value = option ? "off" : "uaegfx";
            } else if (drop == SET_NETWORK) {
                value = option ? "off" : "on";
            } else if (is_access(drop)) {
                value = access_names[option];
            } else if (drop == SET_FASTMEM) {
                value = mem_names[option];
            }
            fill(tv, x + 4, at + 4 + i * ROW_H, w - 8, ROW_H, face);
            text(tv, x + 10, at + 4 + i * ROW_H, w - (n > rows ? 56 : 16), value, 0, INK, face);
            spot(x + 4, at + 4 + i * ROW_H, w - (n > rows ? 40 : 8), ROW_H, OPTION, option);
        }
        if (n > rows) {
            button(tv, x + w - 34, at + 4, 30, "^", 0, SCROLL, -1);
            button(tv, x + w - 34, at + rows * ROW_H - 26, 30, "v", 0, SCROLL, 1);
        }
    }
}

static void draw_settings(volatile uint32_t *tv)
{
    int right = DLG_X + 24, right_w = DLG_W - 48, top = DLG_Y + TITLE_H + 12;
    int rows = rows_of(detail), y = top, first;

    spot_count = 0;                     /* nothing behind it can be clicked */
    fill(tv, DLG_X + 10, DLG_Y + 10, DLG_W, DLG_H, 0);
    box(tv, DLG_X, DLG_Y, DLG_W, DLG_H, PANEL, 0);
    fill(tv, DLG_X + 2, DLG_Y + 2, DLG_W - 4, TITLE_H - 2, TITLE);
    fill(tv, DLG_X + 2, DLG_Y + TITLE_H, DLG_W - 4, 2, ACCENT);
    text(tv, DLG_X + 18, DLG_Y + 11, 130, "Settings for", 0, FAINT, TITLE);
    text(tv, DLG_X + 150, DLG_Y + 11, DLG_W - 220, edit_name, 1, INK, TITLE);
    button(tv, DLG_X + DLG_W - 42, DLG_Y + 6, 32, "X", 0, CANCEL, 0);

    fill(tv, right, y, right_w, 30, TITLE);
    for (int i = 0; i < DETAILS; i++) {
        uint32_t face = detail != i ? TITLE : cursor < 0 ? ACCENT : FIELD;
        fill(tv, right + i * 130, y, 130, 30, face);
        if (detail == i)
            fill(tv, right + i * 130, y, 130, 3, ACCENT);
        text(tv, right + i * 130 + (130 - width(detail_names[i], 1)) / 2, y + 5, 120, detail_names[i], 1,
             detail == i ? INK : FAINT, face);
        spot(right + i * 130, y, 130, 30, SECTION, i);
    }
    box(tv, right, y + 30, right_w, 342, FIELD, 1);
    first = y + ROW_FIRST;
    for (int i = 0; i < rows; i++) {
        int setting = detail_rows[detail][i], label_x, x, w;
        y = first + line_of(detail, i) * ROW_STEP;
        row_across(i, right, right_w, &label_x, &x, &w);
        uint32_t face = cursor == i + 1 ? ACCENT : PANEL;
        if (is_slider(setting)) {
            int v = setting == SET_CLICK ? edit.floppyclick : edit.hardsound;
            int tx = right + 186, tw = right_w - 280, n = 0;
            char shown[6];
            slide_x = tx;
            slide_w = tw;
            text(tv, right + 16, y + 5, 150, labels[setting], 0, FAINT, FIELD);
            box(tv, right + 176, y, right_w - 192, 30, face, 1);
            fill(tv, tx, y + 13, tw, 4, FAINT);
            fill(tv, tx, y + 13, tw * v / 100, 4, INK);
            box(tv, tx + tw * v / 100 - 6, y + 4, 12, 22, FACE, 0);
            if (!v) {
                shown[n++] = 'o';
                shown[n++] = 'f';
                shown[n++] = 'f';
            } else {
                if (v >= 100)
                    shown[n++] = '1';
                if (v >= 10)
                    shown[n++] = (char)('0' + v / 10 % 10);
                shown[n++] = (char)('0' + v % 10);
                shown[n++] = '%';
            }
            shown[n] = 0;
            text(tv, right + right_w - 76, y + 5, 60, shown, 0, INK, face);
            spot(right + 176, y, right_w - 192, 30, SLIDER, i);
            continue;
        }
        text(tv, label_x, y + 5, x - label_x - 4, labels[setting], 0, FAINT, FIELD);
        const char *value = value_of(setting);
        int off = !value[0] || setting_off(setting);
        box(tv, x, y, w, ROW_HIGH, face, 1);
        text(tv, x + 10, y + 5, w - (picked(setting) ? 48 : 36), value[0] ? value : "none", 0, off ? FAINT : INK, face);
        text(tv, x + w - 24, y + 5, 22, picked(setting) ? "..." : "v", 1, off && value[0] ? FAINT : INK, face);
        spot(x, y, w, ROW_HIGH, ROW, i);
    }
    y = first + lines_of(detail) * ROW_STEP;
    if (detail == TAB_NETWORK) {
        char status[96];
        network_status(status);
        text(tv, right + 16, y + 8, right_w - 32, "On gives Amiga programs the network, through bsdsocket.library.", 0, FAINT, FIELD);
        text(tv, right + 16, y + 34, right_w - 32, status, 0, FAINT, FIELD);
    }

    y = top + 30 + 330 + 8;
    if (note_line[0])
        text(tv, right, y, right_w, note_line, 0, INK, PANEL);
    y = DLG_Y + DLG_H - 46;
    button(tv, right + right_w - 340, y, 100, "OK", cursor == rows + 1, OK, 0);
    button(tv, right + right_w - 228, y, 110, "Cancel", cursor == rows + 2, CANCEL, 0);
    button(tv, right + right_w - 106, y, 106, "Apply", cursor == rows + 3, SAVE, 0);
    if (running(edit_name))
        text(tv, right, y + 6, right_w - 360, "Running: disks change on OK, the rest at the next start", 0, FAINT, PANEL);

    draw_drop(tv, right, right_w, top);
}

static int next_disk(const char *path, char *out);
static int strip_shown(void);

/* the running Amiga's floppy drives, below the list: a disk goes in or out at once */
/* the running one has the drives it started with; another, those its settings give it */
static int drive_rows(void)
{
    return strip_shown() ? units : edit.floppydrives;
}

static int drives_offered(void)
{
    return config_count && usb_h6_disk_sectors();
}

/* what a row of the strip names: a floppy drive's disk, or the CD */
#define QUICK_CD    DRIVES
static char *quick_of(int which)
{
    return which == QUICK_CD ? edit.cd : disk_of(&edit, which);
}

/* the chosen configuration's name, and beside it what decides what runs on it: the Kickstart's file alone, the processor's
 * speed, the memory there is and the video */
static void draw_name(volatile uint32_t *tv, int x, int y, int w)
{
    static const char *const speeds[] = { "full speed", "A1200 speed", "A500 speed" };
    const char *path = value_of(SET_KICKSTART), *file = path;
    char beside[H6_CONFIG_PATH_MAX + 100] = "(";
    int room = sizeof beside;

    for (const char *c = path; *c; c++)
        if (*c == '/')
            file = c + 1;
    put_text(beside, room, file[0] ? file : "no Kickstart");
    put_text(beside, room, ", ");
    put_text(beside, room, speeds[edit.cpuspeed]);
    put_text(beside, room, ", ");
    put_text(beside, room, value_of(SET_CHIPMEM));
    put_text(beside, room, " chip");
    if (edit.fastmem) {
        put_text(beside, room, ", ");
        put_text(beside, room, value_of(SET_FASTMEM));
        put_text(beside, room, " fast");
    }
    if (edit.z3mem) {
        put_text(beside, room, ", ");
        put_text(beside, room, value_of(SET_Z3MEM));
        put_text(beside, room, " Z3");
    }
    if (edit.graphicscard) {
        put_text(beside, room, ", RTG ");
        put_text(beside, room, value_of(SET_RTGMEM));
    }
    put_text(beside, room, edit.ntsc ? ", NTSC)" : ", PAL)");
    text(tv, x, y, w, edit_name, 1, INK, FIELD);
    int past = width(edit_name, 1) + 10;
    if (past < w)
        text(tv, x + past, y, w - past, beside, 0, FAINT, FIELD);
}

/* one of the details under it */
static void draw_detail(volatile uint32_t *tv, int x, int y, int w, int setting)
{
    const char *value = value_of(setting);

    text(tv, x, y, 140, setting == SET_NETWORK ? "Net" : labels[setting], 0, FAINT, FIELD);
    text(tv, x + 148, y, w - 148, value[0] ? value : "none", 0, value[0] ? INK : FAINT, FIELD);
    if (setting == SET_HARDDRIVE || setting == SET_HARDDRIVE1) {
        int access = setting == SET_HARDDRIVE ? SET_ACCESS : SET_ACCESS1, past = 148 + width(value, 0) + 10;
        if (!setting_off(access) && *access_of(access) && past < w)
            text(tv, x + past, y, w - past, "(read only)", 0, FAINT, FIELD);
    }
}

static void draw_drives(volatile uint32_t *tv, int x, int y, int w)
{
    char next[H6_CONFIG_PATH_MAX + 1];
    int rows = drive_rows();

    /* the chosen configuration's details, then its drives */
    static const uint8_t shown[] = { SET_HARDDRIVE, SET_HARDDRIVE1, SET_NETWORK };
    draw_name(tv, x + 12, y + 6, w - 24);
    for (int i = 0; i < (int)sizeof shown; i++)
        draw_detail(tv, x + 12, y + 32 + i * 20, w - 24, shown[i]);
    if (!rows)
        text(tv, x + 12, y + 100, w - 24, "No floppy drives: Settings gives it some", 0, FAINT, FIELD);
    /* the CD after them, where there is room for it: with four floppy drives it is only in Settings */
    for (int line = 0; line < (rows ? rows + (rows < DRIVES) : 0); line++) {
        int d = line < rows ? line : QUICK_CD;
        const char *path = quick_of(d);
        int at = y + 96 + line * 34, n = 0;
        char label[4] = { 'D', 'F', (char)('0' + d), 0 }, name[NAME_MOST * 2];

        if (d == QUICK_CD)
            label[0] = 'C', label[1] = 'D', label[2] = '0';
        if (inside(path, "floppies/"))
            path += 9;
        else if (inside(path, "cdroms/"))
            path += 7;
        for (const uint8_t *c = (const uint8_t *)path; *c && n < (int)sizeof name - 1; c++)
            if ((*c & 0xc0) != 0x80)
                name[n++] = *c < 0x80 ? (char)*c : '?';
        name[n] = 0;
        text(tv, x + 12, at + 5, 40, label, 0, INK, FIELD);
        box(tv, x + 60, at, w - 348, 30, PANEL, 1);
        text(tv, x + 70, at + 5, w - 368, n ? name : "none", 0, n ? INK : FAINT, PANEL);
        button(tv, x + w - 280, at, 48, "...", 0, QUICK_PICK, d);
        if (n)
            button(tv, x + w - 224, at, 80, "Eject", 0, QUICK_EJECT, d);
        if (d != QUICK_CD && next_disk(disk_of(&edit, d), next))
            button(tv, x + w - 136, at, 124, "Next disk", 0, QUICK_NEXT, d);
    }
}

/* a configuration's settings in a few lines, below the list */
static void draw_summary(volatile uint32_t *tv, int x, int y, int w)
{
    static const uint8_t shown[] = { SET_HARDDRIVE, SET_HARDDRIVE1, SET_NETWORK, SET_DRIVES, SET_DF0 };

    draw_name(tv, x + 12, y + 10, w - 24);
    for (int i = 0; i < (int)sizeof shown; i++)
        draw_detail(tv, x + 12, y + 38 + i * 22, w - 24, shown[i]);
}

/* the Configurations screen: the list with the marked one's settings below, and the actions on the right */
/* the text cursor of the name box on show: drawn by itself, so that blinking does not redraw the screen */
static int caret_x, caret_y;            /* caret_x 0: no name box */

static void caret_at(int x, int y)
{
    caret_x = x;
    caret_y = y;
}

static int caret_lit(void)
{
    uint64_t now, hz;

    ticks(&now, &hz);
    return !(now / (hz / 2) & 1);          /* half a second each way */
}

static void draw_configs(volatile uint32_t *tv)
{
    static const char *const actions[ACTIONS] = {
        "Start", "Stop", "Settings...", "Make default", "Duplicate...", "Rename...", "Delete...", "New..."
    };
    int top_y = BOX_Y + TITLE_H + 50;
    int foot = BOX_Y + BOX_H - 34;
    int left = BOX_X + 24, left_w = BOX_W - SIDE_W - 60;
    int side = left + left_w + 12;
    int first = config_chosen < TABLE_ROWS ? 0 : config_chosen - TABLE_ROWS + 1;

    box(tv, left, top_y, left_w, 30 + TABLE_ROWS * ROW_H + 8, FIELD, 1);
    fill(tv, left + 2, top_y + 2, left_w - 4, 26, TITLE);
    text(tv, left + 36, top_y + 4, 200, "Name", 0, FAINT, TITLE);
    text(tv, left + left_w - 300, top_y + 4, 100, "State", 0, FAINT, TITLE);
    text(tv, left + left_w - 140, top_y + 4, 120, "Power-on", 0, FAINT, TITLE);
    for (int i = 0; i < TABLE_ROWS && first + i < config_count; i++) {
        int at = top_y + 32 + i * ROW_H;
        const char *name = configs[first + i];
        uint32_t face = first + i == config_chosen ? (cursor ? FACE : ACCENT) : FIELD;
        fill(tv, left + 4, at, left_w - 8, ROW_H, face);
        text(tv, left + 36, at, left_w - 350, name, 0, INK, face);
        text(tv, left + left_w - 300, at, 100, running(name) ? "Running" : "Off", 0, running(name) ? INK : FAINT, face);
        if (same_text(name, default_name))
            text(tv, left + left_w - 140, at, 60, "yes", 0, INK, face);
        spot(left + 4, at, left_w - 8, ROW_H, CONFIG, first + i);
    }
    if (!usb_h6_disk_sectors())
        text(tv, left + 36, top_y + 32, left_w - 60, "Plug in a USB drive to add or change these", 0, FAINT, FIELD);
    else if (!config_count)
        text(tv, left + 36, top_y + 32, left_w - 60, "No configurations yet: New makes the first", 0, FAINT, FIELD);

    int below = top_y + 30 + TABLE_ROWS * ROW_H + 20;
    box(tv, left, below, left_w, foot - below - 10, FIELD, 1);
    if (config_count)
        (drives_offered() ? draw_drives : draw_summary)(tv, left, below, left_w);

    for (int i = 0; i < ACTIONS; i++) {
        const char *label = i == ACT_START && config_count && running(edit_name) ? "Restart" :
                            i == ACT_DEFAULT && config_count && same_text(edit_name, default_name) ? "Clear default" : actions[i];
        int at = top_y + i * 40 + (i >= ACT_NEW ? 24 : 0);
        if (can(i)) {
            button(tv, side, at, SIDE_W, label, cursor == i + 1, ACTION, i);
        } else {                        /* flat and faint, and not to be clicked */
            box(tv, side, at, SIDE_W, 30, PANEL, 1);
            text(tv, side + (SIDE_W - width(label, 1)) / 2, at + 5, SIDE_W - 10, label, 1, FAINT, PANEL);
        }
    }
    if (leaving)
        text(tv, left, foot, FOOT_W, "Leaving for trapdoor, as soon as the stick is at rest...", 0, INK, PANEL);
    else if (note_line[0] && !settings)
        text(tv, left, foot, FOOT_W, note_line, 0, INK, PANEL);
    else if (cp_note[0] && !settings)
        text(tv, left, foot, FOOT_W, cp_note, 0, INK, PANEL);
    else
        text(tv, left, foot, FOOT_W, strip_shown() ? "0 to 3 change a floppy; Return opens Settings; hold the side button to exit to trapdoor" :
             drives_offered() ? "Up and Down pick, Right to the actions, 0 to 3 change a floppy, Return opens Settings" :
             "Up and Down pick, Right to the actions, Return opens Settings, Tab next page",
             0, FAINT, PANEL);

    if (settings)
        draw_settings(tv);
    else if (drop >= 0)
        draw_drop(tv, 0, 192, 0);

    /* a question in the middle, and then nothing else can be clicked */
    if (naming || asking || setup_asking) {
        int x = TV_W / 2 - 260, at = TV_H / 2 - 80;
        spot_count = 0;
        box(tv, x, at, 520, 160, PANEL, 0);
        fill(tv, x + 2, at + 2, 516, 3, ACCENT);
        if (naming) {
            text(tv, x + 20, at + 20, 480, naming == NAME_RENAME ? "New name" : naming == NAME_COPY ? "Name of the copy" :
                 "Name of the new configuration", 1, INK, PANEL);
            box(tv, x + 20, at + 56, 480, 32, FIELD, 1);
            text(tv, x + (typed_length ? 30 : 38), at + 62, 460, typed_length ? typed : "type, then Return", 0, typed_length ? INK : FAINT,
                 FIELD);
            caret_at(x + 30 + (typed_length ? width(typed, 0) + 1 : 0), at + 62);
            button(tv, x + 250, at + 110, 120, "OK", 1, YES, 0);
        } else if (setup_asking) {
            text(tv, x + 20, at + 20, 480, "Set up this stick for BareMetal1200?", 1, INK, PANEL);
            text(tv, x + 20, at + 62, 480, "Makes the folders that go inside it.", 0, INK, PANEL);
            button(tv, x + 250, at + 110, 120, "Set up", 1, YES, 0);
        } else {
            text(tv, x + 20, at + 20, 480, "Delete this configuration?", 1, INK, PANEL);
            text(tv, x + 20, at + 62, 480, configs[config_chosen], 0, INK, PANEL);
            button(tv, x + 250, at + 110, 120, "Delete", 1, YES, 0);
        }
        button(tv, x + 380, at + 110, 120, "Cancel", 0, NO, 0);
    }
}

static void put_number(char *to, int room, uint32_t v)
{
    char digits[11];
    int i = sizeof digits - 1;

    digits[i] = 0;
    do
        digits[--i] = (char)('0' + v % 10);
    while (v /= 10);
    put_text(to, room, digits + i);
}

/* a drive's checkpoint in a line */
static void cp_line(char *to, int room, const h6_cp_info_t *cp)
{
    to[0] = 0;
    if (cp->state == H6_CP_UNUSABLE) {
        put_text(to, room, "Checkpoint not usable, so the drive is not attached: ");
        put_text(to, room, cp->why);
        put_text(to, room, ".");
    } else if (cp->state == H6_CP_MERGING) {
        put_text(to, room, "A merge is unfinished: Merge finishes it.");
    } else {
        put_text(to, room, "Checkpoint: ");
        put_number(to, room, cp->percent);
        put_text(to, room, "% of ");
        put_number(to, room, cp->mb);
        put_text(to, room, cp->percent >= H6_CP_WARN ? " MB used. NEARLY FULL: merge or revert soon." : " MB used.");
    }
}

/* what the drives of the settings shown have beside them */
static void cp_look(const h6_config_t *c)
{
    static char line[128];
    h6_cp_info_t cp;

    cp_note[0] = 0;
    for (int u = 1; u >= 0; u--) {
        const char *path = u ? c->harddrive1 : c->harddrive;
        if (!path[0])
            continue;
        h6_cp_info(path, &cp);
        if (cp.state == H6_CP_NONE)
            continue;
        cp_line(line, sizeof line, &cp);
        cp_note[0] = 0;
        put_text(cp_note, sizeof cp_note, u ? "Device 1. " : "Device 0. ");
        put_text(cp_note, sizeof cp_note, line);
    }
}

static void draw_hardfiles(volatile uint32_t *tv)
{
    static const char *const actions[HF_ACTIONS] = { "New...", "Copy...", "Rename...", "Delete...", "Checkpoint...",
                                                     "Revert...", "Merge...", "To VHD..." };
    int top_y = BOX_Y + TITLE_H + 50;
    int foot = BOX_Y + BOX_H - 34;
    int left = BOX_X + 24, left_w = BOX_W - SIDE_W - 60;
    int side = left + left_w + 12;
    int rows = HF_SEEN, first = hf_top;
    int size_x = left + (hf_adf ? 520 : 460), used_x = size_x + 100, end = left + left_w - 20;
    const struct hardfile *marked = hf_chosen >= 0 && hf_chosen < hf_count ? &hf[hf_chosen] : 0;

    box(tv, left, top_y, left_w, 30 + rows * ROW_H + 8, FIELD, 1);
    fill(tv, left + 2, top_y + 2, left_w - 4, 26, TITLE);
    text(tv, left + 36, top_y + 4, size_x - left - 46, hf_dir[0] ? hf_dir : hf_adf ? "baremetal/floppies/" : HF_FOLDER, 0,
         FAINT, TITLE);
    text(tv, size_x, top_y + 4, 80, "Size", 0, FAINT, TITLE);
    text(tv, used_x, top_y + 4, end - used_x, "Used by", 0, FAINT, TITLE);
    for (int i = 0; i < rows && first + i < hf_rows; i++) {
        int kind = hf_view[first + i].kind, which = hf_view[first + i].at;
        int at = top_y + 32 + i * ROW_H;
        uint32_t face = first + i == hf_row ? (hf_cursor ? FACE : ACCENT) : FIELD;
        if ((kind == ITEM_FILE || kind == ITEM_FOLDER) && (which >= hf_count || hf_in(hf[which].name) < 0))
            continue;
        const struct hardfile *h = &hf[which];
        fill(tv, left + 4, at, left_w - 8, ROW_H, face);
        spot(left + 4, at, left_w - 8, ROW_H, HF_PICK, first + i);
        if (kind != ITEM_FILE) {
            char label[HF_NAME + 2];
            const char *from = kind == ITEM_UP ? ".. (up a folder)" : kind == ITEM_AWAY ? hf_away() : h->name + hf_in(h->name);
            int k = 0;
            while (from[k] && !(kind == ITEM_FOLDER && k && from[k - 1] == '/')) {
                label[k] = from[k];
                k++;
            }
            label[k] = 0;
            text(tv, left + 36, at, size_x - left - 46, label, 0, INK, face);
            continue;
        }
        char size[16];
        int n = 0;
        uint32_t v = h->mb, d = 1;
        while (v / d >= 10)
            d *= 10;
        for (; d; d /= 10)
            size[n++] = (char)('0' + v / d % 10);
        size[n++] = ' ';
        size[n++] = hf_adf ? 'K' : 'M';
        size[n++] = 'B';
        size[n] = 0;
        text(tv, left + 36, at, size_x - left - 46, hf_leaf(h->name), 0, INK, face);
        text(tv, size_x, at, 90, size, 0, INK, face);
        int x = used_x;
        if (h->cp.state != H6_CP_NONE) {
            text(tv, x, at, 110, "checkpoint", 0, INK, face);
            x += 112;
        }
        text(tv, x, at, end - x, h->used, 0, h->live ? INK : FAINT, face);
    }
    if (!usb_h6_disk_sectors())
        text(tv, left + 36, top_y + 32, left_w - 60, "Plug in a USB drive to add or change these", 0, FAINT, FIELD);
    else if (!hf_count && !hf_rows)
        text(tv, left + 36, top_y + 32, left_w - 60, hf_adf ? "No floppy images in /Amiga/floppies: New makes one"
                                                                       : "No hard files in /Amiga/harddrives: New makes one", 0, FAINT, FIELD);
    if (marked && marked->cp.state != H6_CP_NONE) {
        static char line[128];
        cp_line(line, sizeof line, &marked->cp);
        if (!h6_machine_stopped())
            put_text(line, sizeof line, " Stop the Amiga to revert or merge.");
        text(tv, left, top_y + 30 + rows * ROW_H + 18, left_w, line, 0, INK, PANEL);
    } else if (marked && marked->live)
        text(tv, left, top_y + 30 + rows * ROW_H + 18, left_w,
             hf_adf ? "This one is in a drive of the running Amiga: eject it to copy, rename or delete."
                    : "The running Amiga has this one open: Stop it to copy, rename or delete.", 0, FAINT, PANEL);

    for (int i = 0; i < (hf_adf ? HF_CHECKPOINT : HF_ACTIONS); i++) {
        int at = top_y + i * 40 + (i >= HF_CHECKPOINT ? 24 : 0);
        if (hf_can(i)) {
            button(tv, side, at, SIDE_W, actions[i], hf_cursor == i + 1, HF_ACT, i);
        } else {
            box(tv, side, at, SIDE_W, 30, PANEL, 1);
            text(tv, side + (SIDE_W - width(actions[i], 1)) / 2, at + 5, SIDE_W - 10, actions[i], 1, FAINT, PANEL);
        }
    }
    text(tv, left, foot, FOOT_W, note_line[0] ? note_line : hf_adf
             ? "A new disk is formatted and empty. It goes in this folder." : "A new hard file goes in this folder, ready to use if you like.", 0,
         note_line[0] ? INK : FAINT, PANEL);

    if (!naming && !hf_asking && !job_on)
        return;
    int more = naming == NAME_HF_NEW && !hf_adf ? 90 : 0;       /* rows for what a new drive holds */
    int x = TV_W / 2 - 280, at = TV_H / 2 - 110 - more / 2;
    spot_count = 0;
    box(tv, x, at, 560, 220 + more, PANEL, 0);
    fill(tv, x + 2, at + 2, 556, 3, ACCENT);
    if (job_on) {
        uint32_t size, done;
        if (cp_job) {
            h6_cp_progress(&done, &size);
        } else {
            size = h6_job_size(&job) >> 10;
            done = h6_job_done(&job) >> 10;
        }
        int w = size ? (int)((uint64_t)done * 520 / size) : 0;
        text(tv, x + 20, at + 24, 520, cp_job == HF_MERGE ? "Merging the checkpoint into the drive..."
                                      : "Writing to the stick...", 1, INK, PANEL);
        box(tv, x + 20, at + 70, 520, 26, FIELD, 1);
        fill(tv, x + 20, at + 70, w > 520 ? 520 : w, 26, ACCENT);
        if (cp_job != HF_MERGE)
            button(tv, x + 420, at + 170, 120, "Cancel", 0, NO, 0);
        else
            text(tv, x + 20, at + 110, 520, "The Amiga cannot be started until this is done.", 0, FAINT, PANEL);
    } else if (hf_asking > HF_DELETE) {
        text(tv, x + 20, at + 24, 520, hf_asking == HF_CHECKPOINT ? "Take a checkpoint of this hard file?"
             : hf_asking == HF_REVERT ? "Throw away everything written since the checkpoint?"
             : hf_asking == HF_MERGE ? "Write the changes into the hard file for good?"
             : "Make a VHD of this hard file?", 1, INK, PANEL);
        text(tv, x + 20, at + 58, 520, marked ? marked->name : "", 0, INK, PANEL);
        if (hf_asking == HF_CHECKPOINT) {
            text(tv, x + 20, at + 92, 520, "Room for changes (Left and Right):", 0, FAINT, PANEL);
            for (int i = 0; i < CP_SIZES; i++)
                button(tv, x + 20 + i * 104, at + 120, 96, cp_size_names[i], cp_size == i, CP_SIZE, i);
        } else {
            text(tv, x + 20, at + 92, 520, hf_asking == HF_CONVERT ? "What is in it stays. It gets a footer and a .vhd name."
                                                  : "This cannot be undone.", 0, FAINT, PANEL);
        }
        if (hf_asking == HF_CONVERT)
            text(tv, x + 20, at + 116, 520, "One with no partition table is copied, and the .hdf stays.", 0, FAINT, PANEL);
        button(tv, x + 290, at + 170, 120, hf_asking == HF_CHECKPOINT ? "Take" : hf_asking == HF_REVERT ? "Revert"
               : hf_asking == HF_MERGE ? "Merge" : "Convert", 1, YES, 0);
        button(tv, x + 420, at + 170, 120, "Cancel", 0, NO, 0);
    } else if (hf_asking) {
        text(tv, x + 20, at + 24, 520, hf_adf ? "Delete this disk image and all that is on it?" : "Delete this hard file and all that is in it?", 1, INK, PANEL);
        text(tv, x + 20, at + 66, 520, marked ? marked->name : "", 0, INK, PANEL);
        if (marked && marked->used[0]) {
            text(tv, x + 20, at + 96, 80, "Used by", 0, FAINT, PANEL);
            text(tv, x + 100, at + 96, 440, marked->used, 0, INK, PANEL);
        }
        button(tv, x + 290, at + 170, 120, "Delete", 1, YES, 0);
        button(tv, x + 420, at + 170, 120, "Cancel", 0, NO, 0);
    } else {
        text(tv, x + 20, at + 24, 520, naming == NAME_HF_NEW ? (hf_adf ? "Name of the new disk" : "Name of the new hard file") :
             naming == NAME_HF_COPY ? "Name of the copy" : "New name", 1, INK, PANEL);
        box(tv, x + 20, at + 58, 520, 32, FIELD, 1);
        text(tv, x + (typed_length ? 30 : 38), at + 64, 500, typed_length ? typed : "type, then Return", 0, typed_length ? INK : FAINT,
             FIELD);
        caret_at(x + 30 + (typed_length ? width(typed, 0) + 1 : 0), at + 64);
        if (naming == NAME_HF_NEW && !hf_adf) {
            button(tv, x + 364, at + 18, 80, ".vhd", !hf_hdf, HF_KIND, 0);
            button(tv, x + 460, at + 18, 80, ".hdf", hf_hdf, HF_KIND, 1);
            text(tv, x + 20, at + 104, 500, "Size (Left and Right); .vhd or .hdf with Up and Down", 0, FAINT, PANEL);
            for (int i = 0; i < HF_SIZES; i++)
                button(tv, x + 20 + i * 104, at + 128, 96, hf_size_names[i], hf_size == i, HF_SIZE, i);
            button(tv, x + 20, at + 176, 200, "Ready to use", hf_ready, HF_READY, 1);
            button(tv, x + 230, at + 176, 240, "Set up in HDToolBox", !hf_ready, HF_READY, 0);
            text(tv, x + 20, at + 216, 520, hf_ready ? "Formatted and empty (Tab changes this)"
                                                     : "You partition and format it (Tab changes this)", 0, FAINT, PANEL);
        }
        button(tv, x + 290, at + 170 + more, 120, "OK", 1, YES, 0);
        button(tv, x + 420, at + 170 + more, 120, "Cancel", 0, NO, 0);
    }
}

static void dotted(char out[16], uint32_t address)
{
    int n = 0;

    for (int shift = 24; shift >= 0; shift -= 8) {
        unsigned v = (address >> shift) & 255;
        if (v >= 100)
            out[n++] = (char)('0' + v / 100);
        if (v >= 10)
            out[n++] = (char)('0' + v / 10 % 10);
        out[n++] = (char)('0' + v % 10);
        if (shift)
            out[n++] = '.';
    }
    out[n] = 0;
}

/* the adapter in one line: "Adapter 00:e0:4c:68:01:af, link up. Frames sent 1, received 250." */
static void network_status(char out[96])
{
    struct ecm_h6_stats s;
    int n = 0;

    ecm_h6_stats(&s);
#define PUT(text) for (const char *t = (text); *t && n < 95; t++) out[n++] = *t
#define NUMBER(value) do { \
        char d[11]; int k = 10; uint32_t v = (value); d[10] = 0; \
        do { d[--k] = (char)('0' + v % 10); v /= 10; } while (v); \
        PUT(d + k); \
    } while (0)
    if (!s.present && usb_h6_wifi_present()) {
        PUT(h6_wifi_joined() ? "Network over Wi-Fi." : "No wired network adapter.");
    } else if (!s.present) {
        PUT("No network adapter found.");
    } else {
        PUT("Adapter ");
        for (int i = 0; i < 6; i++) {
            char byte[4] = { "0123456789abcdef"[s.mac[i] >> 4], "0123456789abcdef"[s.mac[i] & 15], i < 5 ? ':' : 0, 0 };
            PUT(byte);
        }
        PUT(s.dead ? ", stopped after errors." : s.link == 1 ? ", link up." : s.link == 0 ? ", no link." : ".");
        PUT(" Frames sent ");
        NUMBER(s.tx_frames);
        PUT(", received ");
        NUMBER(s.rx_frames);
        PUT(".");
    }
#undef NUMBER
#undef PUT
    out[n] = 0;
}

/* a value in a box, on two lines if one is not enough for all of it; where its last line ends: *end_x, *end_y */
static void long_text(volatile uint32_t *tv, int x, int y, int wide, const char *value, uint32_t ink, uint32_t paper,
                      int *end_x, int *end_y)
{
    static char first[H6_WIFI_PASS_MOST + 1];
    int n = 0, w = 0;

    while (value[n] && w + glyph(gui_regular_glyphs, value[n])->wide <= wide) {
        w += glyph(gui_regular_glyphs, value[n])->wide;
        first[n] = value[n];
        n++;
    }
    first[n] = 0;
    text(tv, x, y, wide, first, 0, ink, paper);
    if (value[n]) {
        y += GUI_HIGH + 1;
        text(tv, x, y, wide, value + n, 0, ink, paper);
        w = width(value + n, 0);
        w = w > wide ? wide : w;
    }
    if (end_x) {
        *end_x = x + w;
        *end_y = y;
    }
}

/* a heading with a round mark before it: one of a pair, of which one is filled */
static void radio(volatile uint32_t *tv, int x, int y, const char *label, int picked, int which)
{
    uint32_t face = machine_cursor == which ? ACCENT : PANEL;
    int w = width(label, 1) + 38;

    uint32_t ink = (which == AT_AIR && !usb_h6_wifi_present()) || (which == AT_ETHER && !ethernet_found()) ||
                   ((which == AT_AUTO || which == AT_MANUAL) && none_marked()) ? FAINT : INK;

    if (which != AT_AIR && which != AT_ETHER)   /* a preference stays marked while its adapter is away */
        picked = picked && ink == INK;

    fill(tv, x - 4, y - 3, w, GUI_HIGH + 6, face);
    for (int j = -8; j <= 8; j++)
        for (int i = -8; i <= 8; i++) {
            int d = i * i + j * j;
            if (d <= 72 && (d >= 42 || (picked && d <= 18)))
                fill(tv, x + 8 + i, y + GUI_HIGH / 2 + j, 1, 1, ink);
        }
    text(tv, x + 26, y, w - 30, label, 1, ink, face);
    if (ink == INK)
        spot(x - 4, y - 3, w, GUI_HIGH + 6, MACHINE, which);
}

/* one of the machine's fields: its label and a box to click */
static void field(volatile uint32_t *tv, int x, int y, int label_w, int w, int high, const char *label,
                  const char *value, int which)
{
    int on = usb_h6_disk_sectors() != 0;
    uint32_t face = on && machine_cursor == which ? ACCENT : PANEL;

    text(tv, x, y + 5, label_w - 8, label, 0, on ? INK : FAINT, PANEL);
    box(tv, x + label_w, y, w, high, face, 1);
    long_text(tv, x + label_w + 10, y + (which == AT_PASS ? 4 : 5), w - 20,
              !value[0] ? "none" : which == AT_PASS ? "************" : value,
              on && value[0] ? INK : FAINT, face, 0, 0);
    if (on)
        spot(x + label_w, y, w, high, MACHINE, which);
}

static int row_joins(const struct list_row *row)
{
    return row->found >= 0 && h6_wifi_found(row->found)->security == H6_WIFI_WPA2;
}

/* the networks to show: those heard, each name once (the strongest), then the saved ones not heard. Room is kept for
 * every saved one, so that any can be forgotten */
static int list_rows(struct list_row row[LIST_ROWS])
{
    int count = h6_wifi_scanned(), n = 0, saved_away = 0;
    int away[SAVED_MOST];

    if (count < 0)
        return 0;                               /* still listening */
    for (int k = 0; k < saved_count; k++) {
        int i = 0;
        while (i < count && !same_text(h6_wifi_found(i)->ssid, nets[k].ssid))
            i++;
        away[k] = i == count;
        saved_away += away[k];
    }
    int others = LIST_ROWS - saved_count;
    for (int i = 0; i < count && n < LIST_ROWS - saved_away; i++) {
        const char *name = h6_wifi_found(i)->ssid;
        int seen = !name[0];
        for (int j = 0; j < i && !seen; j++)
            seen = same_text(name, h6_wifi_found(j)->ssid);
        if (seen)
            continue;
        int k = saved_index(name);
        if (k < 0) {
            if (others <= 0)
                continue;
            others--;
        }
        row[n].found = i;
        row[n++].saved = k;
    }
    for (int k = 0; k < saved_count && n < LIST_ROWS; k++)
        if (away[k]) {
            row[n].found = -1;
            row[n++].saved = k;
        }
    return n;
}

static void draw_list(volatile uint32_t *tv)
{
    static const char *const security[] = { "open", "WEP", "WPA", "WPA2", "WPA3" };
    int left = TV_W / 2 - 340, top = TV_H / 2 - 270;
    struct list_row row[LIST_ROWS];
    int count = h6_wifi_scanned(), shown = list_rows(row);

    spot_count = 0;                     /* nothing behind it can be clicked */
    dim(tv);
    box(tv, left, top, 680, 540, PANEL, 0);
    fill(tv, left + 2, top + 2, 676, 3, ACCENT);
    text(tv, left + 24, top + 22, 400, "Wi-Fi networks", 1, INK, PANEL);
    if (count < 0)
        text(tv, left + 24, top + 70, 630, "Listening...", 0, INK, PANEL);
    else if (!shown)
        text(tv, left + 24, top + 70, 630, "None heard.", 0, INK, PANEL);
    for (int i = 0; i < shown; i++) {
        const h6_wifi_network_t *n = row[i].found >= 0 ? h6_wifi_found(row[i].found) : 0;
        int on = row_joins(&row[i]), y = top + 62 + i * 34, kept = row[i].saved >= 0;
        uint32_t face = listing == AT_NET + i ? ACCENT : PANEL, ink = on ? INK : FAINT;
        fill(tv, left + 16, y - 6, kept ? 510 : 648, 32, face);
        text(tv, left + 24, y, 200, n ? n->ssid : nets[row[i].saved].ssid, 0, ink, face);
        text(tv, left + 240, y, 80, kept ? "Saved" : "", 0, ink, face);
        text(tv, left + 340, y, 124, !n ? "not in range" : n->signal > -60 ? "good" : n->signal > -75 ? "fair" : "weak",
             0, ink, face);
        text(tv, left + 470, y, 56, n ? security[n->security] : "", 0, ink, face);
        if (on)
            spot(left + 16, y - 6, kept ? 510 : 648, 32, MACHINE, AT_NET + i);
        if (kept)
            button(tv, left + 540, y - 5, 116, "Forget", listing == AT_FORGET + i, MACHINE, AT_FORGET + i);
    }
    text(tv, left + 24, top + 420, 630, "A saved network joins without typing.", 0, FAINT, PANEL);
    text(tv, left + 24, top + 446, 630, "Only WPA2 networks can be joined.", 0, FAINT, PANEL);
    button(tv, left + 476, top + 492, 180, "Close", listing == AT_UNSCAN, MACHINE, AT_UNSCAN);
}

static const char *const wifi_rows[] = {
    "Adapter", "Firmware", "Networks", "Your network", "Join", "Address", "Traffic", "Socket", "Version"
};
#define WIFI_ROWS 9

/* what is known of the Wi-Fi adapter, for the popup and the report */
static void detail_line(int row, char out[96])
{
    int supported = 0, n = 0;
    const char *name = usb_h6_adapter(1, &supported), *say = "";

    out[0] = 0;
    if (row == 0) {
        say = name ? name : "none found";
    } else if (row == 8) {
        say = "BareMetal1200 " H6_VERSION;
    } else if (row == 7) {
        usb_h6_adapter_where(1, out);
        return;
    } else if (row == 5) {
        say = "none";
        if (h6_wifi_joined() && net_present()) {
            net_status_t got;
            ns_status(&got);
            if (got.up) {
                dotted(out, got.ip);
                return;
            }
        }
    } else if (!supported) {
        say = row == 1 && name ? "there is no driver for this adapter" : "";
    } else {
        h6_wifi_detail(row < 5 ? row - 1 : H6_WIFI_SAY_TRAFFIC, out);
        return;
    }
    for (; say[n] && n < 95; n++)
        out[n] = say[n];
    out[n] = 0;
}

static void draw_details(volatile uint32_t *tv)
{
    int left = TV_W / 2 - 340, top = TV_H / 2 - 225;
    char line[96];

    spot_count = 0;                     /* nothing behind it can be clicked */
    dim(tv);
    box(tv, left, top, 680, 450, PANEL, 0);
    fill(tv, left + 2, top + 2, 676, 3, ACCENT);
    text(tv, left + 24, top + 22, 400, "Wi-Fi details", 1, INK, PANEL);
    for (int i = 0; i < WIFI_ROWS; i++) {
        detail_line(i, line);
        text(tv, left + 24, top + 62 + i * 31, 140, wifi_rows[i], 0, FAINT, PANEL);
        text(tv, left + 176, top + 62 + i * 31, 480, line, 0, INK, PANEL);
    }
    text(tv, left + 24, top + 354, 632, !usb_h6_disk_sectors() ? "Plug in a USB drive to save a report." :
         machine_note[0] ? machine_note : "The report goes to wifi-report.txt on the drive.",
         0, FAINT, PANEL);
    button(tv, left + 24, top + 396, 180, "Save report", details == AT_SAVE, MACHINE, AT_SAVE);
    button(tv, left + 250, top + 396, 180, "Show log", details == AT_LOG, MACHINE, AT_LOG);
    button(tv, left + 476, top + 396, 180, "Close", details == AT_SHUT, MACHINE, AT_SHUT);
}

static int has_word(const char *line, const char *word)
{
    for (; *line; line++) {
        int i = 0;
        while (word[i] && line[i] == word[i])
            i++;
        if (!word[i])
            return 1;
    }
    return 0;
}

static int hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static char report[H6_WRITE_MOST];
static int report_size;

/* one line more; when it is full the oldest lines of the log, after `keep` bytes, make room */
static void report_add(const char *line, int keep)
{
    int n = 0;

    while (line[n])
        n++;
    while (report_size + n + 2 > H6_WRITE_MOST && report_size > keep) {
        int end = keep;
        while (end < report_size && report[end++] != '\n')
            ;
        for (int i = end; i < report_size; i++)
            report[keep + i - end] = report[i];
        report_size -= end - keep;
    }
    if (report_size + n + 2 > H6_WRITE_MOST)
        return;
    for (int i = 0; i < n; i++)
        report[report_size++] = line[i];
    report[report_size++] = '\r';
    report[report_size++] = '\n';
}

/*
 * A line of the log, for a report that may be posted where anyone reads it: nothing that names a network (the list
 * of those heard is left out whole), and no hardware addresses.
 */
static void report_log(char *line, int keep)
{
    if (!(has_word(line, "[WIFI]") || has_word(line, "[USB]")) || has_word(line, "[WIFI]   "))
        return;
    if (has_word(line, "[WIFI] joining "))
        report_add("[WIFI] joining (your network)", keep);
    else if (has_word(line, "is not a WPA2 network"))
        report_add("[WIFI] (your network) is not a WPA2 network", keep);
    else if (has_word(line, "was not heard"))
        report_add("[WIFI] (your network) was not heard", keep);
    else {
        for (int i = 0; line[i]; i++) {         /* aa:bb:cc:dd:ee:ff */
            int n = 0;
            while (n < 17 && (n % 3 == 2 ? line[i + n] == ':' : hex(line[i + n])))
                n++;
            if (n == 17)
                for (int k = 0; k < 17; k++)
                    if (k % 3 != 2)
                        line[i + k] = 'x';
        }
        report_add(line, keep);
    }
}

/* the report made afresh: where in it the log begins */
static int report_make(void)
{
    static char chunk[512], line[200];
    char value[96];
    uint32_t from = 0, first, got;
    int n = 0;

    report_size = 0;
    for (int row = 0; row < WIFI_ROWS; row++) {
        int at = 0;
        detail_line(row, value);
        for (const char *p = wifi_rows[row]; *p; p++)
            line[at++] = *p;
        line[at++] = ':';
        line[at++] = ' ';
        for (const char *p = value; *p; p++)
            line[at++] = *p;
        line[at] = 0;
        report_add(line, 0);
    }
    report_add("", 0);
    int keep = report_size;
    for (int rounds = 0; rounds < 256 && (got = h6_log_read(from, chunk, sizeof chunk, &first)) != 0; rounds++) {
        for (uint32_t i = 0; i < got; i++) {
            if (chunk[i] == '\n') {
                line[n] = 0;
                report_log(line, keep);
                n = 0;
            } else if (chunk[i] != '\r' && n < (int)sizeof line - 1) {
                line[n++] = chunk[i];
            }
        }
        from = first + got;
    }
    return keep;
}

static void report_write(void)
{
    report_make();
    machine_write("baremetal/wifi-report.txt", report, (uint32_t)report_size);
}

/* the newest of the log, as many lines as the screen takes: for a photograph of it */
static void draw_log(volatile uint32_t *tv)
{
    int left = 40, top = 20, wide = TV_W - 80, high = TV_H - 40, row = GUI_HIGH + 1;
    int room = (high - 100) / row, lines = 0, at = log_from;
    char line[160];

    spot_count = 0;
    box(tv, left, top, wide, high, PANEL, 0);
    fill(tv, left + 2, top + 2, wide - 4, 3, ACCENT);
    text(tv, left + 20, top + 14, 700, "Wi-Fi and USB log, BareMetal1200 " H6_VERSION, 1, INK, PANEL);
    for (int i = log_from; i < report_size; i++)
        lines += report[i] == '\n';
    for (; lines > room && at < report_size; at++)
        lines -= report[at] == '\n';
    for (int y = top + 46; at < report_size; y += row) {
        int n = 0;
        for (; at < report_size && report[at] != '\n'; at++)
            if (report[at] != '\r' && n < (int)sizeof line - 1)
                line[n++] = report[at];
        at++;
        line[n] = 0;
        text(tv, left + 20, y, wide - 40, line, 0, INK, PANEL);
    }
    button(tv, left + wide - 200, top + high - 44, 180, "Back", 1, MACHINE, AT_LOG);
}

/* the box a machine's field is typed in */
static void draw_typing(volatile uint32_t *tv)
{
    static const char *const titles[] = { "Name on the network", "Wi-Fi network name (SSID)", "Wi-Fi passphrase",
                                          "Password for the web page, API and FTP",
                                          "IP address", "Netmask", "Gateway", "DNS server" };
    static const char *const hints[] = {
        "Letters, digits and hyphens, up to 31. Empty: a1200", "Up to 32 characters. Empty: none",
        "8 to 63 characters. Empty: none",
        "8 to 63 characters. Do not use one you use elsewhere: it is sent unencrypted",
        "Such as 192.168.1.50. Pick one your router does not hand out", "Usually 255.255.255.0",
        "Usually your router's address. Empty: none", "Often the same as the gateway. Empty: none"
    };
    int x = TV_W / 2 - 380, at = TV_H / 2 - 110, end_x, end_y;

    spot_count = 0;                     /* nothing behind it can be clicked */
    box(tv, x, at, 760, 220, PANEL, 0);
    fill(tv, x + 2, at + 2, 756, 3, ACCENT);
    text(tv, x + 20, at + 20, 720, titles[naming - NAME_HOST], 1, INK, PANEL);
    box(tv, x + 20, at + 56, 720, 54, FIELD, 1);
    if (typed_length) {
        char stars[sizeof typed];
        int i = 0, secret = naming == NAME_PASS || naming == NAME_ACCESS;
        for (; i < typed_length; i++)
            stars[i] = secret ? '*' : typed[i];
        stars[i] = 0;
        long_text(tv, x + 30, at + 60, 696, stars, INK, FIELD, &end_x, &end_y);
        caret_at(end_x + 1, end_y);
    } else {
        text(tv, x + 38, at + 62, 690, "type, then Return", 0, FAINT, FIELD);
        caret_at(x + 30, at + 62);
    }
    text(tv, x + 20, at + 122, 720, typed_why ? typed_why : hints[naming - NAME_HOST], 0, typed_why ? INK : FAINT, PANEL);
    text(tv, x + 20, at + 176, 440, "Del empties the field", 0, FAINT, PANEL);
    button(tv, x + 490, at + 170, 120, "OK", 1, YES, 0);
    button(tv, x + 620, at + 170, 120, "Cancel", 0, NO, 0);
}

static void draw_page(volatile uint32_t *tv)
{
    static int blanked;

    caret_x = 0;

    /* a stopped Amiga has no picture: black, not the last one it drew */
    if (!h6_machine_stopped())
        blanked = 0;
    else if (!blanked) {
        blanked = 1;
        fresh = 0;
        fill(tv, 0, 0, TV_W, TV_H, 0);
    }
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
    text(tv, BOX_X + 18 + width("BareMetal1200", 1) + 14, BOX_Y + 11, 360, "Configuration", 0,
         FAINT, TITLE);
    button(tv, BOX_X + BOX_W - 42, BOX_Y + 6, 32, "X", 0, CLOSE, 0);

    fill(tv, BOX_X + 2, BOX_Y + TITLE_H + 8, BOX_W - 4, 30, TITLE);
    tab(tv, BOX_X + 148, "Storage", 0);
    tab(tv, BOX_X + 272, "Floppies", 3);
    tab(tv, BOX_X + 520, "Machine", 1);
    tab(tv, BOX_X + 396, "Network", 4);
    tab(tv, BOX_X + 24, "Configs", 2);
    /* in the same corner on every page */
    button(tv, BOX_X + BOX_W - 24 - SIDE_W, BOX_Y + BOX_H - 40, SIDE_W, "Return to trapdoor", page == 1 && machine_cursor == AT_LEAVING,
           EXIT, 0);
    if (page == 2) {
        draw_configs(tv);
        return;
    }
    if (page == 0 || page == 3) {
        draw_hardfiles(tv);
        return;
    }

    int foot = BOX_Y + BOX_H - 34;
    int x = BOX_X + 24;
    text(tv, x, foot, FOOT_W, machine_note[0] ? machine_note :
         "Up and Down pick a field, Return types in it, Tab turns the page, Esc closes", 0,
         machine_note[0] ? INK : FAINT, PANEL);
    if (page == 4) {
        struct ecm_h6_stats wired;
        ecm_h6_stats(&wired);
        int eth_ok = 0, air_ok = 0;
        const char *eth = usb_h6_adapter(0, &eth_ok), *radio_name = usb_h6_adapter(1, &air_ok);
        int air = wifi_picked();
        int now = h6_link_now();
        int prefer = link_choice ? link_choice : now;
        int standing_in = link_choice && now && now != link_choice;
        text(tv, x, BOX_Y + 100, 220, "Preferred interface", 1, INK, PANEL);
        radio(tv, x + 230, BOX_Y + 100, "Ethernet", prefer == 1, AT_ETHER);
        radio(tv, x + 390, BOX_Y + 100, "Wi-Fi", prefer == 2, AT_AIR);
        text(tv, x, BOX_Y + 134, 160, "Ethernet", 1, INK, PANEL);
        if (standing_in && now == 1)
            text(tv, x + 180, BOX_Y + 134, 460, "Standing in.", 0, FAINT, PANEL);
        told_row(tv, x, BOX_Y + 162, 560, "Adapter", eth ? eth : "none found", 0);
        char up[24] = "up";
        if (wired.down_mbps) {                  /* as the adapter reports it */
            char digits[12];
            int n = 0, at = 2;
            for (uint32_t v = wired.down_mbps; v; v /= 10)
                digits[n++] = (char)('0' + v % 10);
            up[at++] = ',';
            up[at++] = ' ';
            while (n)
                up[at++] = digits[--n];
            for (const char *p = " Mbps"; *p; p++)
                up[at++] = *p;
            up[at] = 0;
        }
        told_row(tv, x, BOX_Y + 194, 560, "Link", !wired.present ? "" : wired.dead ? "stopped after errors" :
                wired.link == 1 ? up : wired.link == 0 ? "down: no cable" : "not known yet", 0);

        text(tv, x, BOX_Y + 232, 160, "Wi-Fi", 1, INK, PANEL);
        const char *wifi = !usb_h6_wifi_present() || !air ? "" : h6_wifi_joined() ? "Connected." : h6_wifi_result();
        if (standing_in && air) {
            text(tv, x + 180, BOX_Y + 232, 110, "Standing in.", 0, FAINT, PANEL);
            text(tv, x + 300, BOX_Y + 232, 340, wifi, 0, FAINT, PANEL);
        } else {
            text(tv, x + 180, BOX_Y + 232, 460, wifi, 0, FAINT, PANEL);
        }
        told_row(tv, x, BOX_Y + 262, 560, "Adapter", radio_name ? radio_name : "none found", 0);
        field(tv, x, BOX_Y + 296, 180, 380, 30, "SSID", ssid, AT_SSID);
        field(tv, x, BOX_Y + 334, 180, 380, 52, "Passphrase", passphrase, AT_PASS);
        /* one row, as wide as the boxes above */
        row_button(tv, x + 180, BOX_Y + 396, 60, "Scan", AT_SCAN);
        row_button(tv, x + 248, BOX_Y + 396, 96, "Join now", AT_JOIN);
        row_button(tv, x + 352, BOX_Y + 396, 122, "Disconnect", AT_LEAVE);
        row_button(tv, x + 482, BOX_Y + 396, 78, "Details", AT_DETAILS);
        if (!usb_h6_disk_sectors())
            text(tv, x + 180, BOX_Y + 430, 450, "Plug in a USB drive to change these.", 0, FAINT, PANEL);

        if ((eth && !eth_ok) || (radio_name && !air_ok)) {      /* plugged in, and no driver for it */
            text(tv, x, BOX_Y + 466, 660, eth && !eth_ok ?
                 "That Ethernet adapter is not supported yet. Please ask for it, with" :
                 "That Wi-Fi adapter is not supported yet. Please ask for it, with", 0, INK, PANEL);
            text(tv, x, BOX_Y + 490, 660, "the name and numbers shown, at", 0, INK, PANEL);
            text(tv, x, BOX_Y + 514, 660, "github.com/TrapdoorWorks/BareMetal1200/issues", 1, INK, PANEL);
        }
        int right = BOX_X + 710;
        int no_ip = none_marked();
        text(tv, right, BOX_Y + 100, 300, "IP Assignment", 1, no_ip ? FAINT : INK, PANEL);
        radio(tv, right, BOX_Y + 128, "Automatic", !manual, AT_AUTO);
        radio(tv, right + 160, BOX_Y + 128, "Manual", manual, AT_MANUAL);
        /* what the stack has got by DHCP, or what has been typed */
        char address[4][16] = { "", "", "", "" };
        if (!manual && !no_ip && net_present()) {
            net_status_t got;
            ns_status(&got);
            if (got.up) {
                dotted(address[0], got.ip);
                dotted(address[1], got.mask);
                dotted(address[2], got.gateway);
                dotted(address[3], got.dns[0]);
            }
        }
        static const char *const names[4] = { "IP address", "Netmask", "Gateway", "DNS server" };
        for (int i = 0; i < 4; i++)
            if (manual && !no_ip)
                field(tv, right, BOX_Y + 164 + i * 32, 180, 190, 30, names[i], by_hand[i], AT_IP + i);
            else
                told_row(tv, right, BOX_Y + 164 + i * 32, 370, names[i], address[i], no_ip);
        /* how far asking the router has got */
        static uint64_t asking_since;
        const char *progress = "";
        int linked = wifi_picked() ? h6_wifi_joined() : wired.link != 0;
        if (manual || no_ip || !linked || address[0][0]) {
            asking_since = 0;
            if (!manual && !no_ip)
                progress = address[0][0] ? "Address received from the router." :
                           wifi_picked() ? "Waiting for Wi-Fi." : "Waiting for the cable.";
        } else {
            uint64_t now, hz;
            ticks(&now, &hz);
            if (!asking_since)
                asking_since = now;
            progress = now - asking_since < 15 * hz ? "Asking the router for an address..." :
                       "No answer from the router yet.";
        }
        text(tv, right, BOX_Y + 300, 370, progress, 0, FAINT, PANEL);
    } else {
        char zone[12], date[20];
        h6_clock_zone_text(zone);
        h6_clock_text(date);
        text(tv, x, BOX_Y + 100, 300, "Clock", 1, INK, PANEL);
        text(tv, x, BOX_Y + 126, 456, "Set from the network at power on.", 0, FAINT, PANEL);
        text(tv, x, BOX_Y + 165, 130, "Time zone", 0, INK, PANEL);
        if (usb_h6_disk_sectors()) {
            button(tv, x + 140, BOX_Y + 160, 40, "-", 0, ZONE, 0);
            button(tv, x + 330, BOX_Y + 160, 40, "+", 0, ZONE, 1);
        } else {
            box(tv, x + 140, BOX_Y + 160, 40, 30, PANEL, 1);
            text(tv, x + 140 + (40 - width("-", 1)) / 2, BOX_Y + 165, 32, "-", 1, FAINT, PANEL);
            box(tv, x + 330, BOX_Y + 160, 40, 30, PANEL, 1);
            text(tv, x + 330 + (40 - width("+", 1)) / 2, BOX_Y + 165, 32, "+", 1, FAINT, PANEL);
        }
        uint32_t zone_face = usb_h6_disk_sectors() && machine_cursor == AT_ZONE ? ACCENT : PANEL;
        box(tv, x + 190, BOX_Y + 160, 130, 30, zone_face, 1);
        text(tv, x + 200, BOX_Y + 165, 115, zone, 0, INK, zone_face);
        text(tv, x, BOX_Y + 205, 130, "Date and time", 0, INK, PANEL);
        text(tv, x + 140, BOX_Y + 205, 240, date, 0, INK, PANEL);
        off_row(tv, x, BOX_Y + 236, 560, "Time server (NTP)", access_now.ntp[0] == '-' ? "off" : h6_menu_time_server());
        if (!usb_h6_disk_sectors())
            text(tv, x, BOX_Y + 281, 456, "Plug in a USB drive to change the zone.", 0, FAINT, PANEL);
        else {
            text(tv, x, BOX_Y + 281, 456, "Change the zone for summer time.", 0, FAINT, PANEL);
            text(tv, x, BOX_Y + 307, 456, "Left and Right change it too.", 0, FAINT, PANEL);
        }
        /* the web page and API, FTP, and the one password of both */
        int right = BOX_X + 620, here = usb_h6_disk_sectors() != 0, set = access_now.password.rounds != 0;
        text(tv, right, BOX_Y + 100, 300, "Remote access", 1, here ? INK : FAINT, PANEL);
        button(tv, right, BOX_Y + 131, 128, access_now.api ? "Web/API: on" : "Web/API: off",
               machine_cursor == AT_API, MACHINE, AT_API);
        button(tv, right + 134, BOX_Y + 131, 90, access_now.ftp ? "FTP: on" : "FTP: off",
               machine_cursor == AT_FTP, MACHINE, AT_FTP);
        button(tv, right, BOX_Y + 171, 224, set ? "Change password" : "Set password",
               machine_cursor == AT_ACCESS, MACHINE, AT_ACCESS);
        text(tv, right, BOX_Y + 228, 456, "Name on the network", 1, INK, PANEL);
        field(tv, right, BOX_Y + 259, 70, 380, 30, "Name", host, AT_HOST);
        text(tv, right, BOX_Y + 295, 456, "Sent to the router, which may know it by this.", 0, FAINT, PANEL);
    }
    if (page == 4 && details && log_view)
        draw_log(tv);
    else if (page == 4 && details)
        draw_details(tv);
    if (page == 4 && listing)
        draw_list(tv);
    if (naming)
        draw_typing(tv);
}

static void draw(volatile uint32_t *tv)
{
    draw_page(tv);
    if (!exit_asking)
        return;
    /* over whatever page it is, and then nothing else can be clicked */
    int x = TV_W / 2 - 260, at = TV_H / 2 - 80;
    spot_count = caret_x = 0;
    box(tv, x, at, 520, 160, PANEL, 0);
    fill(tv, x + 2, at + 2, 516, 3, ACCENT);
    text(tv, x + 20, at + 20, 480, "Return to trapdoor?", 1, INK, PANEL);
    text(tv, x + 20, at + 62, 480, h6_machine_stopped() ? "No Amiga is running." : "What the Amiga has not saved is lost.", 0, INK, PANEL);
    button(tv, x + 250, at + 110, 120, "Return", 1, YES, 0);
    button(tv, x + 380, at + 110, 120, "Cancel", 0, NO, 0);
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
        case PAGE:
            if ((s->which == 0 || s->which == 3) && s->which != page)
                hf_enter(s->which);
            else {
                if (s->which == 2 && page != 2)
                    list_configs(edit_name);        /* the stick may have changed since this page was last up */
                page = s->which;
                if (page == 1 || page == 4)
                    machine_show(page);
            }
            break;
        case CLOSE:
            shut();
            break;
        case EXIT:
            ask_leave();
            break;
        case CONFIG:                    /* a second click opens its settings */
            if (s->which == config_chosen) {
                open_settings();
                break;
            }
            config_chosen = s->which;
            cursor = 0;
            want_load = 1;
            break;
        case ACTION:
            cursor = s->which + 1;
            act(s->which);
            break;
        case OK:
            want_ok = 1;
            break;
        case CANCEL:
            shut_settings(0);
            break;
        case SECTION:
            detail = s->which;
            cursor = rows_of(detail) ? 1 : -1;
            break;
        case ROW:
            cursor = s->which + 1;
            open_list(detail_rows[detail][s->which]);
            break;
        case SLIDER:
            cursor = s->which + 1;
            drag = detail_rows[detail][s->which];
            break;
        case QUICK_PICK:
            want_pick = s->which + 1;
            break;
        case QUICK_EJECT:
            quick_of(s->which)[0] = 0;
            want_swap = 1;
            break;
        case QUICK_NEXT: {
            static char next[H6_CONFIG_PATH_MAX + 1];
            char *to = disk_of(&edit, s->which);
            if (next_disk(to, next)) {
                for (int i = 0; i <= H6_CONFIG_PATH_MAX; i++)
                    if (!(to[i] = next[i]))
                        break;
                want_swap = 1;
            }
            break;
        }
        case OPTION:
            choose(s->which);
            break;
        case SHUT:
            drop = -1;
            break;
        case SCROLL:
            for (int i = 0; i < drop_rows() - 1; i++)
                walk(s->which);
            break;
        case SAVE:
            want_save = 1;
            break;
        case HF_PICK:
            hf_cursor = 0;
            hf_mark(s->which);
            hf_open(s->which);          /* a folder opens; a file is only marked */
            break;
        case HF_ACT:
            hf_cursor = s->which + 1;
            hf_act(s->which);
            break;
        case HF_KIND:
            hf_hdf = s->which;
            break;
        case HF_READY:
            hf_ready = s->which;
            break;
        case HF_SIZE:
            hf_size = s->which;
            break;
        case CP_SIZE:
            cp_size = s->which;
            break;
        case ZONE:
            machine_cursor = 0;
            want_zone = s->which ? 1 : -1;
            break;
        case MACHINE:
            machine_cursor = s->which;
            choose_machine(s->which);
            break;
        case YES:
            if (exit_asking)
                leave_now();
            else if (page == 1 || page == 4) {
                want_machine = 1;
            } else if (page == 0 || page == 3) {
                if (hf_asking)
                    want_hf_delete = 1;
                else if (typed_length)
                    want_hf_name = 1;
            } else if (setup_asking)
                want_setup = 1;
            else if (asking)
                want_delete = 1;
            else if (typed_length)
                want_named = 1;
            break;
        case NO:
            if (job_on && cp_job != HF_MERGE)
                want_hf_cancel = 1;
            if (exit_asking)
                exit_asking = 0;
            else
                naming = asking = hf_asking = setup_asking = 0;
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

void h6_menu_open(void)
{
    want_open = 1;
}

int h6_menu_toggle(void)
{
    if (up && h6_machine_stopped())
        return -1;                  /* only starting the Amiga closes it then */
    if (up || want_open)
        want_close = 1, want_restart = 0, want_open = 0;
    else
        want_open = 1;
    return 0;
}

static int menu_poll(volatile uint32_t *tv)
{
    if (want_open && tv) {
        want_open = 0;
        scan();
        scan_configs();
        want_lists = 1;
        page = 2;                       /* Configs, the first tab */
        if (cp_job) {                   /* but a checkpoint action shows how far it is */
            hf_enter(0);
        } else if (job_on) {            /* and a file being written; its list comes when it is done */
            page = 0;
            hf_count = hf_rows = hf_placed = 0;
        }
        drawn = 0;
        fresh = 1;
        exit_asking = 0;
        want_restart = want_close = want_use = clicked = wheeled = 0;
        want_load = want_save = want_default = want_named = want_delete = want_setup = want_ok = want_stop = 0;
        want_hf_name = want_hf_delete = want_hf_cancel = hf_asking = 0;
        want_swap = 0;
        want_machine = want_access = want_link = want_report = details = listing = machine_cursor = want_forget = 0;
        machine_note[0] = 0;
        machine_load(1);
        drop = -1;
        up = 1;
        stick_sectors = usb_h6_disk_sectors();
        want_draw = 1;
    }
    /* the stick came or went (or was swapped), menu up or not: never keep the Amiga running against
       storage that just vanished */
    uint32_t sectors = usb_h6_disk_sectors();
    if (sectors != stick_sectors) {
        stick_sectors = sectors;
        if (cp_job) {                   /* its files were on the stick that was */
            h6_cp_cancel();
            job_on = cp_job = 0;
            say_note("The stick was taken out.");
        }
        if (!sectors && !h6_machine_stopped()) {
            h6_machine_stop();
            h6_menu_open();              /* show why, rather than leaving a black screen */
        }
        machine_note[0] = 0;
        machine_load(1);
        want_draw = 1;
        if (up) {
            if (setup_asking && !sectors) {
                setup_asking = 0;           /* the stick it was asking about is gone */
                want_draw = 1;
            } else if (!naming && !asking && !setup_asking && !settings && drop < 0 && !job_on) {
                if (page == 0 || page == 3)
                    hf_enter(page);
                else if (page == 2)
                    list_configs(edit_name);
                if (stick_needs_setup()) {
                    page = 2;               /* the only page that shows the question */
                    setup_asking = 1;
                }
                want_draw = 1;
            }
        }
    }
    if (!up)
        return 0;
    if (wheeled) {
        int notches = wheeled;
        wheeled -= notches;
        turn(notches);
    }
    if (clicked) {
        clicked = 0;
        click();
    }
    hf_work();
    if (want_machine) {
        want_machine = 0;
        if (naming >= NAME_HOST)
            machine_accept();
    }
    if (want_forget) {
        int which = want_forget - 1;
        want_forget = 0;
        forget(which);
        want_draw = 1;
    }
    if (want_report) {
        want_report = 0;
        report_write();
        want_draw = 1;
    }
    if (want_link) {
        int apply = want_link == 2;
        want_link = 0;
        if (usb_h6_disk_sectors())
            network_write(host);
        if (apply)
            h6_network_renamed();
        want_draw = 1;
    }
    if (want_access) {
        int which = want_access;
        want_access = 0;
        access_switch(which);
        want_draw = 1;
    }
    if (want_zone) {
        h6_clock_zone_set(h6_clock_zone() + 30 * want_zone);
        want_zone = 0;
        want_draw = 1;
        zone_save();
    }
    if (page == 1 || page == 4) {           /* the clock, and what the network says, move */
        static int shown;
        uint64_t now, hz;
        ticks(&now, &hz);
        if (shown != (int)(now / hz)) {
            shown = (int)(now / hz);
            want_draw = 1;
        }
    }
    if (drag) {
        if (slide_w)
            slide(drag, ((px - slide_x) * 100 + slide_w / 2) / slide_w);
        if (!held)
            drag = 0;
    }
    if (want_pick) {
        int d = want_pick - 1;
        want_pick = 0;
        /* from the side button it is the running Amiga's drive that is meant, so no other */
        if (!settings && drop < 0 && !naming && !asking && !setup_asking && (d == QUICK_CD || d < drive_rows()) &&
            (quick_return ? strip_shown() : drives_offered())) {
            page = 2;
            scan_choices();
            open_list(d == QUICK_CD ? SET_CD : SET_DF0 + d);
            want_draw = 1;
        } else {
            quick_return = 0;
        }
    }
    if (want_swap) {
        want_swap = 0;
        int live = running(edit_name);      /* another's disks go into its file, to be there at its start */
        int no_disc = 0, no_drive = 0;
        disk_kept = 0;
        if (live) {
            apply_disks();
            no_disc = cd_failed;
            no_drive = edit.cd[0] && !h6_dosdir_cd_drive();
        }
        if (!save() && (no_disc || no_drive))
            say_note(no_disc ? "that CD image cannot be read" : "Saved. The CD drive is there at the next start.");
        if (live && disk_kept) {
            for (int d = 0; d < units; d++)
                if (disk_kept & 1 << d)
                    kept(d);            /* over save()'s "Saved." */
            quick_return = 0;
        }
        want_draw = 1;
    }
    if (quick_return && drop < 0 && !want_pick) {
        quick_return = 0;
        want_close = 1;
    }
    if (want_close && job_on)
        want_close = want_restart = 0;     /* not while a file is half written */
    if (want_load) {
        want_load = 0;
        load_chosen();
        want_draw = 1;
    }
    if (want_named) {
        int what = naming;
        want_named = 0;
        naming = 0;
        named(what);
        want_draw = 1;
    }
    if (want_delete) {
        want_delete = 0;
        asking = 0;
        delete_chosen();
        want_draw = 1;
    }
    if (want_setup) {
        want_setup = 0;
        setup_asking = 0;
        do_stick_setup();
        want_draw = 1;
    }
    if (want_ok) {
        want_ok = 0;
        if (!save())
            shut_settings(1);
        want_draw = 1;
    }
    if (want_save) {
        want_save = 0;
        save();
        want_draw = 1;
    }
    if (want_default) {
        want_default = 0;
        save_default();
        want_draw = 1;
    }
    if (want_stop) {
        want_stop = 0;
        if (!h6_machine_stopped())
            h6_machine_stop();
        want_draw = 1;
    }
    if (want_use && cp_job)
        want_use = 0;                   /* not with a drive's files half way */
    if (want_use) {
        want_use = 0;
        if (!h6_setup_use(&edit, edit_name, note_line, sizeof note_line))
            want_close = want_restart = 1;
        else
            want_draw = 1;
    }
    if (want_close && h6_machine_stopped()) {
        /* there is nothing to go back to: only starting the Amiga closes the menu */
        if (want_restart)
            h6_machine_start();
        else
            want_close = 0;
        want_restart = 0;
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
    static int caret_drawn = -1;

    if (want_draw) {
        want_draw = 0;
        /* drawn aside, and only what was drawn copied over: a redraw straight onto the screen is seen as a flash */
        static uint32_t *aside;
        if (!aside)
            aside = calloc(TV_W * TV_H, sizeof *aside);
        if (aside) {
            for (int i = 0; i < TV_W * TV_H; i++)
                aside[i] = UNDRAWN;
            draw(aside);
            pointer_hide(tv);
            for (int i = 0; i < TV_W * TV_H; i++)
                if (aside[i] != UNDRAWN)
                    tv[i] = aside[i];
        } else {
            pointer_hide(tv);
            draw(tv);
        }
        pointer_show(tv);
        moved = 0;
        caret_drawn = -1;
    } else if (moved) {
        moved = 0;
        pointer_hide(tv);
        pointer_show(tv);
    }
    if (caret_x && caret_drawn != caret_lit()) {
        caret_drawn = caret_lit();
        pointer_hide(tv);
        fill(tv, caret_x, caret_y + 1, 2, 19, caret_drawn ? INK : FIELD);
        pointer_show(tv);
    }
    return 1;
}

/* the side button held for two seconds: to trapdoor, from anywhere, but not with a file half written */
static void side_held(void)
{
    uint64_t now, hz;

    if (!side_since)
        return;
    ticks(&now, &hz);
    if (now - side_since < 2 * hz || job_on)
        return;
    side_since = 0;
    leaving = 1;
    want_draw = 1;
    h6_linux_request();
}

int h6_menu_poll(volatile uint32_t *tv)
{
    side_held();

    int result = menu_poll(tv);

    /* what the menu wrote, the folder's writer and reader must not remember otherwise; and while a file is being made,
     * over many calls, the Amiga writes nothing */
    if (menu_wrote) {
        menu_wrote = 0;
        h6_store_changed();
        h6_dosdir_changed();
    }
    h6_store_hold(job_on);
    return result;
}

/*
 * ---- for the network API (api_h6.c): what the screen does, asked for from elsewhere. From the machine's loop, before
 * h6_menu_poll() ----
 */

/* the settings on the screen are the stick's, but for disks that have been changed in the running Amiga since */
static int unedited(void)
{
    static h6_config_t as_run;

    if (h6_config_same(&edit, &saved))
        return 1;
    if (!running_machine())
        return 0;
    as_run = saved;
    for (int d = 0; d < units; d++) {
        char *to = disk_of(&as_run, d);
        for (int i = 0; i <= H6_CONFIG_PATH_MAX; i++)
            if (!(to[i] = in_path[d][i]))
                break;
    }
    if (h6_dosdir_cd_drive())
        utf8_same(as_run.cd, h6_menu_cd());
    return h6_config_same(&edit, &as_run);
}

int h6_menu_busy(void)
{
    if (job_on || want_pick)
        return 1;
    if (!up)
        return 0;                   /* what was being asked when it closed is gone with it */
    return naming || asking || setup_asking || hf_asking || drop >= 0 || want_ok || want_save || want_default ||
           want_named || want_delete || want_setup || want_use || want_machine || want_access || want_link || want_forget || want_report || want_swap || want_close ||
           want_hf_name || want_hf_delete || want_hf_cancel || (settings && !unedited());
}

int h6_menu_units(void)
{
    return units;
}

const char *h6_menu_disk(int drive)
{
    /* all four: a disk that could not be saved stays in its drive when the machine is given fewer */
    return drive >= 0 && drive < DRIVES ? in_path[drive] : "";
}

/* the screen shows what is now in the drives */
static void disks_shown(void)
{
    if (!up)
        return;
    if (strip_shown() || (settings && running_machine()))
        take_disks();
    want_draw = 1;
}

int h6_menu_cd_change(const char *path)
{
    int r = !usb_h6_disk_sectors() && path[0] ? -1 : cd_put(path);
    if (!r)
        disks_shown();
    return r;
}

/* the drive has just been through h6_floppy_ready() */
void h6_menu_mount(int drive, const share_entry_t *file, const void *image, uint32_t size)
{
    if (drive < 0 || drive >= units)
        return;
    put_in(drive, file, image, size, 0);
    disks_shown();
}

int h6_menu_eject(int drive, int discard)
{
    if (drive < 0 || drive >= units)
        return -1;
    /* the first refusal of a disk that cannot be saved is remembered: the second time it goes */
    if (h6_disk_eject(drive) && (!discard || h6_disk_eject(drive)))
        return -1;
    in_path[drive][0] = 0;
    disks_shown();
    return 0;
}

static const choices_t *offered_of(int what)
{
    return what == H6_MENU_ROMS ? &roms : what == H6_MENU_HARDFILES ? &drives :
           what == H6_MENU_FLOPPIES ? &floppies : what == H6_MENU_DISCS ? &discs : &folders;
}

int h6_menu_offer(int what)
{
    if (!up || drop < 0)            /* a list that is down is showing these */
        scan_choices();
    return offered_of(what)->count;
}

const char *h6_menu_offered(int what, int i)
{
    const choices_t *from = offered_of(what);

    return i >= 0 && i < from->count ? from->path[i] : "";
}

/* "baremetal/configs/NAME.cfg", with share_open() done: 1 there, and found gets the name as the stick has it */
static int config_at(const char *name, char found[H6_CONFIG_NAME_MAX + 1])
{
    static char path[sizeof "baremetal/configs/" + H6_CONFIG_NAME_MAX + 4];
    share_entry_t file;
    int n = 0;

    config_path(path, "baremetal/configs/", name);
    if (share_lookup(0, path, &file) != 1 || file.directory)
        return 0;
    while (file.name[n] && n < H6_CONFIG_NAME_MAX + 4)
        n++;
    n -= 4;
    if (found) {
        for (int i = 0; i < n; i++)
            found[i] = file.name[i];
        found[n < 0 ? 0 : n] = 0;
    }
    return 1;
}

static int say_why(char *err, uint32_t errlen, const char *why, int code)
{
    uint32_t i = 0;

    for (; why[i] && i + 1 < errlen; i++)
        err[i] = why[i];
    if (errlen)
        err[i] = 0;
    return code;
}

#define NO_STICK(err, errlen)   say_why(err, errlen, "there is no stick", H6_MENU_CONFLICT)
#define NOT_THERE(err, errlen)  say_why(err, errlen, "there is no such configuration", H6_MENU_NOT_FOUND)

int h6_menu_config_find(const char *name, char found[H6_CONFIG_NAME_MAX + 1], char *err, uint32_t errlen)
{
    if (!usb_h6_disk_sectors() || share_open(raw_read))
        return NO_STICK(err, errlen);
    return config_at(name, found) ? H6_MENU_OK : NOT_THERE(err, errlen);
}

/* the stick has been written for someone else than the screen: the reason, if it failed, goes to them */
static int written(int failed, char *err, uint32_t errlen)
{
    int r = failed ? say_why(err, errlen, note_line, H6_MENU_CONFLICT) : H6_MENU_OK;

    note_line[0] = 0;
    h6_wrote();
    return r;
}

/* what the screen lists and shows may no longer be so. mark: the configuration to stay on */
static void stick_shown(const char *mark)
{
    static char keep[H6_CONFIG_NAME_MAX + 1];
    int i = 0;

    if (!up)
        return;
    for (; mark[i] && i < H6_CONFIG_NAME_MAX; i++)
        keep[i] = mark[i];
    keep[i] = 0;
    if (settings)
        shut_settings(1);           /* nothing was edited there: h6_menu_busy() */
    list_configs(keep);
    if (config_count)
        load_chosen();
    else
        on_stick = 0;
    want_lists = 1;
    want_draw = 1;
}

/* the same name but for case, as FAT has it */
static int same_name(const char *a, const char *b)
{
    while (*a && lower((uint8_t)*a) == lower((uint8_t)*b))
        a++, b++;
    return lower((uint8_t)*a) == lower((uint8_t)*b);
}

int h6_menu_config_write(const char *name, const char *text, uint32_t length, char *err, uint32_t errlen)
{
    static h6_config_t config;

    if (!usb_h6_disk_sectors() || share_open(raw_read))
        return NO_STICK(err, errlen);
    if (h6_config_parse(&config, text, length, err, errlen) || h6_config_validate(&config, 0, err, errlen))
        return H6_MENU_BAD;
    note_line[0] = 0;
    int r = written(write_file(name, ".cfg", text, (int)length), err, errlen);
    stick_shown(edit_name);
    return r;
}

int h6_menu_config_delete(const char *name, char *err, uint32_t errlen)
{
    static char found[H6_CONFIG_NAME_MAX + 1], standard[H6_CONFIG_NAME_MAX + 1];
    char why[H6_CONFIG_ERR_MAX];
    int r = h6_menu_config_find(name, found, err, errlen);

    if (r)
        return r;
    note_line[0] = 0;
    /* a default.txt that named it goes first, so it never names nothing */
    int failed = h6_config_default(standard, why, sizeof why) == 1 && same_name(standard, found) &&
                 delete_file("default.txt", "");
    r = written(failed || delete_file(found, ".cfg"), err, errlen);
    stick_shown(edit_name);
    return r;
}

/* default.txt names name: 0, or -1 with why in note_line */
static int write_default(const char *name)
{
    static char text[2 * H6_CONFIG_NAME_MAX + 16];
    int length = h6_config_format_default(name, text, sizeof text);

    if (length < 0) {
        say_note("that name cannot be the default");
        return -1;
    }
    return write_file("default.txt", "", text, length);
}

int h6_menu_config_rename(const char *name, const char *to, char *err, uint32_t errlen)
{
    static char found[H6_CONFIG_NAME_MAX + 1], standard[H6_CONFIG_NAME_MAX + 1];
    static char path[sizeof "baremetal/configs/" + H6_CONFIG_NAME_MAX + 4], file[H6_CONFIG_NAME_MAX + 5];
    char why[H6_CONFIG_ERR_MAX];
    int r = h6_menu_config_find(name, found, err, errlen);

    if (r)
        return r;
    if (!same_name(found, to) && config_at(to, 0))
        return say_why(err, errlen, "there is one with that name already", H6_MENU_CONFLICT);
    int was_default = h6_config_default(standard, why, sizeof why) == 1 && same_name(standard, found);
    config_path(path, "baremetal/configs/", found);
    config_path(file, "", to);
    note_line[0] = 0;
    if (h6_rename_file(stick_rw, path, file, note_line, sizeof note_line))
        return written(1, err, errlen);
    int failed = 0;
    if (usb_h6_disk_flush()) {
        say_note("the stick did not take the flush");
        failed = 1;
    }
    if (h6_setup_active() && same_name(found, h6_setup_name()))
        h6_setup_renamed(to);
    if (was_default && !failed)
        failed = write_default(to);
    r = written(failed, err, errlen);
    stick_shown(same_name(edit_name, found) ? to : edit_name);
    return r;
}

int h6_menu_config_default(const char *name, char *err, uint32_t errlen)
{
    static char found[H6_CONFIG_NAME_MAX + 1];
    share_entry_t file;
    int failed = 0;

    if (name) {
        int r = h6_menu_config_find(name, found, err, errlen);
        if (r)
            return r;
    } else if (!usb_h6_disk_sectors() || share_open(raw_read)) {
        return NO_STICK(err, errlen);
    }
    note_line[0] = 0;
    if (name)
        failed = write_default(found);
    else if (share_lookup(0, "baremetal/configs/default.txt", &file) == 1)
        failed = delete_file("default.txt", "");
    int r = written(failed, err, errlen);
    stick_shown(edit_name);
    return r;
}

/* stop the Amiga, and leave the screen up as its own Stop does */
void h6_menu_stop(void)
{
    h6_machine_stop();
    if (up)
        want_draw = 1;
    else
        h6_menu_open();
}

/* as Start, with the configuration already chosen (setup_h6.c): from cold if stopped, and the screen away */
void h6_menu_start(void)
{
    if (cp_job)
        return;
    want_open = 0;
    if (h6_machine_stopped())
        h6_machine_start();
    if (up)
        want_close = 1, want_restart = 0;
    h6_reset_request();
}

/* the drive of unit 0 or 1 as the next start would have it: its path, or 0 */
static const char *hd_path(int unit)
{
    share_entry_t file;

    if (unit < 0 || unit > 1)
        return 0;
    if (h6_setup_active()) {
        const char *path = unit ? h6_setup()->harddrive1 : h6_setup()->harddrive;
        return path[0] ? path : 0;
    }
    /* without a configuration: drive.vhd on the stick, if it is the one start_h6.c takes */
    if (unit || !usb_h6_disk_sectors() || share_open(raw_read) || h6_config_file("drive.hdf", &file) == 1 ||
        h6_config_file("drive.vhd", &file) != 1)
        return 0;
    return "drive.vhd";
}

int h6_menu_hd(int unit, h6_menu_hd_t *out)
{
    const char *path = hd_path(unit);
    uint32_t percent;
    int n = 0;

    if (!path)
        return 0;
    for (; path[n] && n < H6_CONFIG_PATH_MAX; n++)
        out->image[n] = path[n];
    out->image[n] = 0;
    h6_cp_info(out->image, &out->cp);
    /* the running drive's own count */
    if (!h6_machine_stopped() && h6_cp_attached(unit, &percent))
        out->cp.percent = (uint8_t)percent;
    int same = same_text(out->image, cp_path);
    out->busy = cp_job && same;
    out->progress = 0;
    if (out->busy) {
        uint32_t done, total;
        h6_cp_progress(&done, &total);
        out->progress = total ? (uint8_t)((uint64_t)done * 100 / total) : 0;
    }
    out->error = same ? cp_error : "";
    return 1;
}

int h6_menu_checkpoint(int unit, int action, uint32_t mb, char *err, uint32_t errlen)
{
    static char path[H6_CONFIG_PATH_MAX + 1];
    const char *of = hd_path(unit);
    int n = 0;

    if (!of)
        return say_why(err, errlen, "there is no such hard drive", H6_MENU_NOT_FOUND);
    for (; of[n] && n < H6_CONFIG_PATH_MAX; n++)
        path[n] = of[n];
    path[n] = 0;
    if (!usb_h6_disk_sectors())
        return NO_STICK(err, errlen);
    if (!h6_machine_stopped())
        return say_why(err, errlen, "the Amiga is running: power it off first", H6_MENU_CONFLICT);
    int what = action == H6_MENU_TAKE ? HF_CHECKPOINT : action == H6_MENU_REVERT ? HF_REVERT : HF_MERGE;
    if (cp_start(what, path, mb ? mb : H6_CP_MB_DEFAULT)) {
        int r = say_why(err, errlen, note_line, H6_MENU_CONFLICT);
        note_line[0] = 0;
        return r;
    }
    /* the screen shows it: its progress, or what the drives now have */
    if (up) {
        if (settings)
            shut_settings(1);           /* nothing was edited there: h6_menu_busy() */
        drop = -1;
        if (job_on)
            hf_enter(0);
        else if (page == 2)
            load_chosen();
        else if (page == 0)
            want_hf_scan = 1;
        want_draw = 1;
    }
    return H6_MENU_OK;
}
