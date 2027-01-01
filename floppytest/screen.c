/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Test the Machine page of h6/floppy_h6.c on a PC: the name on the network and the Wi-Fi fields, typed on the keyboard
 * or clicked, saved on a stick that is a few files in memory, and read back. With a folder as argument, the screen is
 * also written there as .ppm pictures
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../h6/wifi_h6.h"
#include "aga/chipset.h"
#include "clock_h6.h"
#include "floppy_h6.h"
#include "audio_h6.h"
#include "chip_h6.h"
#include "share_h6.h"
#include "setup_h6.h"
#include "write_h6.h"
#include "store_h6.h"
#include "dosdir_h6.h"
#include "usb_h6.h"
#include "ecm_h6.h"
#include "net.h"
#include "net_host.h"
#include "access_h6.h"
#include "secret_h6.h"

#define TV_W 1280
#define TV_H 720

/* ---- the stick ---- */
static struct file { char path[64]; uint8_t data[4096]; uint32_t size; int there; } files[8];
static int stick_in = 1, write_fails, renamed;
static int drives_there, off;           /* a harddrives folder with two files; the Amiga is off */
static int amiga_there, amiga_files, makes;     /* the folders of /Amiga, one bit each; the drives are there; folders made */
static const char *const amiga[] = { "/Amiga/roms", "/Amiga/harddrives", "/Amiga/floppies", "/Amiga/shared", "/Amiga/cdroms" };

static struct file *find(const char *path, int make)
{
    for (int i = 0; i < 8; i++)
        if (files[i].there && !strcmp(files[i].path, path))
            return &files[i];
    for (int i = 0; make && i < 8; i++)
        if (!files[i].there) {
            files[i].there = 1;
            snprintf(files[i].path, sizeof files[i].path, "%s", path);
            return &files[i];
        }
    return NULL;
}

int share_full(const char *path, char *out, uint32_t room)
{
    return snprintf(out, room, "%s%s", path[0] == '/' ? "" : "baremetal/", path) < (int)room;
}
int share_short(const char *full, char *out, uint32_t room)
{
    return snprintf(out, room, "%s", strncmp(full, "baremetal/", 10) ? full : full + 10) < (int)room;
}
int share_open(share_raw_t raw) { (void)raw; return stick_in ? 0 : -1; }
void share_root(share_entry_t *out) { memset(out, 0, sizeof *out); }
/* the same folder, with a '/' at its end or without */
static int same_dir(const char *path, const char *dir)
{
    size_t n = strlen(dir);
    return !strncmp(path, dir, n) && (!path[n] || !strcmp(path + n, "/"));
}
/* with tree set, a stick with folders in its folders instead of the two files */
static int tree, own_too;               /* own_too: something in baremetal/ as well */
static const struct { uint32_t in; const char *name; uint32_t folder; } branches[] = {
    { 102, "Workbench.adf", 0 }, { 102, "Games", 200 }, { 102, "Boot.adf", 0 }, { 102, "Tools", 202 },
    { 200, "Defender of the Crown (Cinemaware) (Disk 2 of 2).adf", 0 }, { 200, "Extra", 201 },
    { 200, "Defender of the Crown (Cinemaware) (Disk 1 of 2).adf", 0 }, { 200, "notes.txt", 0 },
    { 201, "Deep.adf", 0 }, { 202, "Tool.adf", 0 },
    { 101, "Work.vhd", 0 }, { 101, "Old", 210 }, { 101, "Dh1", 211 },
    { 210, "System.vhd", 0 }, { 210, "readme.txt", 0 }, { 211, "Startup-Sequence", 0 }, { 103, "Music", 212 },
    { 300, "Mine.adf", 0 }, { 301, "Mine.hdf", 0 },
};
static char did[256];                   /* the last file made, copied, renamed or deleted */
static int do_file(const char *what, const char *path, const char *name)
{
    snprintf(did, sizeof did, "%s %s%s%s", what, path, name ? " " : "", name ? name : "");
    return -1;
}
int share_lookup(const share_entry_t *from, const char *path, share_entry_t *out)
{
    (void)from;
    memset(out, 0, sizeof *out);
    if (!strcmp(path, "baremetal") || !strcmp(path, "baremetal/configs") || !strcmp(path, "/trapdoor/config")) {
        out->directory = 1;
        return 1;
    }
    if (tree && (same_dir(path, "baremetal/harddrives") || same_dir(path, "baremetal/floppies"))) {
        out->directory = 1;
        out->cluster = same_dir(path, "baremetal/floppies") ? 300 : 301;
        return 1;
    }
    if (drives_there && same_dir(path, "baremetal/harddrives")) {
        out->directory = 1;
        return 1;
    }
    for (int i = 0; i < 5; i++)
        if ((amiga_there >> i & 1) && same_dir(path, amiga[i])) {
            out->directory = 1;
            out->cluster = 100 + i;
            return 1;
        }
    struct file *f = find(path, 0);
    if (!f)
        return 0;
    out->size = f->size;
    out->cluster = (uint32_t)(f - files);
    return 1;
}
int32_t share_read(const share_entry_t *file, uint64_t offset, void *data, uint32_t count)
{
    memcpy(data, files[file->cluster].data + offset, count);
    return (int32_t)count;
}
static int listed;
int share_dir_open(const share_entry_t *dir, share_dir_t *at)
{
    memset(at, 0, sizeof *at);
    at->chain.cluster = dir->cluster;
    if (tree)
        return 0;
    /* the files are in the one folder or the other */
    listed = amiga_files ? (dir->cluster == 101 ? 0 : 2) : dir->cluster >= 100 ? 2 : 0;
    return drives_there ? 0 : -1;
}
int share_dir_next(share_dir_t *at, share_entry_t *out)
{
    if (tree == 2) {                    /* forty disks in /Amiga/floppies, and two CDs */
        if (at->chain.cluster == 104 && at->entry < 2) {
            memset(out, 0, sizeof *out);
            strcpy(out->name, at->entry++ ? "Two.iso" : "One.iso");
            return 1;
        }
        if (at->chain.cluster != 102 || at->entry >= 40)
            return 0;
        memset(out, 0, sizeof *out);
        snprintf(out->name, sizeof out->name, "Disk %02u.adf", (unsigned)++at->entry);
        out->size = 901120;
        return 1;
    }
    if (tree) {
        while (at->entry < sizeof branches / sizeof *branches) {
            int i = (int)at->entry++;
            if (branches[i].in != at->chain.cluster || (branches[i].in >= 300 && !own_too))
                continue;
            memset(out, 0, sizeof *out);
            strcpy(out->name, branches[i].name);
            out->directory = branches[i].folder != 0;
            out->cluster = branches[i].folder;
            out->size = 901120;
            return 1;
        }
        return 0;
    }
    if (listed >= 2)
        return 0;
    memset(out, 0, sizeof *out);
    strcpy(out->name, listed++ ? "Work.vhd" : "Other.hdf");
    out->size = 8 << 20;
    return 1;
}
int h6_write_file(write_raw_t raw, const char *path, const void *data, uint32_t size, char *err, uint32_t errlen)
{
    (void)raw;
    if (write_fails) {
        snprintf(err, errlen, "the stick is full");
        return -1;
    }
    struct file *f = find(path, 1);
    memcpy(f->data, data, size);
    f->size = size;
    return 0;
}
uint32_t usb_h6_disk_sectors(void) { return stick_in ? 1000 : 0; }
int usb_h6_disk(uint32_t lba, uint32_t n, void *data, int write) { (void)lba; (void)n; (void)data; (void)write; return 0; }
int usb_h6_disk_flush(void) { return 0; }

