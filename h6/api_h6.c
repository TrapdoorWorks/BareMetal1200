/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The network API on the machine: the socket, and what api/api.c asks of the machine (api_machine_t). Everything here
 * runs in the machine's loop with the chips' lock held, so it never waits for the network and does one small piece of
 * work each turn. Off unless the network settings (netfile_h6.h) have it on, with a password.
 *
 * What the settings screen also does is asked of it (floppy_h6.c), so that there is one way of doing it and the screen
 * shows what has changed.
 */

#include <stddef.h>
#include <stdint.h>

#include "api_h6.h"
#include "api/api.h"
#include "adf_h6.h"
#include "chip_h6.h"
#include "config_h6.h"
#include "ecm_h6.h"
#include "ftp_h6.h"
#include "dosdir_h6.h"
#include "floppy_h6.h"
#include "log_h6.h"
#include "net.h"
#include "netfile_h6.h"
#include "net_host.h"
#include "perf_h6.h"
#include "setup_h6.h"
#include "share_h6.h"
#include "support.h"
#include "usb_h6.h"

extern void *calloc(size_t n, size_t size);

/* api_machine_t passes a ctx that there is no use for: there is one machine */
#pragma GCC diagnostic ignored "-Wunused-parameter"

#define VERSION     H6_VERSION
#define SEND_MOST   4096                /* bytes given to the network a turn */
#define LEAVING     2                   /* connections answered and waiting for the other end to close */
#define LEAVE_MS    2000u
#define RETRY_MS    1000u               /* to listen again */
#define WAITING     6                   /* connections that have not had their turn */
#define WAIT_MS     20000u              /* one that has said nothing by then is closed */
#define CONFIGS     256

static api_t *api;
static int listener = -1, client = -1;
static void drop_client(void);
static uint32_t tried;
static struct {
    int s;                              /* a socket + 1, so that 0 is none */
    uint32_t since;
} leaving[LEAVING], waiting[WAITING];  /* waiting: in the order they came */

/* ---- text ---- */

static void copy_text(char *to, const char *from, uint32_t room)
{
    uint32_t n = 0;

    for (; from[n] && n + 1 < room; n++)
        to[n] = from[n];
    to[n] = 0;
}

static int refuse(char *err, const char *why, int code)
{
    copy_text(err, why, API_ERR_MAX);
    return code;
}

/* a configuration's path (UTF-8) as Latin-1; what has no Latin-1 character is a '?' */
static void latin1(char *to, const char *from, uint32_t room)
{
    const uint8_t *p = (const uint8_t *)from;
    uint32_t n = 0;

    while (*p && n + 1 < room) {
        uint32_t c = *p++;
        if (c >= 0x80) {
            if ((c == 0xc2 || c == 0xc3) && (*p & 0xc0) == 0x80) {
                c = (c & 3) << 6 | (*p++ & 0x3f);
            } else {
                while ((*p & 0xc0) == 0x80)
                    p++;
                c = '?';
            }
        }
        to[n++] = (char)c;
    }
    to[n] = 0;
}

static void join(char *to, const char *a, const char *b, const char *c, uint32_t room)
{
    uint32_t n = 0;

    for (const char *const parts[] = { a, b, c }, *const *part = parts; part < parts + 3; part++)
        for (const char *p = *part; *p && n + 1 < room; p++)
            to[n++] = *p;
    to[n] = 0;
}

static uint8_t fold(uint8_t c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7))
        return c + 32;
    return c;
}

/* 1 if a sorts before b, ignoring case */
static int before(const char *a, const char *b)
{
    while (*a && fold((uint8_t)*a) == fold((uint8_t)*b))
        a++, b++;
    return fold((uint8_t)*a) < fold((uint8_t)*b);
}

