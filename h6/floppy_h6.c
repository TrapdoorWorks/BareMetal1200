/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Floppy images from the USB stick: the .adf files in baremetal/floppies. The side button (or F12) shows them over the
 * picture; up and down choose a disk, left and right the drive (DF0 or DF1), Return puts the disk in, Esc goes back.
 * Disks are write protected. The Amiga runs
 * on while the list is up, but its picture stands still and it gets no keys.
 *
 * The keys arrive while the USB driver looks at what has come in, so they only note what is wanted; the stick is read
 * afterwards, from the machine's loop.
 */

#include <stdint.h>
#include <stddef.h>

#include "aga/chipset.h"
#include "floppy_h6.h"
#include "chip_h6.h"
#include "screen_h6.h"
#include "share_h6.h"
#include "usb_h6.h"
#include "support.h"

#define FOLDER      "baremetal/floppies"
#define DRIVES      2
#define DISKS_MOST  64
#define SHOWN       16                  /* rows of the list at once */
#define NAME_ROW    60                  /* letters of a name that are shown */

#define KEY_RETURN  0x28
#define KEY_ESCAPE  0x29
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
/* the list: row 0 is an empty drive, then the disks */
static int up, chosen;
static int drive;                       /* the one the list is filling */
static char in[DRIVES][NAME_ROW];       /* the name of what each holds, "" for nothing */
static volatile int want_open, want_close, want_insert, want_draw, want_restart;
static uint8_t last[8];
static int swallow;                     /* keys still down from the list are not for the Amiga */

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
        } else if (!up) {
            continue;
        } else if (k == KEY_ESCAPE) {
            want_close = 1;
        } else if (k == KEY_RETURN || k == KEY_ENTER) {
            want_insert = 1;
            want_restart = (report[0] & 0x22) != 0;     /* with Shift */
        } else if (k == KEY_LEFT || k == KEY_RIGHT) {
            drive ^= 1;
            want_draw = 1;
        } else if (k == KEY_UP) {
            chosen = chosen ? chosen - 1 : count;
            want_draw = 1;
        } else if (k == KEY_DOWN) {
            chosen = chosen < count ? chosen + 1 : 0;
            want_draw = 1;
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

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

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
    for (; name[i] && i < NAME_ROW - 1; i++)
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

/* one row of the list, padded so the box behind it is even */
static void row(volatile uint32_t *tv, uint32_t at, const char *text, int marked)
{
    char line[NAME_ROW + 3];
    int n = 0;

    line[n++] = ' ';
    while (*text && n <= NAME_ROW)
        line[n++] = *text++;
    while (n < NAME_ROW + 2)
        line[n++] = ' ';
    line[n] = 0;
    h6_screen_text(tv, 8, at, line, marked);
}

static void draw(volatile uint32_t *tv)
{
    int top = chosen - SHOWN / 2;
    if (top > count + 1 - SHOWN)
        top = count + 1 - SHOWN;
    if (top < 0)
        top = 0;

    for (int d = 0; d < DRIVES; d++) {
        char head[NAME_ROW + 8] = "DF0:  ";
        int n = 6;
        head[2] = (char)('0' + d);
        for (const char *p = in[d][0] ? in[d] : "(no disk)"; *p && n < (int)sizeof head - 1; p++)
            head[n++] = *p;
        head[n] = 0;
        row(tv, 9 + d, head, d == drive);
    }
    row(tv, 11, "", 0);
    for (int i = 0; i < SHOWN; i++) {
        int n = top + i;
        row(tv, 12 + i, n == 0 ? "(no disk)" : n <= count ? disks[n - 1].name : "", n == chosen);
    }
    row(tv, 12 + SHOWN, count ? "" : "No .adf files in " FOLDER " on the stick", 0);
    row(tv, 13 + SHOWN, "Left/Right drive, Return insert, Shift+Return restart", 0);
}

int h6_menu_poll(volatile uint32_t *tv)
{
    if (want_open) {
        want_open = 0;
        if (tv) {
            scan();
            if (chosen > count)
                chosen = 0;
            up = 1;
            want_draw = 1;
        }
    }
    if (want_insert) {
        want_insert = 0;
        if (up) {
            int failed = 0;
            if (chosen)
                failed = insert(drive, &disks[chosen - 1]);
            else {
                h6_disk_change(drive, 0, 0);
                note(drive, "");
            }
            want_close = 1;
            if (want_restart && !failed)        /* never restart with the old disk still in */
                h6_reset_request();
        }
    }
    if (want_close) {
        want_close = 0;
        up = 0;
        /* with every key already up, the next one is the Amiga's */
        int any = last[0];
        for (int i = 2; i < 8; i++)
            any |= last[i];
        if (!any)
            swallow = 0;
    }
    if (up && want_draw) {
        want_draw = 0;
        draw(tv);
    }
    return up;
}