/* ---- the rest of the machine, doing nothing ---- */
static uint64_t now;
void test_ticks(uint64_t *t, uint64_t *hz) { *t = now += 7; *hz = 24000000; }
void h6_network_renamed(void) { renamed++; }
void kprintf(const char *f, ...) { (void)f; }
static h6_config_t config;
const h6_config_t *h6_setup(void) { return &config; }
static int runs, saves;                 /* the configuration is the running one; saving works */
int h6_setup_active(void) { return runs; }
const char *h6_setup_name(void) { return runs ? "Test" : ""; }
void h6_setup_renamed(const char *n) { (void)n; }
const char *h6_setup_error(void) { return ""; }
int h6_setup_use(const h6_config_t *c, const char *n, char *e, uint32_t l) { (void)c; (void)n; (void)e; (void)l; return -1; }
void h6_config_defaults(h6_config_t *c) { memset(c, 0, sizeof *c); }
static int bare_there;                  /* the .hdf has no partition table */
static int configs_there;               /* one configuration, "Test" */
static h6_config_t loaded, asked;       /* what is in it; what was last asked to be saved */
int h6_config_validate(const h6_config_t *c, int r, char *e, uint32_t l) { asked = *c; (void)r; (void)e; (void)l; return saves ? 0 : -1; }
int h6_config_file(const char *p, share_entry_t *o) { (void)p; (void)o; return 0; }
int h6_config_list(char n[][H6_CONFIG_NAME_MAX + 1], int m, char *e, uint32_t l) { (void)m; (void)e; (void)l; if (configs_there) strcpy(n[0], "Test"); return configs_there; }
int h6_config_load(const char *n, h6_config_t *c, char *e, uint32_t l) { (void)n; (void)e; (void)l; if (configs_there) *c = loaded; return configs_there ? 0 : -1; }
int h6_config_default(char n[H6_CONFIG_NAME_MAX + 1], char *e, uint32_t l) { (void)n; (void)e; (void)l; return 0; }
int h6_config_format(const h6_config_t *c, char *t, uint32_t r) { (void)c; (void)t; (void)r; return saves ? 0 : -1; }
int h6_config_format_default(const char *n, char *t, uint32_t r) { (void)n; (void)t; (void)r; return -1; }
int h6_config_same(const h6_config_t *a, const h6_config_t *b) { return !memcmp(a, b, sizeof *a); }
int h6_delete_file(write_raw_t r, const char *p, char *e, uint32_t l) { (void)r; (void)e; (void)l; return do_file("delete", p, 0); }
int h6_make_vhd(write_raw_t r, const char *p, const char *n, char *e, uint32_t l) { (void)r; (void)p; (void)n; (void)e; (void)l; return -1; }
int h6_rename_file(write_raw_t r, const char *p, const char *n, char *e, uint32_t l) { (void)r; (void)e; (void)l; return do_file("rename", p, n); }
int h6_table_vhd_begin(h6_job_t *j, write_raw_t r, const char *p, const char *n, char *e, uint32_t l) { (void)j; (void)r; (void)n; (void)e; (void)l; return bare_there ? do_file("table", p, 0) : 1; }
int h6_create_drive_begin(h6_job_t *j, write_raw_t r, const char *p, uint32_t s, int vhd, int ready, uint32_t t, char *e, uint32_t l) { (void)j; (void)r; (void)s; (void)t; (void)e; (void)l; return do_file(vhd ? ready ? "vhd" : "vhd-empty" : ready ? "hdf" : "hdf-empty", p, 0); }
int h6_create_adf_begin(h6_job_t *j, write_raw_t r, const char *p, uint32_t s, char *e, uint32_t l) { (void)j; (void)r; (void)s; (void)e; (void)l; return do_file("adf", p, 0); }
int h6_copy_begin(h6_job_t *j, write_raw_t r, const char *p, const char *n, char *e, uint32_t l) { (void)j; (void)r; (void)e; (void)l; return do_file("copy", p, n); }
int h6_job_step(h6_job_t *j, char *e, uint32_t l) { (void)j; (void)e; (void)l; return 0; }
void h6_job_cancel(h6_job_t *j) { (void)j; }
uint32_t h6_job_done(const h6_job_t *j) { (void)j; return 0; }
uint32_t h6_job_size(const h6_job_t *j) { (void)j; return 0; }
static int make_dir(const char *path)
{
    makes++;
    for (int i = 0; i < 5; i++)
        if (!strcmp(path, amiga[i]))
            amiga_there |= 1 << i;
    return 0;
}
const h6_store_t *h6_store(h6_store_raw_t r, int (*f)(void), uint32_t (*c)(void))
{
    static const h6_store_t store = { .make_dir = make_dir };
    (void)r; (void)f; (void)c;
    return &store;
}
void h6_store_changed(void) {}
void h6_store_hold(int h) { (void)h; }
void h6_dosdir_changed(void) {}
/* the CD drive of the running Amiga */
static char cd_in[256];
static int cd_drive, cd_bad;
const char *h6_dosdir_cd_path(void) { return cd_in; }
int h6_dosdir_cd_drive(void) { return cd_drive; }
int h6_dosdir_cd_change(const char *path)
{
    if (!cd_drive || cd_bad)
        return cd_drive ? -1 : 1;
    snprintf(cd_in, sizeof cd_in, "%s", path);
    return 0;
}
void h6_clock_zone_set(int m) { (void)m; }
int h6_clock_zone(void) { return 0; }
uint32_t h6_clock_seconds(void) { return 0; }
void h6_clock_zone_text(char out[12]) { strcpy(out, "UTC+00:00"); }
void h6_clock_text(char out[20]) { strcpy(out, "not set"); }
void h6_audio_sounds(int f, int h) { (void)f; (void)h; }
void h6_audio_step(void) {}
void h6_audio_disk(void) {}
void h6_machine_stop(void) {}
void h6_machine_start(void) {}
static int to_linux, access_changes;
void h6_access_changed(void) { access_changes++; }
void h6_linux_request(void) { to_linux++; }
int h6_machine_stopped(void) { return off; }

/* ---- the checkpoints: what was asked for, and a state that follows ---- */
static struct { int state, percent, takes, reverts, merges, cancels, steps, released; uint32_t mb; char path[64]; } cp;
void h6_drives_release(void) { cp.released++; }
void h6_cp_info(const char *path, h6_cp_info_t *out)
{
    memset(out, 0, sizeof *out);
    out->why = "";
    if (strstr(path, "Work.vhd")) {
        out->state = (uint8_t)cp.state;
        out->percent = (uint8_t)cp.percent;
        out->mb = cp.mb;
    }
}
int h6_cp_protected(const char *path) { return cp.state != H6_CP_NONE && strstr(path, "Work.") != NULL; }
int h6_cp_attached(int unit, uint32_t *percent) { (void)unit; (void)percent; return 0; }
int h6_cp_take(const char *path, uint32_t mb, const uint8_t i[16], uint32_t seconds, char *err, uint32_t errlen)
{
    (void)i; (void)seconds; (void)err; (void)errlen;
    cp.takes++;
    cp.mb = mb;
    cp.steps = 3;
    snprintf(cp.path, sizeof cp.path, "%s", path);
    return 0;
}
int h6_cp_revert(const char *path, char *err, uint32_t errlen) { (void)path; (void)err; (void)errlen; cp.reverts++; cp.percent = 0; return 0; }
int h6_cp_merge(const char *path, char *err, uint32_t errlen)
{
    (void)path; (void)err; (void)errlen;
    cp.merges++;
    cp.state = H6_CP_MERGING;
    cp.steps = 50;
    return 0;
}
int h6_cp_step(char *err, uint32_t errlen)
{
    (void)err; (void)errlen;
    if (--cp.steps > 0)
        return 1;
    cp.state = cp.state == H6_CP_MERGING ? H6_CP_NONE : H6_CP_ACTIVE;
    return 0;
}
void h6_cp_cancel(void) { cp.cancels++; }
void h6_cp_progress(uint32_t *done, uint32_t *total) { *done = 1; *total = 2; }
void h6_reset_request(void) {}
void h6_wrote(void) {}
int h6_config_parse(h6_config_t *c, const void *t, uint32_t n, char *e, uint32_t l) { (void)c; (void)t; (void)n; (void)e; (void)l; return -1; }
void h6_disk_connect(int c) { (void)c; }
int h6_floppy_ready(int d) { (void)d; return 0; }
int h6_floppy_release(int d) { (void)d; return 0; }
int h6_disk_eject(int d) { (void)d; return 0; }
void h6_disk_change(int d, const share_entry_t *f, const void *a, uint32_t s, int o) { (void)d; (void)f; (void)a; (void)s; (void)o; }
void h6_wifi_detail(int what, char out[96])
{
    static const char *const say[] = { "running, version 28.0", "7 heard", "heard on channel 6, -78 dBm, weak",
                                       "password step failed", "sent 41, refused 0, heard 12, to us 0" };
    strcpy(out, say[what]);
}
void usb_h6_adapter_where(int which, char out[24]) { (void)which; strcpy(out, "socket 1"); }
uint32_t h6_log_read(uint32_t from, char *out, uint32_t max, uint32_t *first)
{
    static const char log[] = "[H6] something else\n[WIFI]   -40 dBm  channel 1  WPA2  aa:bb:cc:dd:ee:ff  Neighbours\n"
                              "[WIFI] joining HomeNet on channel 6\n[WIFI] address 08:be:ac:45:f6:ac\n";
    uint32_t n = from < sizeof log - 1 ? (uint32_t)sizeof log - 1 - from : 0;
    if (n > max)
        n = max;
    memcpy(out, log + from, n);
    *first = from;
    return n;
}
static int scans;
static const h6_wifi_network_t nearby[] = {
    { "HomeNet", { 0 }, 6, -48, H6_WIFI_WPA2 }, { "Upstairs", { 0 }, 1, -66, H6_WIFI_WPA2 },
    { "CoffeeShop", { 0 }, 11, -70, H6_WIFI_OPEN }, { "HomeNet", { 0 }, 11, -80, H6_WIFI_WPA2 },
    { "OldRouter", { 0 }, 3, -82, H6_WIFI_WEP },
};
void h6_wifi_scan_now(void) { scans++; }
int h6_wifi_scanned(void) { return 5; }
const h6_wifi_network_t *h6_wifi_found(int i) { return &nearby[i]; }
static int odd_wifi;                    /* an adapter with no driver, and no other */
void ecm_h6_stats(struct ecm_h6_stats *s) { memset(s, 0, sizeof *s); s->present = s->link = 1; }
int usb_h6_wifi_present(void) { return !odd_wifi; }
int h6_wifi_joined(void) { return 1; }
static int joins, leaves, picked;
static int bare_wifi;                   /* no Wi-Fi adapter at all */
const char *usb_h6_adapter(int which, int *supported)
{
    if (bare_wifi && which)
        return 0;
    struct ecm_h6_stats wired;
    ecm_h6_stats(&wired);
    *supported = !(which && odd_wifi);
    if (!which)
        return wired.present && !odd_wifi ? "USB 10/100/1000 LAN" : 0;
    return odd_wifi ? "802.11n WLAN Adapter 0bda:8176" : "802.11n WLAN Adapter";
}
void h6_link_choose(int which) { picked = which; }
int h6_link_now(void)
{
    struct ecm_h6_stats e;
    ecm_h6_stats(&e);
    if (picked == 2 && usb_h6_wifi_present())
        return 2;
    if (picked == 1 && e.present)
        return 1;
    return e.present && e.link != 0 ? 1 : usb_h6_wifi_present() ? 2 : e.present ? 1 : 0;
}
void h6_wifi_disconnect(void) { leaves++; }
void h6_wifi_join_now(void) { joins++; }
const char *h6_wifi_result(void) { return "Not connected."; }
int net_present(void) { return 0; }
void ns_status(net_status_t *s) { memset(s, 0, sizeof *s); }