/* name into its place among the 0 ended names in to: 0, or -1 without room */
static int add_sorted(char *to, uint32_t room, uint32_t *used, const char *name)
{
    uint32_t at = 0, n = 0;

    while (name[n])
        n++;
    n++;
    if (*used + n > room)
        return -1;
    while (at < *used && !before(name, to + at)) {
        while (to[at])
            at++;
        at++;
    }
    for (uint32_t i = *used; i > at; i--)
        to[i - 1 + n] = to[i - 1];
    for (uint32_t i = 0; i < n; i++)
        to[at + i] = name[i];
    *used += n;
    return 0;
}

/* ---- the machine ---- */

static void m_info(void *ctx, api_info_t *out)
{
    out->version = VERSION;
    copy_text(out->config, h6_setup_name(), sizeof out->config);
    out->stopped = h6_machine_stopped();
}

static int m_busy(void *ctx)
{
    /* an upload over FTP counts too: a restart or a change of disk in the middle of it would leave the stick untidy */
    return h6_menu_busy() || h6_ftp_uploading();
}

static int m_reset(void *ctx, char *err)
{
    if (h6_machine_stopped())
        return refuse(err, "the Amiga is off", API_CONFLICT);
    h6_reset_request();
    return API_OK;
}

static void m_reboot(void *ctx)
{
    h6_reboot_request();                /* h6_power_poll() waits for the stick to be at rest */
}

/* load a configuration and start the Amiga with it, or restart it */
static int start(const char *name, char *err)
{
    err[0] = 0;
    if (h6_setup_choose(name, err, API_ERR_MAX))
        return err[0] ? API_CONFLICT : refuse(err, "the configuration cannot be used", API_CONFLICT);
    h6_menu_start();
    return API_OK;
}

static int m_config_start(void *ctx, const char *name, char *err)
{
    static char found[H6_CONFIG_NAME_MAX + 1];
    int r = h6_menu_config_find(name, found, err, API_ERR_MAX);

    return r ? r : start(found, err);
}

static int m_power(void *ctx, int on, char *err)
{
    static char name[H6_CONFIG_NAME_MAX + 1];
    char why[H6_CONFIG_ERR_MAX];

    if (on == !h6_machine_stopped())
        return API_OK;
    if (!on) {
        h6_menu_stop();
        return API_OK;
    }
    if (h6_setup_active())
        copy_text(name, h6_setup_name(), sizeof name);
    else if (!usb_h6_disk_sectors() || share_open(h6_setup_raw) || h6_config_default(name, why, sizeof why) != 1)
        return refuse(err, "no configuration to start: use /v1/configs/NAME:start", API_CONFLICT);
    return start(name, err);
}

static int m_drive_count(void *ctx)
{
    return h6_menu_units();
}

static void m_drive_info(void *ctx, int drive, api_drive_t *out)
{
    latin1(out->image, h6_menu_disk(drive), sizeof out->image);
    out->writable = out->image[0] && h6_adf_writable(drive);
    out->busy = h6_floppy_drive_busy(drive);
}

static int m_drive_ready(void *ctx, int drive, char *err)
{
    return h6_floppy_ready(drive) ? refuse(err, "what the Amiga wrote cannot be saved to the stick", API_CONFLICT)
                                  : API_OK;
}

/* the image image_open() found */
static struct {
    char path[sizeof "baremetal/floppies/" + API_FILE_MAX];
    share_entry_t entry;
    uint32_t cluster, size;
} image;

/* the file again, as the stick has it now: 1 the same, 0 not. Others open the stick between our turns */
static int image_there(share_entry_t *file)
{
    return usb_h6_disk_sectors() && !share_open(h6_setup_raw) && share_lookup(0, image.path, file) == 1 &&
           !file->directory && file->cluster == image.cluster && file->size == image.size;
}

static int m_image_open(void *ctx, const char *name, uint32_t *size, char *err)
{
    if (!usb_h6_disk_sectors() || share_open(h6_setup_raw))
        return refuse(err, "there is no stick", API_CONFLICT);
    join(image.path, name[0] == '/' ? "" : "baremetal/floppies/", name, "", sizeof image.path);
    if (share_lookup(0, image.path, &image.entry) != 1 || image.entry.directory)
        return refuse(err, "there is no such file in floppies/", API_NOT_FOUND);
    if (image.entry.size > 0xffffffffu)
        return refuse(err, "not an .adf disk image (880 KB or 1760 KB)", API_BAD);
    image.cluster = image.entry.cluster;
    image.size = *size = (uint32_t)image.entry.size;
    return API_OK;
}

static int m_image_read(void *ctx, uint32_t offset, void *to, uint32_t length)
{
    static share_entry_t file;

    if (!image_there(&file))
        return -1;
    return share_read(&file, offset, to, length) == (int32_t)length ? 0 : -1;
}

static int m_drive_insert(void *ctx, int drive, const void *data, uint32_t size, char *err)
{
    static share_entry_t file;

    if (size != image.size || !image_there(&file))
        return refuse(err, "the file on the stick has changed", API_CONFLICT);
    if (drive >= h6_menu_units())
        return refuse(err, "no such drive", API_NOT_FOUND);
    h6_menu_mount(drive, &file, data, size);
    return API_OK;
}

static int m_drive_eject(void *ctx, int drive, int discard, char *err)
{
    return h6_menu_eject(drive, discard)
               ? refuse(err, "the disk has changes the stick would not take (?discard=1 loses them)", API_CONFLICT)
               : API_OK;
}

static int m_cd_info(void *ctx, char *path)
{
    latin1(path, h6_menu_cd(), API_PATH_MAX + 1);
    return h6_dosdir_cd_drive();
}

static int m_cd_change(void *ctx, const char *path, char *err)
{
    static char utf8[2 * API_PATH_MAX + 1];
    uint32_t n = 0;

    for (; *path; path++) {
        uint8_t c = (uint8_t)*path;
        if (c >= 0x80)
            utf8[n++] = (char)(0xc0 | c >> 6);
        utf8[n++] = (char)(c < 0x80 ? c : 0x80 | (c & 0x3f));
    }
    utf8[n] = 0;
    if (n > H6_CONFIG_PATH_MAX)
        return refuse(err, "that path is too long", API_BAD);
    int r = h6_menu_cd_change(utf8);
    return r < 0 ? refuse(err, "there is no such file, or it is not a CD image (.iso)", API_BAD) :
           r ? refuse(err, "there is no CD drive", API_CONFLICT) : API_OK;
}

static int m_list(void *ctx, int what, char *to, uint32_t room, char *err)
{
    static char names[CONFIGS][H6_CONFIG_NAME_MAX + 1];
    static char name[H6_CONFIG_PATH_MAX + 1];
    uint32_t used = 0;
    int count = 0;

    if (!usb_h6_disk_sectors() || share_open(h6_setup_raw))
        return refuse(err, "there is no stick", API_CONFLICT);
    if (what == API_LIST_CONFIGS) {
        int n = h6_config_list(names, CONFIGS, err, API_ERR_MAX);
        if (n < 0)
            return API_CONFLICT;
        for (int i = 0; i < n && i < CONFIGS && !add_sorted(to, room, &used, names[i]); i++)
            count++;
        return count;
    }
    int kind = what == API_LIST_ROMS ? H6_MENU_ROMS : what == API_LIST_HARDFILES ? H6_MENU_HARDFILES :
               what == API_LIST_SHARED ? H6_MENU_FOLDERS : what == API_LIST_CDROMS ? H6_MENU_DISCS : H6_MENU_FLOPPIES;
    int n = h6_menu_offer(kind);
    for (int i = 0; i < n; i++) {
        const char *leaf;
        latin1(name, h6_menu_offered(kind, i), sizeof name);
        leaf = name;
        if (what == API_LIST_FLOPPIES) {        /* only those directly in a folder: ours by file name, */
            int deeper = 0, away = name[0] == '/';      /* /Amiga/floppies' by the whole path */
            if (!away)
                leaf = name + sizeof "floppies/" - 1;
            for (const char *p = away ? name + sizeof "/Amiga/floppies/" - 1 : leaf; *p; p++)
                deeper |= *p == '/';
            if (deeper)
                continue;
        }
        if (add_sorted(to, room, &used, leaf))
            break;
        count++;
    }
    return count;
}