/* ---- the person at the keyboard ---- */
static uint32_t tv[TV_W * TV_H];
static int failed, mouse_x = 640, mouse_y = 360;
static const char *pictures;

#define CHECK(x) do { if (!(x)) { printf("FAIL: line %d: %s\n", __LINE__, #x); failed = 1; } } while (0)

static void poll(void) { h6_menu_poll(tv); h6_menu_poll(tv); }

static void key(uint8_t usage, int shift)
{
    uint8_t down[8] = { (uint8_t)(shift ? 2 : 0), 0, usage }, up[8] = { 0 };
    h6_menu_keyboard(down);
    h6_menu_keyboard(up);
    poll();
}

enum { RETURN = 0x28, ESC = 0x29, BACKSPACE = 0x2a, TAB = 0x2b, DEL = 0x4c, LEFT = 0x50, DOWN = 0x51, UP = 0x52, RIGHT = 0x4f };

/* text on a US keyboard */
static void type_text(const char *t)
{
    static const char plain[] = "-=[]\\\\;'`,./", shifted[] = "_+{}||:\"~<>?";
    static const char digits[] = "1234567890", over[] = "!@#$%^&*()";

    for (; *t; t++) {
        char c = *t;
        const char *p;
        if (c >= 'a' && c <= 'z') key((uint8_t)(4 + c - 'a'), 0);
        else if (c >= 'A' && c <= 'Z') key((uint8_t)(4 + c - 'A'), 1);
        else if (c == ' ') key(0x2c, 0);
        else if ((p = strchr(digits, c))) key((uint8_t)(0x1e + (p - digits)), 0);
        else if ((p = strchr(over, c))) key((uint8_t)(0x1e + (p - over)), 1);
        else if ((p = strchr(plain, c))) key((uint8_t)(0x2d + (p - plain)), 0);
        else if ((p = strchr(shifted, c))) key((uint8_t)(0x2d + (p - shifted)), 1);
    }
}

static void click(int x, int y)
{
    h6_menu_mouse(0, x - mouse_x, y - mouse_y);
    h6_menu_mouse(1, 0, 0);
    poll();
    h6_menu_mouse(0, 0, 0);
    mouse_x = x, mouse_y = y;
    poll();
}

static void picture(const char *name)
{
    char path[512];
    if (!pictures)
        return;
    snprintf(path, sizeof path, "%s/%s.ppm", pictures, name);
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P6 %d %d 255\n", TV_W, TV_H);
    for (int i = 0; i < TV_W * TV_H; i++) {
        fputc(tv[i] >> 16 & 255, f);
        fputc(tv[i] >> 8 & 255, f);
        fputc(tv[i] & 255, f);
    }
    fclose(f);
}

/* how far to the right the note in the Settings window goes */
static int note_ends(void)
{
    for (int x = 1050; x > 224; x--)
        for (int y = 532; y < 550; y++)
            if (tv[y * TV_W + x] != tv[560 * TV_W + 1050])
                return x;
    return 0;
}

/* the popup opened afresh, on the Network page */
static void network_page(void)
{
    h6_menu_close();
    poll();
    h6_menu_open();
    poll();
    click(540, 112);            /* its tab */
}

/* and on the Machine page */
static void machine_page(void)
{
    h6_menu_close();
    poll();
    h6_menu_open();
    poll();
    click(664, 112);            /* its tab */
}

static const uint8_t id[16] = { 0x82, 0xc0, 0x00, 0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc };

static int saved_wifi(const uint8_t chip[16], char *ssid, char *pass)
{
    struct file *f = find("/trapdoor/config/wifi.bin", 0);
    return f ? h6_wifi_open(chip, f->data, f->size, ssid, pass) : -1;
}

static int name_file_is(const char *want)
{
    struct file *f = find("/trapdoor/config/network.txt", 0);
    if (f)
        f->data[f->size] = 0;
    return f && strstr((char *)f->data, want);
}

/* Device 0's picker opened, these keys pressed in it, then Apply: the drive that would be saved */
static const char *drive_after(int away, const char *before, const uint8_t *keys, const char *name)
{
    configs_there = 1;
    amiga_files = away;
    strcpy(loaded.harddrive, before);
    h6_menu_close(), poll(), h6_menu_open(), poll();
    key(RETURN, 0);                     /* Settings */
    key(TAB, 0);                        /* its Drives page */
    key(RETURN, 0);
    if (name)
        picture(name);
    for (; *keys; keys++)
        key(*keys, 0);
    for (int i = 0; i < 12; i++)
        key(DOWN, 0);
    memset(&asked, 0, sizeof asked);
    key(RETURN, 0);
    key(ESC, 0), key(ESC, 0);
    configs_there = 0;
    return asked.harddrive;
}

#define CLOSE_X     1164                /* the X of the window */
#define CLOSE_Y     71