static int m_hd_info(void *ctx, int unit, api_hd_t *out)
{
    static h6_menu_hd_t hd;
    static const char *const states[] = { "none", "active", "merging", "unusable" };

    if (!h6_menu_hd(unit, &hd))
        return 0;
    latin1(out->image, hd.image, sizeof out->image);
    out->checkpoint = states[hd.cp.state];
    out->percent = hd.cp.percent;
    out->size_mb = hd.cp.mb;
    out->warning = hd.cp.state == H6_CP_ACTIVE && hd.cp.percent >= H6_CP_WARN;
    out->busy = hd.busy;
    out->progress = hd.progress;
    copy_text(out->error, hd.cp.why[0] ? hd.cp.why : hd.error, sizeof out->error);
    return 1;
}

static int m_checkpoint(void *ctx, int unit, int action, uint32_t mb, char *err)
{
    return h6_menu_checkpoint(unit, action == API_CP_TAKE ? H6_MENU_TAKE : action == API_CP_REVERT ? H6_MENU_REVERT
                              : H6_MENU_MERGE, mb, err, API_ERR_MAX);
}

static int m_config_default(void *ctx, char *name)
{
    char why[H6_CONFIG_ERR_MAX];

    return usb_h6_disk_sectors() && !share_open(h6_setup_raw) && h6_config_default(name, why, sizeof why) == 1;
}

static int m_config_read(void *ctx, const char *name, char *text, uint32_t room, char *err)
{
    static char found[H6_CONFIG_NAME_MAX + 1];
    static char path[sizeof "baremetal/configs/" + H6_CONFIG_NAME_MAX + 4];
    share_entry_t file;
    int r = h6_menu_config_find(name, found, err, API_ERR_MAX);

    if (r)
        return r;
    join(path, "baremetal/configs/", found, ".cfg", sizeof path);
    if (share_lookup(0, path, &file) != 1 || file.size > room ||
        share_read(&file, 0, text, (uint32_t)file.size) != (int32_t)file.size)
        return refuse(err, "the file is too long or cannot be read", API_CONFLICT);
    return (int)file.size;
}

static int m_config_write(void *ctx, const char *name, const char *text, uint32_t length, char *err)
{
    return h6_menu_config_write(name, text, length, err, API_ERR_MAX);
}

static int m_config_delete(void *ctx, const char *name, char *err)
{
    return h6_menu_config_delete(name, err, API_ERR_MAX);
}

static int m_config_rename(void *ctx, const char *name, const char *to, char *err)
{
    return h6_menu_config_rename(name, to, err, API_ERR_MAX);
}

static int m_config_set_default(void *ctx, const char *name, char *err)
{
    return h6_menu_config_default(name, err, API_ERR_MAX);
}

static uint32_t m_log_read(void *ctx, uint32_t from, char *to, uint32_t room, uint32_t *first)
{
    return h6_log_read(from, to, room, first);
}

typedef struct {
    char *at;
    uint32_t room, used;
} text_t;

static void say(text_t *t, const char *s)
{
    while (*s && t->used + 1 < t->room)
        t->at[t->used++] = *s++;
    t->at[t->used] = 0;
}

static void say_number(text_t *t, uint64_t n)
{
    char digits[21];
    int i = sizeof digits - 1;

    digits[i] = 0;
    do
        digits[--i] = (char)('0' + n % 10);
    while (n /= 10);
    say(t, digits + i);
}

static void say_field(text_t *t, const char *name, uint64_t n)
{
    say(t, name);
    say_number(t, n);
}

static void m_status(void *ctx, char *to, uint32_t room)
{
    text_t t = { to, room, 0 };
    uint64_t now, hz;

    __asm__ volatile("mrs %0, CNTPCT_EL0; mrs %1, CNTFRQ_EL0" : "=r"(now), "=r"(hz));
    say_field(&t, "uptime ", now / hz);
    say(&t, " s\n");

    say(&t, "job: runs, average us, worst us (since power on)\n");
    for (int job = 0; job < H6_PERF_JOBS; job++) {
        uint32_t runs, average, worst;
        const char *name = h6_perf_get(job, (uint32_t)hz, &runs, &average, &worst);
        if (!name)
            continue;
        say(&t, name);
        say_field(&t, ": ", runs);
        say_field(&t, ", ", average);
        say_field(&t, ", ", worst);
        say(&t, "\n");
    }

    net_status_t net;
    ns_status(&net);
    say_field(&t, "network: link ", net.link != 0);
    say_field(&t, ", address ", net.ip >> 24);
    say_field(&t, ".", net.ip >> 16 & 255);
    say_field(&t, ".", net.ip >> 8 & 255);
    say_field(&t, ".", net.ip & 255);
    say_field(&t, ", frames in ", net.rx_frames);
    say_field(&t, ", out ", net.tx_frames);
    say_field(&t, ", dropped ", net.rx_dropped);
    say_field(&t, ", not sent ", net.tx_failed);
    say_field(&t, ", sockets ", (uint32_t)net.sockets);

    struct ecm_h6_stats usb;
    ecm_h6_stats(&usb);
    say_field(&t, "\nUSB Ethernet: present ", usb.present != 0);
    say_field(&t, ", errors ", usb.errors);
    say_field(&t, ", Mbit/s ", usb.down_mbps);
    say_field(&t, "\nUSB stick: ", usb_h6_disk_sectors() / 2048);
    say(&t, " MB\n");
}

static int m_mem_check(void *ctx, uint32_t address, uint32_t length)
{
    /* chip memory ends where fast memory begins, so two good ends are enough */
    return h6_amiga_ram(address) && h6_amiga_ram(address + length - 1);
}

static int m_mem_read(void *ctx, uint32_t address, void *to, uint32_t length)
{
    uint8_t *out = to;

    for (uint32_t i = 0; i < length; i++) {
        const volatile uint8_t *p = h6_amiga_ram(address + i);
        if (!p)
            return -1;
        out[i] = *p;
    }
    return 0;
}

static void m_settings_get(void *ctx, api_settings_info_t *out)
{
    h6_settings_t s;

    h6_settings_get(&s);
    out->zone = s.zone;
    for (int i = 0; i < 64; i++) {
        out->host[i] = s.host[i];
        out->ssid[i] = s.ssid[i];
    }
    out->passphrase_set = s.passphrase_set;
    out->api = s.api;
    out->ftp = s.ftp;
    out->password_set = s.password_set;
    out->key_set = s.key_set;
}

static int m_settings_set(void *ctx, const char *name, const char *value, char *err)
{
    int r = h6_settings_set(name, value, err, API_ERR_MAX);

    return !r ? API_OK : r == -1 ? API_BAD : API_CONFLICT;
}

static int m_linux(void *ctx, char *err)
{
    h6_linux_request();
    return API_OK;
}

static int m_menu(void *ctx, char *err)
{
    return h6_menu_toggle() ? refuse(err, "the Amiga is off: the menu stays on the screen", API_CONFLICT) : API_OK;
}

static int m_disk_file(void *ctx, int hard, const char *what, const char *name, const char *to, uint32_t mb, char *err)
{
    int r = h6_disk_file(hard, what, name, to, mb, err, API_ERR_MAX);

    return !r ? API_OK : r == -1 ? API_BAD : r == -3 ? API_NOT_FOUND : API_CONFLICT;
}

static int m_file_job(void *ctx, int *percent, char *message)
{
    return h6_file_job(percent, message, API_ERR_MAX);
}

extern uint16_t *framebuffer;       /* start_h6.c: what the display shows, 32 bits a pixel, little-endian */

static int m_screen_row(void *ctx, uint32_t y, uint8_t *to)
{
    (void)ctx;
    if (!framebuffer || y >= API_SCREEN_H)
        return -1;
    const volatile uint32_t *from = (const volatile uint32_t *)framebuffer + y * API_SCREEN_W;
    for (uint32_t x = 0; x < API_SCREEN_W; x++, to += 3) {
        uint32_t p = from[x];
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        p = __builtin_bswap32(p);
#endif
        to[0] = (uint8_t)p;
        to[1] = (uint8_t)(p >> 8);
        to[2] = (uint8_t)(p >> 16);
    }
    return 0;
}