int main(int argc, char **argv)
{
    char ssid[33], pass[64];
    static const char long_pass[] = "correct horse battery staple, and then some more: 63 chars {|}~";
    pictures = argc > 1 ? argv[1] : NULL;

    h6_menu_secret(id, 12345);
    CHECK(!strcmp(h6_menu_hostname(), "a1200"));

    /* the X, and Esc: with an Amiga running back to it, from every page. With none the way is to trapdoor, asked first */
    static const int tabs[] = { 173, 292, 421, 540, 664 };
    static const char *const names[] = { "exit-configs", "exit-storage", "exit-floppies", "exit-network", "exit-machine" };
    for (int i = 0; i < 5; i++) {
        off = 0;
        machine_page();
        click(tabs[i], 112);
        picture(names[i]);
        click(CLOSE_X, CLOSE_Y);
        CHECK(!h6_menu_showing() && to_linux == 3 * i);
        machine_page();
        click(tabs[i], 112), key(ESC, 0);
        CHECK(!h6_menu_showing() && to_linux == 3 * i);

        /* Return to trapdoor, in the same corner of each, asks also with one running */
        machine_page();
        click(tabs[i], 112), click(1060, 640);
        if (!i)
            picture("exit-running");
        CHECK(h6_menu_showing() && to_linux == 3 * i);
        click(820, 405), click(690, 405);               /* Cancel */
        CHECK(h6_menu_showing() && to_linux == 3 * i);
        click(tabs[i], 112), click(1060, 640), click(690, 405);
        CHECK(to_linux == 3 * i + 1);
        to_linux = 3 * i;

        off = 1;
        machine_page();
        click(tabs[i], 112);
        click(CLOSE_X, CLOSE_Y);
        CHECK(h6_menu_showing() && to_linux == 3 * i);
        if (!i)
            picture("exit-asked");
        click(tabs[4], 112), key(ESC, 0);       /* only the question hears that: no */
        CHECK(h6_menu_showing() && to_linux == 3 * i);
        key(ESC, 0), key(RETURN, 0);
        CHECK(to_linux == 3 * i + 1);
        click(CLOSE_X, CLOSE_Y), click(500, 405);       /* beside its buttons: nothing */
        CHECK(to_linux == 3 * i + 1);
        click(690, 405);                                /* Return */
        CHECK(to_linux == 3 * i + 2);
        click(CLOSE_X, CLOSE_Y), click(820, 405);       /* Cancel, and it is gone: nothing where Return was */
        click(690, 405);
        CHECK(h6_menu_showing() && to_linux == 3 * i + 2);
        to_linux = 3 * i + 3;
    }
    off = 0;
    to_linux = 0;
    machine_page();                     /* from the keyboard: the last of the Machine page */
    for (int i = 0; i < 8; i++)
        key(DOWN, 0);
    key(RETURN, 0);
    CHECK(!to_linux);
    key(RETURN, 0);
    CHECK(to_linux == 1);

    /* the start: a bar that only grows, and black when the menu is next */
    h6_menu_splash(tv, "Looking for the USB stick, keyboard and mouse", 10);
    h6_menu_splash(tv, 0, 40);
    h6_menu_splash(tv, 0, 30);
    CHECK(tv[354 * TV_W + 380 + 200] != tv[354 * TV_W + 380 + 215]);
    picture("splash");
    h6_menu_splash(tv, 0, 0);
    for (int i = 0; i < TV_W * TV_H; i++)
        if (tv[i]) {
            CHECK(!"black");
            break;
        }

    /* the side button held for two seconds: to trapdoor, once, with the menu closed or open. A shorter press only opens
     * and closes, twice quickly is DF0's list, and F12 held is nothing */
    {
        static const uint8_t side[8] = { 0, 0, 0x4a }, f12[8] = { 0, 0, 0x45 }, none[8] = { 0 };
        const uint64_t second = 24000000;
        int before = to_linux;

        h6_menu_close(), poll();
        now += second;
        h6_menu_keyboard(side), poll();
        CHECK(h6_menu_showing());
        now += 2 * second - second / 10, poll();
        h6_menu_keyboard(none), poll();
        now += 3 * second, poll();
        CHECK(to_linux == before);
        key(0x4a, 0);
        CHECK(!h6_menu_showing());
        now += second;
        key(0x4a, 0), key(0x4a, 0);
        now += 3 * second, poll();
        CHECK(to_linux == before);
        h6_menu_close(), poll();
        now += second;
        h6_menu_keyboard(f12), poll();
        now += 3 * second, poll();
        h6_menu_keyboard(none), poll();
        CHECK(to_linux == before);
        h6_menu_close(), poll();
        now += second;
        h6_menu_keyboard(side), poll();
        now += 2 * second, poll();
        CHECK(to_linux == before + 1);
        picture("side-held");
        now += 3 * second, poll();
        CHECK(to_linux == before + 1);
        h6_menu_keyboard(none), poll();
        h6_menu_open(), poll();
        now += second;
        h6_menu_keyboard(side), poll();
        now += 2 * second, poll();
        h6_menu_keyboard(none), poll();
        CHECK(to_linux == before + 2);
        h6_menu_close(), poll();
    }

    /* Join now asks the machine to join, and needs no typing */
    network_page();
    picture("network");
    odd_wifi = 1;
    network_page();
    picture("unsupported");
    {
        int before = picked;
        click(524, 160);                          /* the Wi-Fi mark, with no adapter for it */
        CHECK(picked == before);
        int joined = joins, left = leaves;
        click(424, 461), click(538, 461);         /* Join now and Disconnect, greyed */
        CHECK(joins == joined && leaves == left);
    }
    odd_wifi = 0;
    network_page();
    click(637, 461);                              /* Details */
    picture("details");
    click(640, 546);                              /* Show log */
    picture("log");
    click(1130, 671);                             /* Back */
    picture("details-again");
    key(LEFT, 0);                                 /* from Show log */
    key(RETURN, 0);                               /* Save report */
    {
        struct file *r = find("baremetal/wifi-report.txt", 0);
        CHECK(r != 0);
        if (r) {
            r->data[r->size] = 0;
            char *t = (char *)r->data;
            CHECK(strstr(t, "Join: ") && strstr(t, "joining (your network)") && strstr(t, "xx:xx:xx:xx:xx:xx"));
            CHECK(!strstr(t, "HomeNet") && !strstr(t, "Neighbours") && !strstr(t, "08:be") && !strstr(t, "[H6]"));
            r->there = 0;
        }
    }
    key(0x29, 0);                                 /* Esc */
    network_page();
    key(DOWN, 0), key(RETURN, 0);                 /* the Wi-Fi mark */
    CHECK(picked == 2);
    for (int i = 0; i < 4; i++)
        key(DOWN, 0);                             /* Join now */
    key(RETURN, 0);
    CHECK(joins == 1);
    key(DOWN, 0), key(RETURN, 0);
    CHECK(leaves == 1);
    for (int i = 0; i < 2; i++)
        key(UP, 0);                               /* Scan */
    key(RETURN, 0);
    CHECK(scans == 1);
    picture("scan");
    key(DOWN, 0), key(DOWN, 0), key(RETURN, 0);   /* the second name, "Upstairs" */
    {
        char name[33], word[64];
        CHECK(!saved_wifi(id, name, word) && !strcmp(name, "Upstairs"));
    }
    {   /* saved networks: each its own passphrase, a saved one heard is chosen, and forgetting */
        char err[96], name[33], word[64];
        CHECK(!h6_settings_set("passphrase", "upstairs-pass", err, sizeof err));
        CHECK(!h6_settings_set("ssid", "Workshop", err, sizeof err));
        CHECK(!saved_wifi(id, name, word) && !strcmp(name, "Workshop") && !word[0]);    /* not Upstairs's */
        CHECK(!h6_settings_set("passphrase", "workshop-pass", err, sizeof err));
        CHECK(!h6_settings_set("ssid", "Upstairs", err, sizeof err));
        CHECK(!saved_wifi(id, name, word) && !strcmp(word, "upstairs-pass"));           /* its own again */
        CHECK(!h6_settings_set("ssid", "Workshop", err, sizeof err));
        h6_menu_wifi_choose(nearby, 5);             /* Workshop is not among them */
        CHECK(!saved_wifi(id, name, word) && !strcmp(name, "Upstairs") && !strcmp(word, "upstairs-pass"));
        network_page();
        click(324, 461);                            /* Scan */
        picture("saved");
        uint32_t was = find("baremetal/wifinets.txt", 0)->size;
        CHECK(was == 2 * H6_WIFI_FILE);
        click(898, 298);                            /* Forget, beside the one that is out of range */
        CHECK(find("baremetal/wifinets.txt", 0)->size == H6_WIFI_FILE);
        CHECK(!saved_wifi(id, name, word) && !strcmp(name, "Upstairs"));   /* the one in use is left alone */
        key(0x29, 0);                               /* Escape shuts the list */
    }
    find("baremetal/wifinets.txt", 0)->there = 0;
    find("/trapdoor/config/wifi.bin", 0)->there = 0;     /* none for what follows */
    network_page();
    for (int i = 0; i < 1; i++)
        key(UP, 0);                               /* the Ethernet mark */
    key(RETURN, 0);
    CHECK(picked == 1 && leaves == 1);
    click(424, 461);                              /* Join now, greyed */
    CHECK(joins == 1);
    key(DOWN, 0), key(RETURN, 0);
    CHECK(picked == 2);
    CHECK(find("/trapdoor/config/network.txt", 0) && strstr((char *)find("/trapdoor/config/network.txt", 0)->data, "use=wifi\n"));
    find("/trapdoor/config/network.txt", 0)->there = 0;    /* none for what follows */
    /* an address set by hand: checked, and kept in network.txt */
    network_page();
    click(990, 188);                              /* Manual */
    click(1050, 229);                             /* IP address */
    key(DEL, 0);
    type_text("192.168.1.999");
    key(RETURN, 0);
    key(DEL, 0);
    type_text("192.168.1.50");
    key(RETURN, 0);
    {
        struct file *f = find("/trapdoor/config/network.txt", 0);
        CHECK(f != 0);
        if (f) {
            f->data[f->size] = 0;
            CHECK(strstr((char *)f->data, "address=manual\n") && strstr((char *)f->data, "ip=192.168.1.50\n"));
        }
    }
    picture("manual");
    click(830, 188);                              /* Automatic */
    find("/trapdoor/config/network.txt", 0)->there = 0;
    renamed = 0;
    network_page();
    machine_page();
    picture("machine");

    /* remote access: a switch with no password asks for one; the file holds a hash and not the password */
    machine_page();
    key(DOWN, 0);                               /* Web/API */
    key(RETURN, 0);                             /* on without a password */
    {
        struct file *a = find("/trapdoor/config/network.txt", 0);
        h6_access_t got;
        CHECK(a != 0);
        h6_access_parse(&got, a->data, a->size, 0);
        CHECK(got.api && !got.password.rounds && access_changes == 1);
        key(RETURN, 0);                         /* off again */
        h6_access_parse(&got, a->data, a->size, 0);
        CHECK(!got.api && access_changes == 2);
    }
    key(DOWN, 0), key(DOWN, 0), key(RETURN, 0);  /* Set password */
    type_text("short");
    key(RETURN, 0);
    CHECK(access_changes == 2);
    key(DEL, 0);
    type_text("open sesame 1");
    picture("password-typing");
    key(RETURN, 0);
    {
        struct file *a = find("/trapdoor/config/network.txt", 0);
        static char text[H6_ACCESS_FILE + 1];
        h6_access_t got;
        CHECK(a && a->size < H6_ACCESS_FILE && access_changes == 3);
        memcpy(text, a->data, a->size);
        text[a->size] = 0;
        CHECK(strstr(text, "password-hash=sha256$") && !strstr(text, "open sesame"));
        h6_access_parse(&got, a->data, a->size, 0);
        CHECK(got.api && !got.ftp && h6_password_right(&got.password, "open sesame 1"));
        CHECK(!h6_password_right(&got.password, "open sesame 2"));
        key(UP, 0), key(UP, 0), key(RETURN, 0);  /* Web/API off */
        h6_access_parse(&got, a->data, a->size, 0);
        CHECK(!got.api && h6_password_right(&got.password, "open sesame 1") && access_changes == 4);
        key(DOWN, 0), key(RETURN, 0);           /* FTP on */
        h6_access_parse(&got, a->data, a->size, 0);
        CHECK(!got.api && got.ftp && access_changes == 5);
        picture("access");

        /* a password written in the file from a PC is hashed at the next start */
        static const char clear[] = "ftp=on\r\napi=on\r\npassword=typed on a pc\r\n";
        memcpy(a->data, clear, sizeof clear - 1);
        a->size = sizeof clear - 1;
        h6_menu_access_convert();
        a = find("/trapdoor/config/network.txt", 0);
        memcpy(text, a->data, a->size);
        text[a->size] = 0;
        CHECK(!strstr(text, "typed on a pc") && strstr(text, "password-hash="));
        h6_access_parse(&got, a->data, a->size, 0);
        CHECK(got.api && got.ftp && !got.plain && h6_password_right(&got.password, "typed on a pc"));
    }

    /* the name: Down to it, Return, the field emptied, typed */
    machine_page();
    for (int i = 0; i < 4; i++)
        key(DOWN, 0);                     /* the name */
    key(RETURN, 0);
    key(DEL, 0);
    type_text("-amiga_ 1200.");           /* what a name cannot have is not taken */
    picture("name-typing");
    key(RETURN, 0);                       /* refused: starts with a hyphen */
    CHECK(!name_file_is("hostname=") && renamed == 0);
    picture("name-refused");
    key(DEL, 0);
    type_text("Workshop-1200");
    key(RETURN, 0);
    CHECK(name_file_is("hostname=Workshop-1200\n"));
    CHECK(!strcmp(h6_menu_hostname(), "Workshop-1200") && renamed == 1);
    /* the same again changes nothing for the network; Esc discards */
    key(RETURN, 0);
    key(RETURN, 0);
    CHECK(renamed == 1);
    key(RETURN, 0);
    type_text("zzz");
    key(ESC, 0);
    CHECK(!strcmp(h6_menu_hostname(), "Workshop-1200"));
    /* 31 characters at most */
    key(RETURN, 0);
    key(DEL, 0);
    type_text("abcdefghijklmnopqrstuvwxyz0123456789");
    key(RETURN, 0);
    CHECK(strlen(h6_menu_hostname()) == 31);
    /* empty: the default */
    key(RETURN, 0);
    key(DEL, 0);
    key(RETURN, 0);
    CHECK(!strcmp(h6_menu_hostname(), "a1200") && !name_file_is("hostname="));
    /* a save that fails leaves the name */
    write_fails = 1;
    key(RETURN, 0);
    type_text("x");
    key(RETURN, 0);
    CHECK(!strcmp(h6_menu_hostname(), "a1200"));
    picture("save-failed");
    write_fails = 0;

    /* Wi-Fi: the SSID by keyboard, the passphrase by mouse */
    network_page();
    key(DOWN, 0), key(DOWN, 0);
    key(RETURN, 0);
    type_text("The Workshop's WiFi");
    key(RETURN, 0);
    CHECK(!saved_wifi(id, ssid, pass) && !strcmp(ssid, "The Workshop's WiFi") && !pass[0]);
    click(600, 410);            /* the passphrase box */
    type_text("short12");
    key(RETURN, 0);             /* 7: refused */
    CHECK(!saved_wifi(id, ssid, pass) && !pass[0]);
    picture("pass-refused");
    key(BACKSPACE, 0);
    key(DEL, 0);
    type_text(long_pass);
    type_text("overflow");
    picture("pass-typing");
    key(RETURN, 0);
    CHECK(strlen(long_pass) == 63);
    CHECK(!saved_wifi(id, ssid, pass) && !strcmp(pass, long_pass) && !strcmp(ssid, "The Workshop's WiFi"));
    picture("network-filled");

    /* a new start, as far as the screen goes: all is read back off the stick */
    struct file *w = find("/trapdoor/config/wifi.bin", 0);
    uint8_t first[H6_WIFI_FILE];
    CHECK(w && w->size == H6_WIFI_FILE);
    memcpy(first, w->data, sizeof first);
    for (uint32_t i = 0; w && i + 8 <= w->size; i++)
        CHECK(memcmp(w->data + i, "correct ", 8) && memcmp(w->data + i, "Workshop", 8));
    network_page();
    picture("reopened");
    key(DOWN, 0), key(DOWN, 0);   /* the SSID */
    key(RETURN, 0), key(RETURN, 0);        /* the SSID saved as it is shown */
    CHECK(!saved_wifi(id, ssid, pass) && !strcmp(ssid, "The Workshop's WiFi") && !strcmp(pass, long_pass));
    CHECK(memcmp(first, w->data, sizeof first));                        /* afresh each time */

    /* the worst the screen can be given to show */
    click(600, 550);
    key(DEL, 0);
    for (int i = 0; i < 63; i++)
        key(0x1a, 1);
    picture("pass-wide-typing");
    key(RETURN, 0);
    picture("pass-wide");

    /* another machine's file, or a damaged one: the fields stay empty, and what is saved next holds only the new */
    static const uint8_t other[16] = { 1 };
    h6_menu_secret(other, 1);
    network_page();
    key(DOWN, 0), key(DOWN, 0);
    key(RETURN, 0);
    type_text("new");
    key(RETURN, 0);
    CHECK(!saved_wifi(other, ssid, pass) && !strcmp(ssid, "new") && !pass[0]);
    w->data[30] ^= 1;
    network_page();
    key(DOWN, 0), key(DOWN, 0);
    key(RETURN, 0), key(RETURN, 0);
    CHECK(!saved_wifi(other, ssid, pass) && !ssid[0] && !pass[0]);

    /* no chip ID: nothing is saved */
    static const uint8_t none[16] = { 0 };
    h6_menu_secret(none, 1);
    memcpy(first, w->data, sizeof first);
    network_page();
    key(DOWN, 0), key(DOWN, 0);
    key(RETURN, 0);
    type_text("lost");
    key(RETURN, 0);
    CHECK(!memcmp(first, w->data, sizeof first));
    picture("no-chip-id");

    /* the old files of our own: taken over at power on, a password in the clear gone from both */
    h6_menu_secret(id, 9);
    for (int i = 0; i < 8; i++)
        files[i].there = 0;
    {
        struct file *a = find("baremetal/api.txt", 1), *b = find("baremetal/network.txt", 1), *c = find("baremetal/time.txt", 1),
                    *d = find("baremetal/wifi.txt", 1);
        h6_access_t got;
        a->size = (uint32_t)sprintf((char *)a->data, "\xef\xbb\xbfpassword=an old one\r\ndeveloper=on");
        b->size = (uint32_t)sprintf((char *)b->data, "hostname=old-name\nuse=wifi\naddress=manual\nip=192.168.1.7\n");
        c->size = (uint32_t)sprintf((char *)c->data, "utc=-05:00\n");
        h6_wifi_seal(id, 5, "Old net", "old password", d->data);
        d->size = H6_WIFI_FILE;
        h6_menu_access_convert();
        struct file *n = find("/trapdoor/config/network.txt", 0);
        CHECK(n != 0);
        h6_access_parse(&got, n->data, n->size, 0);
        CHECK(got.api && !got.ftp && got.developer && !got.plain && h6_password_right(&got.password, "an old one"));
        CHECK(!strcmp(got.host, "old-name") && got.use == 2 && got.manual && got.ip == 0xc0a80107 && got.zone == -300);
        a->data[a->size] = 0;
        CHECK(!strstr((char *)a->data, "an old one"));
        CHECK(!saved_wifi(id, ssid, pass) && !strcmp(ssid, "Old net") && !strcmp(pass, "old password"));
        /* and trapdoor's own lines stay when a setting is changed here */
        n->size = (uint32_t)sprintf((char *)n->data, "ftp=on\nntp=time.test\ndns=10.0.0.1\nutc=+05:30\n");
        b->size = (uint32_t)sprintf((char *)b->data, "hostname=not-this\n");
        network_page();
        CHECK(!strcmp(h6_menu_hostname(), "a1200") && !strcmp(h6_menu_time_server(), "time.test"));
        char err[96];
        CHECK(!h6_settings_set("hostname", "new-name", err, sizeof err));
        h6_access_parse(&got, n->data, n->size, 0);
        CHECK(got.ftp && !got.api && !strcmp(got.ntp, "time.test") && got.dns == 0x0a000001 && got.zone == 330 &&
              !strcmp(got.host, "new-name"));
        /* one that cannot be read is not written over */
        n->size = 3000;
        CHECK(h6_settings_set("ftp", "off", err, sizeof err) && n->size == 3000);
    }
    for (int i = 0; i < 8; i++)
        files[i].there = 0;
    h6_menu_secret(none, 1);

    /* a network.txt from a PC, with CR LF; a bad one */
    struct file *n = find("/trapdoor/config/network.txt", 1);
    n->size = (uint32_t)sprintf((char *)n->data, "hostname=from-pc\r\n");
    network_page();
    CHECK(!strcmp(h6_menu_hostname(), "from-pc"));
    n->size = (uint32_t)sprintf((char *)n->data, "hostname=-bad-\n");
    network_page();
    CHECK(!strcmp(h6_menu_hostname(), "a1200"));

    /* no stick: nothing to type in, and the zone's arrows do nothing */
    stick_in = 0;
    poll();
    network_page();
    key(DOWN, 0), key(DOWN, 0), key(RETURN, 0), type_text("abc"), key(RETURN, 0);
    CHECK(!strcmp(h6_menu_hostname(), "a1200"));
    picture("no-stick");
    /* the log is there to read, which may say why the stick went, also without a Wi-Fi adapter */
    bare_wifi = 1;
    click(637, 461);
    picture("no-stick-details");
    click(640, 546);
    picture("no-stick-log");
    key(ESC, 0), key(ESC, 0);
    bare_wifi = 0;

    /* ---- a hard file's checkpoint, on the Hard files page ---- */
    stick_in = 1;
    drives_there = 1;
    poll();
    h6_menu_close();
    poll();
    h6_menu_open();
    poll();
    click(292, 112);            /* its tab */
    picture("hard-running");
    key(DOWN, 0);               /* Work.vhd: the list is by name */
    /* the Amiga runs: nothing below Delete can be reached */
    key(RIGHT, 0);
    for (int i = 0; i < 8; i++)
        key(DOWN, 0);
    key(RETURN, 0);
    key(RETURN, 0);
    poll();
    CHECK(!cp.takes && !cp.reverts && !cp.merges);
    key(ESC, 0);

    off = 1;
    h6_menu_close(), poll(), h6_menu_open(), poll();
    click(292, 112);
    key(DOWN, 0);
    key(RIGHT, 0);
    for (int i = 0; i < 8; i++)
        key(DOWN, 0);           /* the last that can be chosen: Checkpoint */
    key(RETURN, 0);
    picture("hard-ask");
    CHECK(!cp.takes);           /* a question first */
    key(RIGHT, 0);
    key(ESC, 0);
    CHECK(!cp.takes);
    key(RETURN, 0);
    key(RIGHT, 0);              /* 256 MB to 1 GB */
    key(RETURN, 0);
    CHECK(cp.takes == 1 && cp.mb == 1024 && cp.released == 1 && !strcmp(cp.path, "harddrives/Work.vhd"));
    picture("hard-taking");
    for (int i = 0; i < 6; i++)
        poll();
    CHECK(cp.state == H6_CP_ACTIVE && !h6_menu_busy());
    cp.percent = 85;
    h6_menu_close(), poll(), h6_menu_open(), poll();
    click(292, 112);
    key(DOWN, 0);
    picture("hard-checkpoint");

    /* with a checkpoint: no copy, rename or delete; Down from New goes to Revert, then Merge */
    key(RIGHT, 0);
    key(DOWN, 0);
    key(RETURN, 0);
    picture("hard-revert-ask");
    key(RETURN, 0);
    CHECK(cp.reverts == 1 && !cp.merges);
    key(0x4c, 0);               /* the Delete key */
    key(RETURN, 0);
    key(ESC, 0);
    h6_menu_close(), poll(), h6_menu_open(), poll();
    click(292, 112);
    key(DOWN, 0);
    key(RIGHT, 0);
    key(DOWN, 0), key(DOWN, 0);
    key(RETURN, 0);
    picture("hard-merge-ask");
    key(RETURN, 0);
    CHECK(cp.merges == 1 && h6_menu_busy());
    key(ESC, 0);                /* a merge is not given up */
    h6_menu_close();
    poll();
    picture("hard-merging");
    CHECK(!cp.cancels);
    for (int i = 0; i < 60; i++)
        poll();
    CHECK(cp.state == H6_CP_NONE && !h6_menu_busy());

    /* ---- the drives are in /Amiga/harddrives ---- */
    CHECK(amiga_there == 31 && makes == 6);     /* made at the first look, once */
    amiga_files = 1;
    amiga_there = 29;                   /* taken away: made again when the page opens */
    cp.takes = 0;
    off = 1;
    h6_menu_close(), poll(), h6_menu_open(), poll();
    CHECK(amiga_there == 31 && makes == 8);
    click(292, 112);
    picture("hard-amiga");
    key(DOWN, 0);
    key(RIGHT, 0);
    for (int i = 0; i < 8; i++)
        key(DOWN, 0);
    key(RETURN, 0);
    key(RETURN, 0);
    CHECK(cp.takes == 1 && !strcmp(cp.path, "/Amiga/harddrives/Work.vhd"));

    /* the picker opens where the drives are, on the first of them */
    static const uint8_t top[] = { RETURN, 0 }, next[] = { DOWN, RETURN, 0 };
    static char got[H6_CONFIG_PATH_MAX + 1];
#define DRIVE(away, before, keys, name, want) do { strcpy(got, drive_after(away, before, keys, name)); \
        if (strcmp(got, want)) { printf("FAIL: line %d: got \"%s\"\n", __LINE__, got); failed = 1; } } while (0)
    DRIVE(1, "", top, "pick-amiga", "/Amiga/harddrives/Other.hdf");
    DRIVE(1, "", next, NULL, "/Amiga/harddrives/Work.vhd");
    DRIVE(1, "/Amiga/harddrives/Work.vhd", top, "pick-chosen", "/Amiga/harddrives/Work.vhd");
    DRIVE(0, "", top, "pick-own", "harddrives/Other.hdf");
    DRIVE(0, "harddrives/Work.vhd", top, NULL, "harddrives/Work.vhd");
    /* ---- the Floppies and the Storage page go through the folders ---- */