static const api_machine_t machine = {
    .disk_file = m_disk_file,
    .file_job = m_file_job,
    .menu = m_menu,
    .settings_get = m_settings_get,
    .settings_set = m_settings_set,
    .screen_row = m_screen_row,
    .linux_restart = m_linux,
    .info = m_info,
    .busy = m_busy,
    .reset = m_reset,
    .reboot = m_reboot,
    .power = m_power,
    .drive_count = m_drive_count,
    .drive_info = m_drive_info,
    .drive_ready = m_drive_ready,
    .image_open = m_image_open,
    .image_read = m_image_read,
    .drive_insert = m_drive_insert,
    .drive_eject = m_drive_eject,
    .cd_info = m_cd_info,
    .cd_change = m_cd_change,
    .list = m_list,
    .hd_info = m_hd_info,
    .checkpoint = m_checkpoint,
    .config_default = m_config_default,
    .config_read = m_config_read,
    .config_write = m_config_write,
    .config_delete = m_config_delete,
    .config_rename = m_config_rename,
    .config_start = m_config_start,
    .config_set_default = m_config_set_default,
    .log_read = m_log_read,
    .status = m_status,
    .mem_check = m_mem_check,
    .mem_read = m_mem_read,
};

/* ---- the sockets ---- */

/* also after the settings were changed on the screen: all is closed, then opened again if the settings say so */
void h6_api_start(void)
{
    static char text[H6_NET_ROOM];
    static api_settings_t settings;
    static api_t *a;
    static uint8_t *room;
    int size;

    if (api) {
        if (client >= 0)
            drop_client();
        for (int i = 0; i < WAITING; i++) {
            if (waiting[i].s)
                ns_close(waiting[i].s - 1);
            waiting[i].s = 0;
        }
        if (listener >= 0)
            ns_close(listener);
        listener = -1;
        tried = 0;
        api = 0;
    }
    if (!usb_h6_disk_sectors() || share_open(h6_setup_raw) ||
        (size = h6_netfile_read(text)) <= 0)
        return;
    if (!api_settings_parse(&settings, text, (uint32_t)size)) {
        kprintf("[H6] API off\n");
        return;
    }
    if (!a)
        a = calloc(1, sizeof *a);
    if (!room)
        room = calloc(1, API_IMAGE_MAX);
    if (!a || !room) {
        kprintf("[H6] API off: no memory for it\n");
        return;
    }
    api_init(a, &machine, 0, &settings, room, API_IMAGE_MAX);
    api = a;
    kprintf("[H6] API on, port %d%s\n", (int)settings.port, settings.developer ? ", developer calls too" : "");
}

/* a socket of ours, which an Amiga reset is to leave alone */
static int accept_one(void)
{
    uint32_t ip;
    uint16_t port;
    int s = ns_accept(listener, &ip, &port);

    if (s >= 0)
        ns_keep(s);
    return s;
}

/*
 * Answered: say that nothing more comes, and close only when the other end has. A socket closed at once could still be
 * reset by an Amiga reset, or for what was never read, and the answer would be lost with it
 */
static void leave(int s, uint32_t now)
{
    int at = 0;

    ns_shutdown(s, NS_SHUT_WR);
    for (int i = 0; i < LEAVING; i++) {
        if (!leaving[i].s) {
            at = i;
            break;
        }
        if (now - leaving[i].since > now - leaving[at].since)
            at = i;
    }
    if (leaving[at].s)
        ns_close(leaving[at].s - 1);
    leaving[at].s = s + 1;
    leaving[at].since = now;
}

static void let_go(uint32_t now)
{
    static uint8_t rest[256];

    for (int i = 0; i < LEAVING; i++) {
        if (!leaving[i].s)
            continue;
        int n = ns_recv(leaving[i].s - 1, rest, sizeof rest, 0);
        if (n > 0 || n == -NS_EWOULDBLOCK) {
            if (now - leaving[i].since < LEAVE_MS)
                continue;
        }
        ns_close(leaving[i].s - 1);
        leaving[i].s = 0;
    }
}