#define DID(want) do { if (strcmp(did, want)) { printf("FAIL: line %d: did \"%s\"\n", __LINE__, did); failed = 1; } did[0] = 0; } while (0)
#define DELETE() (key(DEL, 0), key(RETURN, 0))
#define PAGE_AT(x) (h6_menu_close(), poll(), h6_menu_open(), poll(), click(x, 112))
    tree = 1;
    cp.state = H6_CP_NONE;              /* the checks above left a checkpoint */
    off = 1;
    did[0] = 0;
    PAGE_AT(421);
    picture("nav-floppies");            /* Games/, Tools/, Boot.adf, Workbench.adf; Games/ marked */
    DELETE();
    DID("");                            /* a folder is not deleted */
    key(ESC, 0);
    PAGE_AT(421);
    key(DOWN, 0), key(DOWN, 0);
    DELETE();
    DID("delete /Amiga/floppies/Boot.adf");
    key(BACKSPACE, 0);                  /* nothing in baremetal/: no way up from here */
    DELETE();
    DID("delete /Amiga/floppies/Boot.adf");
    key(UP, 0), key(UP, 0), key(RETURN, 0);
    picture("nav-games");               /* .., Extra/, the two disks; Extra/ marked */
    key(DOWN, 0);
    DELETE();
    DID("delete /Amiga/floppies/Games/Defender of the Crown (Cinemaware) (Disk 1 of 2).adf");
    key(UP, 0);                         /* a folder marked: New goes into the one shown */
    type_text("n"), type_text("save"), key(RETURN, 0);
    DID("adf /Amiga/floppies/Games/save.adf");
    key(RETURN, 0);
    DELETE();
    DID("delete /Amiga/floppies/Games/Extra/Deep.adf");
    type_text("r"), key(BACKSPACE, 0), type_text("t"), key(RETURN, 0);
    DID("rename /Amiga/floppies/Games/Extra/Deep.adf Deet.adf");
    key(LEFT, 0);                       /* up, onto Extra/ */
    key(DOWN, 0);
    DELETE();
    DID("delete /Amiga/floppies/Games/Defender of the Crown (Cinemaware) (Disk 1 of 2).adf");
    key(LEFT, 0), key(DOWN, 0), key(RETURN, 0);
    DELETE();
    DID("delete /Amiga/floppies/Tools/Tool.adf");
    click(300, 182);                    /* the way up, by mouse, then Games/ */
    click(300, 182);
    click(300, 248);
    DELETE();
    DID("delete /Amiga/floppies/Games/Defender of the Crown (Cinemaware) (Disk 2 of 2).adf");

    /* Device 0 as a folder: in, and "use this folder"; those for shared files and the whole stick from the top */
    static const uint8_t in[] = { RETURN, RETURN, 0 }, second[] = { DOWN, RETURN, RETURN, 0 }, file[] = { DOWN, DOWN, RETURN, 0 },
        image[] = { RETURN, DOWN, RETURN, 0 }, share[] = { UP, RETURN, DOWN, RETURN, RETURN, 0 },
        music[] = { UP, RETURN, DOWN, RETURN, DOWN, RETURN, RETURN, 0 }, whole[] = { UP, RETURN, DOWN, DOWN, RETURN, 0 },
        look[] = { RETURN, 0 };
    DRIVE(1, "", in, "pick-folders", "/Amiga/harddrives/Old");
    DRIVE(1, "", second, NULL, "/Amiga/harddrives/Dh1");
    DRIVE(1, "", file, NULL, "/Amiga/harddrives/Work.vhd");
    DRIVE(1, "", image, NULL, "/Amiga/harddrives/Old/System.vhd");
    DRIVE(1, "", share, NULL, "/Amiga/shared");
    DRIVE(1, "", music, NULL, "/Amiga/shared/Music");
    DRIVE(1, "", whole, NULL, "/");
    DRIVE(1, "/Amiga/harddrives/Dh1", in, "pick-folder-chosen", "/Amiga/harddrives/Dh1");
    DRIVE(1, "/Amiga/shared", in, "pick-top", "/Amiga/shared");
    DRIVE(1, "/Amiga/shared/Music", look, NULL, "");        /* only into it: not yet chosen */

    PAGE_AT(297);
    picture("nav-storage");             /* Old/ and Work.vhd: Dh1 is a drive itself, with no images in it */
    key(DOWN, 0);
    DELETE();
    DID("delete /Amiga/harddrives/Work.vhd");
    key(UP, 0), key(RETURN, 0);
    DELETE();
    DID("delete /Amiga/harddrives/Old/System.vhd");
    key(DOWN, 0), key(DOWN, 0);         /* and nothing after it */
    DELETE();
    DID("delete /Amiga/harddrives/Old/System.vhd");
    type_text("n"), type_text("two"), key(RETURN, 0);
    DID("vhd /Amiga/harddrives/Old/two.vhd");
    /* what it holds, with Tab, or the mouse; the kind with Down */
    type_text("n"), type_text("three");
    picture("new-ready");
    key(TAB, 0);
    picture("new-table");
    key(RETURN, 0);
    DID("vhd-empty /Amiga/harddrives/Old/three.vhd");
    type_text("n"), type_text("four"), key(DOWN, 0);
    click(400 + 20 + 40, 360 - 110 - 45 + 176 + 10);
    key(RETURN, 0);
    DID("hdf /Amiga/harddrives/Old/four.hdf");
    type_text("n"), key(DOWN, 0), key(ESC, 0);

    /* asked for over the network, the page in a folder: made in /Amiga/harddrives, and the page stays where it was */
    char why[128];
    h6_disk_file(1, "new", "net.vhd", "", 100, why, sizeof why);
    DID("vhd /Amiga/harddrives/net.vhd");
    h6_disk_file(1, "newtable", "net.hdf", "", 100, why, sizeof why);
    DID("hdf-empty /Amiga/harddrives/net.hdf");
    h6_disk_file(0, "delete", "/Amiga/floppies/Games/Extra/Deep.adf", "", 0, why, sizeof why);
    DID("delete /Amiga/floppies/Games/Extra/Deep.adf");
    poll();
    DELETE();
    DID("delete /Amiga/harddrives/Old/System.vhd");

    /* a folder the running Amiga has as its drive: what is in it is in use */
    off = 0;
    strcpy(config.harddrive, "/Amiga/harddrives/Old");
    PAGE_AT(297);
    key(RETURN, 0);
    picture("nav-in-use");
    DELETE();
    DID("");
    config.harddrive[0] = 0;
    off = 1;

    /* with files in baremetal/ too, that is above /Amiga's */
    own_too = 1;
    PAGE_AT(421);
    key(LEFT, 0);
    picture("nav-own");                 /* /Amiga/floppies/ marked, then Mine.adf */
    key(DOWN, 0);
    DELETE();
    DID("delete baremetal/floppies/Mine.adf");
    key(UP, 0), key(RETURN, 0), key(DOWN, 0), key(DOWN, 0);
    DELETE();
    DID("delete /Amiga/floppies/Boot.adf");

    /* the wheel: three rows a notch, the marked row stays in sight; nothing moves where all is seen */