static void listen_now(uint32_t now)
{
    if (!net_present() || (tried && now - tried < RETRY_MS))
        return;
    tried = now | 1;
    int s = ns_socket(NS_STREAM);
    if (s < 0)
        return;
    ns_keep(s);
    if (ns_bind(s, 0, api->settings.port) || ns_listen(s, 4)) {
        ns_close(s);
        return;
    }
    listener = s;
}

static void drop_client(void)
{
    api_close(api);
    ns_close(client);
    client = -1;
}

/* what has come in from the client, one piece */
static void take_in(void)
{
    static uint8_t in[1460];
    int n = ns_recv(client, in, sizeof in, 0);

    if (n > 0)
        api_receive(api, in, (uint32_t)n);
    else if (n != -NS_EWOULDBLOCK)
        drop_client();
}

/*
 * What there is to send, SEND_MOST bytes at most. Head and body go in the same turn: a small answer is then over at
 * once, and the client's next connection is not told that this one is still busy
 */
static void send_out(uint32_t now)
{
    for (uint32_t left = SEND_MOST; left;) {
        const uint8_t *data;
        uint32_t n = api_pull(api, &data);
        if (!n)
            break;
        int sent = ns_send(client, data, n < left ? n : left);
        if (sent <= 0) {
            if (sent && sent != -NS_EWOULDBLOCK)
                drop_client();
            return;
        }
        api_sent(api, (uint32_t)sent, now);
        left -= (uint32_t)sent;
    }
    if (api_done(api)) {
        api_close(api);
        leave(client, now);
        client = -1;
    }
}

static void stop_waiting(int i)
{
    for (; i < WAITING - 1; i++)
        waiting[i] = waiting[i + 1];
    waiting[WAITING - 1].s = 0;
}

/* a new connection waits; with no place left, the one that has waited longest is told to go */
static void wait_turn(int s, uint32_t now)
{
    if (waiting[WAITING - 1].s) {
        int oldest = waiting[0].s - 1;
        stop_waiting(0);
        ns_send(oldest, API_BUSY_ANSWER, sizeof API_BUSY_ANSWER - 1);
        leave(oldest, now);
    }
    for (int i = 0; i < WAITING; i++) {
        if (!waiting[i].s) {
            waiting[i].s = s + 1;
            waiting[i].since = now;
            return;
        }
    }
}

/*
 * The turn goes to the first that has sent something. A browser opens connections ahead of need: one with nothing to
 * say must not hold up the one with a request
 */
static void next_client(uint32_t now)
{
    static uint8_t in[1460];

    for (int i = 0; i < WAITING && waiting[i].s;) {
        int s = waiting[i].s - 1;
        int n = ns_recv(s, in, sizeof in, 0);
        if (n > 0) {
            stop_waiting(i);
            client = s;
            api_open(api, now);
            api_receive(api, in, (uint32_t)n);
            return;
        }
        if (n == -NS_EWOULDBLOCK && now - waiting[i].since < WAIT_MS) {
            i++;
            continue;
        }
        ns_close(s);
        stop_waiting(i);
    }
}

/* no connection being answered */
int h6_api_idle(void)
{
    return !api || client < 0;
}

void h6_api_poll(void)
{
    uint32_t now = net_time_ms();

    if (!api) {
        let_go(now);                    /* the answer that turned the API off */
        return;
    }

    if (listener < 0) {
        listen_now(now);
    } else {
        let_go(now);
        if (client >= 0)
            take_in();
    }

    api_step(api, now);                 /* with no connection too: a reboot is done from here */

    if (client >= 0)
        send_out(now);

    /* after that, so that a connection just finished with is not in the next one's way */
    if (listener < 0)
        return;
    int other = accept_one();
    if (other >= 0)
        wait_turn(other, now);
    if (client < 0)
        next_client(now);
}