#define WHEEL(n) (h6_menu_wheel(n), poll())
    own_too = 0;
    PAGE_AT(421);
    WHEEL(-1);
    key(DOWN, 0), key(DOWN, 0);
    DELETE();
    DID("delete /Amiga/floppies/Boot.adf");
    tree = 2;                           /* forty disks */
    PAGE_AT(421);
    WHEEL(-1);
    picture("wheel-1");                 /* from the fourth on, that marked */
    DELETE();
    DID("delete /Amiga/floppies/Disk 04.adf");
    WHEEL(1);
    DELETE();
    DID("delete /Amiga/floppies/Disk 04.adf");  /* still in sight */
    WHEEL(-3), WHEEL(-3), WHEEL(-3), WHEEL(-3);
    picture("wheel-end");
    DELETE();
    DID("delete /Amiga/floppies/Disk 25.adf");
    click(300, 182 + 15 * 22);          /* the last row seen */
    DELETE();
    DID("delete /Amiga/floppies/Disk 40.adf");
    key(DEL, 0);
    WHEEL(5);                           /* not behind a question */
    key(RETURN, 0);
    DID("delete /Amiga/floppies/Disk 40.adf");
    WHEEL(100);
    DELETE();
    DID("delete /Amiga/floppies/Disk 16.adf");
    key(UP, 0);
    DELETE();
    DID("delete /Amiga/floppies/Disk 15.adf");
    /* and in the picker of the settings */
    configs_there = 1;
    loaded.df0[0] = 0, loaded.floppydrives = 1;
    h6_menu_close(), poll(), h6_menu_open(), poll();
    key(RETURN, 0), key(TAB, 0);        /* Settings, its Drives page */
    key(DOWN, 0);
    key(DOWN, 0);
    key(RETURN, 0);                     /* CD0 */
    picture("cd-picker");
    key(DOWN, 0), key(RETURN, 0);
    key(DOWN, 0), key(RIGHT, 0);        /* beside Floppy drives */
    key(RETURN, 0);                     /* Floppy speed: from 1x to 4x */
    picture("floppy-speed");
    key(DOWN, 0), key(DOWN, 0), key(RETURN, 0);
    key(DOWN, 0), key(RETURN, 0);       /* DF0: the way up, then the disks */
    WHEEL(-2);
    picture("wheel-picker");
    key(RETURN, 0);
    for (int i = 0; i < 12; i++)
        key(DOWN, 0);
    memset(&asked, 0, sizeof asked);
    key(RETURN, 0);
    CHECK(!strcmp(asked.df0, "/Amiga/floppies/Disk 06.adf"));
    CHECK(asked.floppyspeed == 4);
    CHECK(!strcmp(asked.cd, "/Amiga/cdroms/Two.iso"));
    /* the Configs page's drives, the CD after them; and the summary, at its shortest and its longest */
    {
        h6_config_t before_it = loaded;
        loaded.floppydrives = 2;
        strcpy(loaded.kickstart, "/Amiga/roms/kick31.rom");
        loaded.chipmem = 512, loaded.fastmem = 0, loaded.z3mem = 0, loaded.graphicscard = 0, loaded.cpuspeed = 2;
        h6_menu_close(), poll(), h6_menu_open(), poll();
        picture("configs-plain");
        loaded.chipmem = 2048, loaded.fastmem = 8, loaded.z3mem = 128, loaded.graphicscard = 1, loaded.rtgmem = 16, loaded.ntsc = 1, loaded.cpuspeed = 1, loaded.network = 1;
        h6_menu_close(), poll(), h6_menu_open(), poll();
        picture("configs-drives");
        key(RETURN, 0), key(TAB, 0), key(TAB, 0), key(TAB, 0);
        picture("settings-network");
        key(ESC, 0);
        /* read only, for a device that is a folder: beside it. Device 1 is none, so has no choice */
        h6_menu_close(), poll(), h6_menu_open(), poll();
        key(RETURN, 0), key(TAB, 0), key(RIGHT, 0), key(RETURN, 0);
        picture("access");
        key(DOWN, 0), key(RETURN, 0), key(DOWN, 0), key(RETURN, 0);
        picture("access-set");
        for (int i = 0; i < 12; i++)
            key(DOWN, 0);
        memset(&asked, 0, sizeof asked);
        key(RETURN, 0);
        CHECK(asked.harddrivereadonly == 1 && !asked.harddrive1readonly && !strcmp(asked.harddrive, loaded.harddrive));
        loaded = before_it;
    }
    /* with four drives, the most rows there are */
    loaded.floppydrives = 4;
    h6_menu_close(), poll(), h6_menu_open(), poll();
    key(RETURN, 0), key(TAB, 0);
    picture("drives-four");
    key(ESC, 0), key(ESC, 0);
    /* the System page, two settings to a line: the keys stay on their side, and Left and Right change it */
    loaded.cpuspeed = 0, loaded.graphicscard = 1, loaded.chipmem = 2048, loaded.fastmem = 8, loaded.z3mem = 0, loaded.rtgmem = 8, loaded.ntsc = 0, loaded.port0 = 1, loaded.port1 = 2;
    h6_menu_close(), poll(), h6_menu_open(), poll();
    key(RETURN, 0);
    key(RETURN, 0);                     /* Amiga type: the one there is */
    picture("system-type");
    key(RETURN, 0);
    key(RIGHT, 0), key(RETURN, 0);      /* CPU speed: apx A1200 */
    key(DOWN, 0), key(RETURN, 0);
    picture("system");
    key(DOWN, 0), key(RETURN, 0);       /* Extended ROM: a list wider than its box */
    picture("system-extrom");
    key(ESC, 0);
    key(DOWN, 0), key(LEFT, 0);         /* Chip memory: from 2 MB to 512 KB */
    key(RETURN, 0);
    picture("system-chipmem");
    key(UP, 0), key(UP, 0), key(RETURN, 0);
    key(RIGHT, 0), key(RETURN, 0);      /* Fast memory: from 8 to 2 MB */
    picture("system-fastmem");
    key(UP, 0), key(UP, 0), key(RETURN, 0);
    key(LEFT, 0);
    key(DOWN, 0), key(RETURN, 0);       /* Z3 fast memory: from none to 128 MB */
    for (int i = 0; i < 8; i++)
        key(DOWN, 0);
    picture("system-z3mem");
    key(RETURN, 0);
    key(RIGHT, 0), key(RETURN, 0);      /* Video: NTSC */
    key(DOWN, 0), key(RETURN, 0);
    key(DOWN, 0), key(RETURN, 0);       /* RTG memory: from 8 to 16 MB */
    picture("system-rtgmem");
    key(DOWN, 0), key(RETURN, 0);
    key(LEFT, 0);                       /* Graphics card: off */
    key(RETURN, 0), key(DOWN, 0), key(RETURN, 0);
    key(RIGHT, 0), key(RETURN, 0);      /* and its memory can no longer be set */
    picture("system-rtg-off");
    key(DOWN, 0);                       /* Amiga port 2: mouse */
    key(RETURN, 0), key(UP, 0), key(RETURN, 0);
    key(LEFT, 0), key(RETURN, 0);       /* Amiga port 1: joystick */
    key(DOWN, 0), key(RETURN, 0);
    for (int i = 0; i < 3; i++)
        key(DOWN, 0);                   /* past OK and Cancel, to Apply */
    memset(&asked, 0, sizeof asked);
    key(RETURN, 0);
    CHECK(asked.cpuspeed == 1 && !asked.graphicscard && asked.fastmem == 2 && asked.ntsc == 1);
    CHECK(asked.port0 == 2 && asked.port1 == 1 && asked.rtgmem == 16 && asked.chipmem == 512 && asked.z3mem == 128);
    key(ESC, 0), key(ESC, 0);
    /* a Z3 size from a file that is not offered: in the list as well, and kept */
    loaded.z3mem = 4;
    h6_menu_close(), poll(), h6_menu_open(), poll();
    key(RETURN, 0);
    for (int i = 0; i < 3; i++)
        key(DOWN, 0);
    key(RETURN, 0);
    picture("system-z3mem-small");
    key(RETURN, 0);
    for (int i = 0; i < 5; i++)
        key(DOWN, 0);
    memset(&asked, 0, sizeof asked);
    key(RETURN, 0);
    CHECK(asked.z3mem == 4 && asked.fastmem == 8);
    key(ESC, 0), key(ESC, 0);
    h6_menu_close(), poll(), h6_menu_open(), poll();
    key(RETURN, 0);
    for (int i = 0; i < 3; i++)
        key(DOWN, 0);
    key(RETURN, 0), key(UP, 0), key(RETURN, 0);     /* the one above it: 128 MB */
    for (int i = 0; i < 5; i++)
        key(DOWN, 0);
    memset(&asked, 0, sizeof asked);
    key(RETURN, 0);
    CHECK(asked.z3mem == 128);
    loaded.z3mem = 0;
    key(ESC, 0), key(ESC, 0);
    /* saved for the running Amiga: what only Restart brings is said to, as its own reset does not; the rest is just "Saved." */
    int was_off = off;
    off = 0;
    saves = 1;
    config = loaded;
    for (int i = 0; i < 4; i++) {
        runs = i != 3;
        h6_menu_close(), poll(), h6_menu_open(), poll();
        key(RETURN, 0);
        if (i == 1) {
            key(TAB, 0), key(TAB, 0);   /* Sound: a drive's sound, which is heard at once */
            key(DOWN, 0), key(RIGHT, 0);
        } else if (i != 2) {
            key(DOWN, 0), key(DOWN, 0), key(RIGHT, 0);
            key(RETURN, 0), key(UP, 0), key(RETURN, 0);     /* Fast memory: from 8 to 4 MB */
        }
        for (int k = 0; k < 12; k++)
            key(DOWN, 0);
        memset(&asked, 0, sizeof asked);
        key(RETURN, 0);                 /* Apply */
        picture(i == 0 ? "saved-restart" : "saved");
        CHECK(asked.fastmem == (i == 0 || i == 3 ? 4 : 8));
        CHECK(i != 1 || asked.floppyclick != loaded.floppyclick || asked.hardsound != loaded.hardsound);
        CHECK(i == 0 ? note_ends() > 500 : note_ends() > 240 && note_ends() < 310);
        key(ESC, 0);
    }
    runs = saves = 0;
    off = was_off;
    memset(&config, 0, sizeof config);
    configs_there = 0;
    tree = 1;
    own_too = 1;
    PAGE_AT(421);
    key(DOWN, 0), key(DOWN, 0);

    /* the stick is pulled in a folder */
    key(UP, 0), key(UP, 0), key(RETURN, 0);
    stick_in = 0;
    poll();
    key(RETURN, 0), key(LEFT, 0), key(DOWN, 0);
    picture("nav-no-stick");
    DELETE();
    DID("");
    puts(failed ? "screen: FAILED" : "screen: OK");
    return failed;
}
