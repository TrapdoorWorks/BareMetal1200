/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The FTP server (ftp/ftp.c) on this machine: its sockets are net.h's, and its files the whole USB stick, read through
 * share_h6.c and written through write_h6.c (files) and store_h6.c (folders). In the app's folder (baremetal/ below:
 * share_set_home), logs is not on the stick: serial.log is what has gone to the serial port, timing.txt the timing
 * report, both read-only.
 *
 * The stick holds the owner's files, so:
 *   - an upload goes into free clusters and takes its name only when it is whole (write_h6.c)
 *   - nothing the machine or the Amiga is using is replaced, deleted or renamed, and that is asked again at the end of
 *     an upload, for a disk may have been put in a drive meanwhile
 *   - what the machine starts from and the stock system's folder are not changed (share_protected)
 *   - while an upload goes on, the Amiga's folder drive takes no writes (h6_store_hold)
 *   - a new baremetal/bin/Emu68.img is taken only if it starts as a kernel image does
 */

#include <stdint.h>

#include "ftp_h6.h"
#include "ftp/ftp.h"
#include "access_h6.h"
#include "chip_h6.h"
#include "dosdir_h6.h"
#include "log_h6.h"
#include "net.h"
#include "net_host.h"
#include "perf_h6.h"
#include "share_h6.h"
#include "store_h6.h"
#include "usb_h6.h"

#define PORT            21
#define DATA_PORT       50000
#define ROOT            "baremetal"
#define ROOT_LENGTH     9
#define FULL_MOST       250             /* a path from the stick's root, Latin-1 */
#define IMAGE           "baremetal/bin/Emu68.img"
#define IMAGE_LEAST     0x40000u
#define HEAD            64              /* bytes of an image looked at */
#define TIMING_MOST     1024

static ftp_t ftp;
static write_raw_t stick;
static const h6_store_t *store;
static int on;

static struct {
    int open;
    char full[FULL_MOST + 1];
    uint8_t head[HEAD];
    uint32_t size;
} up;
static h6_job_t job;

static struct {
    int open;                           /* 1 a file of the stick, 2 the text in memory */
    char full[FULL_MOST + 1];
    share_entry_t entry;
    uint64_t at, length;
} down;
static char text[H6_LOG_SIZE];          /* a log as it was when asked for */

static struct {
    int virtual_at;                     /* /logs: which comes next; the app's folder: 0 "logs" not given yet */
    int kind;                           /* 0 a folder of the stick, 1 the app's own, 2 its logs */
    share_dir_t at;
} listing;

static char reason[80];

/* ---- text ---- */

static uint32_t length_of(const char *s)
{
    uint32_t n = 0;
    while (s[n])
        n++;
    return n;
}

static void copy(void *to, const void *from, uint32_t n)
{
    uint8_t *t = to;
    const uint8_t *s = from;
    while (n--)
        *t++ = *s++;
}

static void clear(void *p, uint32_t n)
{
    uint8_t *b = p;
    while (n--)
        *b++ = 0;
}

static uint8_t fold(uint8_t c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7))
        return c + 32;
    return c;
}

/* the same but for case */
static int same(const char *a, const char *b)
{
    while (*a && fold((uint8_t)*a) == fold((uint8_t)*b))
        a++, b++;
    return !*a && !*b;
}

/* what the client sends as the stick's names are read: 0, or -1 for a character they have no room for */
static int latin1(const char *from, char *to, uint32_t room)
{
    const uint8_t *p = (const uint8_t *)from;
    uint32_t n = 0;

    while (*p) {
        uint32_t c = *p++;
        if (c >= 0x80) {
            if ((c != 0xc2 && c != 0xc3) || (*p & 0xc0) != 0x80)
                return -1;
            c = (c & 3) << 6 | (*p++ & 0x3f);
        }
        if (n + 1 >= room)
            return -1;
        to[n++] = (char)c;
    }
    to[n] = 0;
    return 0;
}

static void utf8(const char *from, char *to, uint32_t room)
{
    uint32_t n = 0;

    for (const uint8_t *p = (const uint8_t *)from; *p && n + 3 < room; p++) {
        if (*p < 0x80) {
            to[n++] = (char)*p;
        } else {
            to[n++] = (char)(0xc0 | *p >> 6);
            to[n++] = (char)(0x80 | (*p & 0x3f));
        }
    }
    to[n] = 0;
}

static int refuse(const char **why, int code, const char *says)
{
    *why = says;
    return code;
}

/* ---- the stick ---- */

static int reader(uint32_t lba, uint32_t count, void *data)
{
    return stick(lba, count, data, 0);
}

/* read the volume afresh: 0, or a reply */
static int look(const char **why)
{
    if (!usb_h6_disk_sectors() || share_open(reader))
        return refuse(why, 450, "There is no stick");
    return 0;
}

/* a path of the server's in the app's folder, however it was spelled: what follows the folder ("/logs"), or 0 */
static const char *in_app(const char *path)
{
    static char full[FULL_MOST + 1];

    return share_full(path, full, sizeof full) && full[0] != '/' ? full + ROOT_LENGTH : 0;
}

static int is_own(const char *path, const char *name)
{
    const char *p = in_app(path);
    return p && same(p, name);
}

/* is it the app's logs folder or in it? then what follows it, "" for the folder itself */
static const char *in_logs(const char *path)
{
    static const char logs[] = "/logs";

    path = in_app(path);
    if (!path)
        return 0;
    for (int i = 0; i < 5; i++)
        if (fold((uint8_t)path[i]) != (uint8_t)logs[i])
            return 0;
    return !path[5] ? path + 5 : path[5] == '/' ? path + 6 : 0;
}

typedef struct {
    char full[FULL_MOST + 1];           /* share_canonical's, in the stick's names as far as they are there */
    share_entry_t entry;                /* of it if exists, else of its folder */
    int exists;
} place_t;

/*
 * Where a path of the server's is on the stick. 0: there, or its folder is (exists says which). Names are matched as
 * share_h6.c does, by the long name only: a short alias of a file is not the file here
 */
static int locate(const char *path, place_t *out, const char **why)
{
    char wanted[FULL_MOST + 2], at[FULL_MOST + 1];      /* wanted: a '/' first */
    share_entry_t next;

    int r = look(why);
    if (r)
        return r;
    wanted[0] = '/';
    if (latin1(path, wanted + 1, sizeof wanted - ROOT_LENGTH - 2))
        return refuse(why, 553, "That name cannot be used");
    share_root(&out->entry);
    out->exists = 1;
    at[0] = '/';
    at[1] = 0;

    uint32_t n = 0;
    for (char *p = wanted; *p;) {
        if (*p == '/') {
            p++;
            continue;
        }
        uint32_t m = 0;
        while (p[m] && p[m] != '/')
            m++;
        char after = p[m];
        p[m] = 0;
        if (!out->exists || !out->entry.directory)
            return refuse(why, 550, "No such folder");
        /* with its '/': at the top, "baremetal" is the folder of that name and not the app's */
        int found = share_lookup(&out->entry, p - 1, &next);
        if (found < 0)
            return refuse(why, 450, "The stick could not be read");
        const char *name = found ? next.name : p;
        uint32_t k = length_of(name);
        if (n + 1 + k > FULL_MOST)
            return refuse(why, 553, "The path is too long");
        at[n++] = '/';
        copy(at + n, name, k + 1);
        n += k;
        if (found)
            copy(&out->entry, &next, sizeof next);
        else
            out->exists = 0;
        p[m] = after;
        p += m;
    }
    if (!share_canonical(at, out->full, sizeof out->full))
        return refuse(why, 553, "The path is too long");
    return 0;
}

static const char *last_part(const char *full)
{
    const char *name = full;

    for (const char *p = full; *p; p++)
        if (*p == '/')
            name = p + 1;
    return name;
}

/* does it start as a kernel image does, and is it long enough to be one? */
static int image_start(const uint8_t *head, uint64_t size)
{
    return size >= IMAGE_LEAST && head[56] == 'A' && head[57] == 'R' && head[58] == 'M' && head[59] == 'd';
}

/* may what is there be changed? */
static int unused(const char *full, const char **why)
{
    char named[2 * FULL_MOST + 4];

    if (share_protected(full))
        return refuse(why, 550, "The machine needs that: change it on a PC");
    if (h6_ftp_screen_busy())
        return refuse(why, 450, "The settings screen is busy with a file");
    if (h6_dosdir_busy(full))
        return refuse(why, 450, "The Amiga has it open");
    if (!share_short(full, named, sizeof named) || h6_ftp_in_use(named))
        return refuse(why, 550, "The machine is using it (a drive or disk image)");
    return 0;
}

/* may something be made there? */
static int free_place(const char *full, const char **why)
{
    return share_protected(full) ? refuse(why, 550, "The machine needs that: change it on a PC") : 0;
}

/* may anything be written now? */
static int may_write(const char *path, const char **why)
{
    if (in_logs(path))
        return refuse(why, 550, "The logs are read-only");
    if (up.open || h6_job_active())
        return refuse(why, 450, "A file is still being made");
    if (h6_ftp_screen_busy())
        return refuse(why, 450, "The settings screen is busy with a file");
    return 0;
}

/* the stick has been written: whatever anyone read of it is out of date */
static void changed(void)
{
    usb_h6_disk_flush();                /* many sticks do not know the command: nothing to do about that */
    h6_wrote();
    h6_store_changed();
    h6_dosdir_changed();
}

/* a reply for what write_h6.c said */
static int written(const char **why)
{
    int full = 0;

    for (const char *p = reason; p[0] && p[1] && p[2] && p[3]; p++)
        full |= p[0] == 'f' && p[1] == 'u' && p[2] == 'l' && p[3] == 'l';
    *why = reason;
    return full || (reason[0] == 'n' && reason[1] == 'o' && reason[2] == 't' && reason[4] == 'e') ? 452 : 451;
}

static int stored(int error, const char **why)
{
    if (!error)
        return 0;
    return error == H6_STORE_BUSY ? refuse(why, 450, "The stick is busy") :
           error == H6_STORE_EXISTS ? refuse(why, 550, "That name is taken") :
           error == H6_STORE_NOT_FOUND ? refuse(why, 550, "There is no such file") :
           error == H6_STORE_BAD_NAME ? refuse(why, 553, "That name cannot be used") :
           error == H6_STORE_NOT_EMPTY ? refuse(why, 550, "The folder is not empty") :
           error == H6_STORE_FULL ? refuse(why, 452, "No room on the stick") :
           refuse(why, 451, "The stick failed, or needs checking on a PC");
}

/*
 * write_h6.c never makes a folder longer and store_h6.c does: a file made and removed there, with a name as long,
 * leaves the room. Its name is not the wanted one, so that a power cut leaves nothing that could be taken for it
 */
static void make_room(const char *full)
{
    static char spare[FULL_MOST + 1];
    static const char start[] = "~ftp-room";
    uint32_t cut = (uint32_t)(last_part(full) - full), n = length_of(full + cut), i;

    if (n < 28)
        n = 28;
    if (cut + n > FULL_MOST)
        return;
    copy(spare, full, cut);
    for (i = 0; i < n; i++)
        spare[cut + i] = i < 9 ? start[i] : '~';
    spare[cut + n] = 0;
    if (!store->create(spare))
        store->remove(spare);
    store->flush();
    h6_dosdir_changed();
}

static int folder_is_full(void)
{
    static const char full[] = "the folder is full";

    for (uint32_t i = 0; i < sizeof full; i++)
        if (reason[i] != full[i])
            return 0;
    return 1;
}

/* ---- dates ---- */

static void date_of(const share_entry_t *e, ftp_info_t *out)
{
    static const uint8_t length[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    uint32_t days = e->days > 60000 ? 60000 : e->days, year = 1978, month = 0;

    for (;;) {
        uint32_t n = !(year % 4) && year != 2100 ? 366 : 365;
        if (days < n)
            break;
        days -= n;
        year++;
    }
    for (;;) {
        uint32_t n = length[month] + (month == 1 && !(year % 4) && year != 2100);
        if (days < n)
            break;
        days -= n;
        month++;
    }
    out->year = (uint16_t)year;
    out->month = (uint8_t)(month + 1);
    out->day = (uint8_t)(days + 1);
    out->hour = (uint8_t)(e->mins / 60 % 24);
    out->minute = (uint8_t)(e->mins % 60);
    out->second = (uint8_t)(e->ticks / 50 % 60);
}

static void info_of(const share_entry_t *e, ftp_info_t *out)
{
    out->size = e->directory ? 0 : e->size;
    out->directory = e->directory;
    out->readonly = e->readonly;
    date_of(e, out);
}

/* ---- the logs ---- */

static uint32_t counter_rate(void)
{
#ifdef __aarch64__
    uint64_t hz;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(hz));
    return (uint32_t)hz;
#else
    return 1000000;
#endif
}

static void put_text(uint32_t *at, const char *s)
{
    while (*s && *at < TIMING_MOST)
        text[(*at)++] = *s++;
}

static void put_number(uint32_t *at, uint32_t v)
{
    char d[12];
    int n = sizeof d - 1;

    d[n] = 0;
    do
        d[--n] = (char)('0' + v % 10);
    while (v /= 10);
    put_text(at, d + n);
}

static uint32_t timing(void)
{
    uint32_t at = 0, runs, average, worst;

    put_text(&at, "job runs average_us worst_us\r\n");
    for (int i = 0; i < H6_PERF_JOBS; i++) {
        const char *name = h6_perf_get(i, counter_rate(), &runs, &average, &worst);
        if (!name)
            continue;
        put_text(&at, name);
        put_text(&at, " ");
        put_number(&at, runs);
        put_text(&at, " ");
        put_number(&at, average);
        put_text(&at, " ");
        put_number(&at, worst);
        put_text(&at, "\r\n");
    }
    put_text(&at, "packet requests stick_reads stick_writes\r\n");
    uint32_t kind, requests, reads, writes;
    for (int i = 0; h6_perf_packets(i, &kind, &requests, &reads, &writes); i++) {
        put_number(&at, kind);
        put_text(&at, " ");
        put_number(&at, requests);
        put_text(&at, " ");
        put_number(&at, reads);
        put_text(&at, " ");
        put_number(&at, writes);
        put_text(&at, "\r\n");
    }
    return at;
}

/* a log into text[]: its length, or -1 if there is none of that name. Not while a log is being sent */
static int32_t snapshot(const char *name)
{
    uint32_t first;

    if (same(name, "serial.log"))
        return (int32_t)h6_log_read(0, text, sizeof text, &first);
    if (same(name, "timing.txt"))
        return (int32_t)timing();
    return -1;
}

static void log_info(uint64_t size, int directory, ftp_info_t *out)
{
    clear(out, sizeof *out);
    out->size = size;
    out->directory = (uint8_t)directory;
    out->readonly = 1;
    out->year = 1980;
    out->month = out->day = 1;
}

/* ---- what the server asks: reading ---- */

/*
 * Reading /speed.txt times the drive: SPEED_BYTES made here in memory are written to a new file, read back, compared
 * and the file deleted. The network and the Amiga wait meanwhile.
 */
#define SPEED           "/speed.txt"    /* in the app's folder */
#define SPEED_FILE      "baremetal/speed.tmp"
#define SPEED_BYTES     0x800000u
#define SPEED_TEXT      120             /* the answer's length, padded: a client may ask before the test has run */
static uint8_t block[0x10000];

static uint64_t milliseconds(void)
{
#ifdef __aarch64__
    uint64_t t, f;
    __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(t));
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    return t / (f / 1000);
#else
    return 0;
#endif
}

static uint8_t speed_byte(uint32_t at)
{
    return (uint8_t)(at * 7 + (at >> 9) + (at >> 16));
}

static uint32_t speed_rate(uint64_t ms)         /* in KB a second */
{
    return (uint32_t)((uint64_t)(SPEED_BYTES / 1024) * 1000 / (ms ? ms : 1));
}

static int speed_test(const char **why)
{
    share_entry_t e;
    uint32_t n = 0;

    if (up.open || h6_job_active())
        return refuse(why, 450, "A file is still being made");
    int r = look(why);
    if (r)
        return r;
    if (share_lookup(0, SPEED_FILE, &e) == 1)
        return refuse(why, 550, "speed.tmp is there already: delete it first");

    h6_store_hold(1);
    uint64_t began = milliseconds(), writing = 0;
    int bad = h6_stream_begin(&job, stick, SPEED_FILE, reason, sizeof reason);
    for (uint32_t at = 0; !bad && at < SPEED_BYTES; at += sizeof block) {
        uint64_t made = milliseconds();
        for (uint32_t i = 0; i < sizeof block; i++)
            block[i] = speed_byte(at + i);
        began += milliseconds() - made;                 /* making the data is not writing it */
        bad = h6_stream_write(&job, block, sizeof block, reason, sizeof reason);
    }
    if (!bad)
        bad = h6_stream_end(&job, reason, sizeof reason);
    if (!bad) {
        store->flush();
        writing = milliseconds() - began;
    }
    h6_store_hold(0);
    changed();
    if (bad)
        return written(why);

    uint64_t reading = 0;
    int wrong = look(why) || share_lookup(0, SPEED_FILE, &e) != 1 || e.size != SPEED_BYTES;
    for (uint32_t at = 0; !wrong && at < SPEED_BYTES; at += sizeof block) {
        uint64_t asked = milliseconds();
        wrong = share_read(&e, at, block, sizeof block) != (int32_t)sizeof block;
        reading += milliseconds() - asked;
        for (uint32_t i = 0; !wrong && i < sizeof block; i++)
            wrong = block[i] != speed_byte(at + i);
    }
    int stayed = h6_delete_file(stick, SPEED_FILE, reason, sizeof reason);
    changed();

    n = 0;
    put_text(&n, "8 MB written at ");
    put_number(&n, speed_rate(writing));
    put_text(&n, " KB/s, read at ");
    put_number(&n, speed_rate(reading));
    put_text(&n, wrong ? " KB/s, WHAT CAME BACK IS WRONG" : " KB/s, the data came back right");
    if (stayed)
        put_text(&n, ", speed.tmp stayed");
    while (n < SPEED_TEXT - 2)
        text[n++] = ' ';
    text[n++] = '\r';
    text[n++] = '\n';
    return 0;
}

static int fs_stat(const char *path, ftp_info_t *info, const char **why)
{
    if (is_own(path, SPEED)) {
        log_info(SPEED_TEXT, 0, info);
        return 0;
    }
    const char *log = in_logs(path);
    place_t p;

    if (log) {
        if (!*log) {
            log_info(0, 1, info);
            return 0;
        }
        int32_t n = down.open == 2 ? (int32_t)down.length : snapshot(log);
        if (n < 0)
            return refuse(why, 550, "There is no such file");
        log_info((uint32_t)n, 0, info);
        return 0;
    }
    int r = locate(path, &p, why);
    if (r)
        return r;
    if (!p.exists)
        return refuse(why, 550, "There is no such file");
    info_of(&p.entry, info);
    return 0;
}

static int fs_dir_open(const char *path, const char **why)
{
    const char *log = in_logs(path);
    place_t p;

    listing.virtual_at = 0;
    if (log) {
        if (*log)
            return refuse(why, 550, "Not a folder");
        listing.kind = 2;
        return 0;
    }
    int r = locate(path, &p, why);
    if (r)
        return r;
    if (!p.exists || !p.entry.directory || share_dir_open(&p.entry, &listing.at))
        return refuse(why, 550, "Not a folder that can be read");
    listing.kind = same(p.full, ROOT);
    return 0;
}

static int fs_dir_next(char *name, ftp_info_t *info)
{
    share_entry_t e;

    if (listing.kind == 2) {
        static const char *const logs[2] = { "serial.log", "timing.txt" };
        if (listing.virtual_at == 2)
            return 0;
        const char *s = logs[listing.virtual_at++];
        copy(name, s, length_of(s) + 1);
        int32_t n = down.open == 2 ? 0 : snapshot(s);
        log_info((uint32_t)n, 0, info);
        return 1;
    }
    if (listing.kind == 1 && !listing.virtual_at) {
        listing.virtual_at = 1;
        copy(name, "logs", 5);
        log_info(0, 1, info);
        return 1;
    }
    int r;
    do
        r = share_dir_next(&listing.at, &e);
    while (r == 1 && listing.kind == 1 && same(e.name, "logs"));
    if (r == 1) {
        utf8(e.name, name, FTP_NAME_MOST);
        info_of(&e, info);
    }
    return r;
}

static int fs_read_open(const char *path, uint64_t *size, const char **why)
{
    const char *log = in_logs(path);
    place_t p;

    down.open = 0;
    if (is_own(path, SPEED)) {
        int r = speed_test(why);
        if (r)
            return r;
        down.open = 2;
        down.length = SPEED_TEXT;
    } else if (log) {
        int32_t n = snapshot(log);
        if (n < 0)
            return refuse(why, 550, "There is no such file");
        down.open = 2;
        down.length = (uint32_t)n;
    } else {
        int r = locate(path, &p, why);
        if (r)
            return r;
        if (!p.exists || p.entry.directory)
            return refuse(why, 550, "There is no such file");
        down.open = 1;
        down.length = p.entry.size;
        copy(&down.entry, &p.entry, sizeof down.entry);
        copy(down.full, p.full, length_of(p.full) + 1);
    }
    down.at = 0;
    *size = down.length;
    return 0;
}

static int32_t fs_read(void *data, uint32_t count)
{
    if (!down.open)
        return -1;
    if (count > down.length - down.at)
        count = (uint32_t)(down.length - down.at);
    if (!count)
        return 0;
    if (down.open == 2)
        copy(data, text + down.at, count);
    else if (share_read(&down.entry, down.at, data, count) != (int32_t)count)
        return -1;
    down.at += count;
    return (int32_t)count;
}

/* the Amiga and the settings screen go on meanwhile: was it still the same file at the end? */
static int fs_read_close(const char **why)
{
    share_entry_t e;
    int was = down.open;

    down.open = 0;
    if (was != 1)
        return 0;
    if (look(why) || share_lookup(0, down.full, &e) != 1 || e.cluster != down.entry.cluster ||
        e.size != down.entry.size || e.days != down.entry.days || e.mins != down.entry.mins ||
        e.ticks != down.entry.ticks)
        return refuse(why, 451, "The file changed while it was read: get it again");
    return 0;
}

/* ---- what the server asks: writing ---- */

/* an upload to this name is received and thrown away: how fast the network is, without the stick */
#define SINK            "/discard.test" /* in the app's folder */
static int sink;

static void upload_over(void)
{
    up.open = 0;
    h6_store_hold(0);
    changed();
}

static void fs_write_abort(void)
{
    if (sink) {
        sink = 0;
        return;
    }
    if (!up.open)
        return;
    h6_job_cancel(&job);
    upload_over();
}

static int fs_write_open(const char *path, const char **why)
{
    place_t p;

    sink = is_own(path, SINK);
    if (sink)
        return 0;
    int r = may_write(path, why);
    if (!r)
        r = locate(path, &p, why);
    if (r)
        return r;
    if ((r = free_place(p.full, why)))
        return r;
    if (p.exists) {
        if (p.entry.directory)
            return refuse(why, 550, "That is a folder");
        if ((r = unused(p.full, why)))
            return r;
    } else if (h6_name_ok(last_part(p.full), reason, sizeof reason)) {
        return refuse(why, 553, reason);
    }
    if (h6_stream_begin(&job, stick, p.full, reason, sizeof reason)) {
        if (!folder_is_full())
            return written(why);
        make_room(p.full);
        if (h6_stream_begin(&job, stick, p.full, reason, sizeof reason))
            return written(why);
    }
    up.open = 1;
    up.size = 0;
    copy(up.full, p.full, length_of(p.full) + 1);
    h6_store_hold(1);
    return 0;
}

static int fs_write(const void *data, uint32_t count, const char **why)
{
    const uint8_t *d = data;

    if (sink)
        return 0;
    if (!up.open)
        return refuse(why, 451, "Nothing is being made");
    for (uint32_t i = 0; i < count && up.size + i < HEAD; i++)
        up.head[up.size + i] = d[i];
    if (h6_stream_write(&job, data, count, reason, sizeof reason)) {
        upload_over();
        return written(why);
    }
    up.size += count;
    h6_wrote();
    return 0;
}

static int fs_write_end(const char **why)
{
    share_entry_t e;

    if (sink) {
        sink = 0;
        return 0;
    }
    if (!up.open)
        return refuse(why, 451, "Nothing is being made");
    int r = 0;
    if (same(up.full, IMAGE) && !image_start(up.head, up.size))
        r = refuse(why, 550, "That is not an Emu68 image: the old one is kept");
    if (!r)
        r = look(why);
    /* the file there now may have been put to use since the upload began */
    if (!r && share_lookup(0, up.full, &e) == 1)
        r = unused(up.full, why);
    if (r) {
        fs_write_abort();
        return r;
    }
    r = h6_stream_end(&job, reason, sizeof reason) ? written(why) : 0;
    upload_over();
    return r;
}

/* something that is there, not the stick's top or the app's folder, and not in use */
static int target(const char *path, place_t *p, const char **why)
{
    int r = may_write(path, why);
    if (!r)
        r = locate(path, p, why);
    if (r)
        return r;
    if (!p->exists)
        return refuse(why, 550, "There is no such file");
    return unused(p->full, why);
}

static int fs_remove(const char *path, const char **why)
{
    place_t p;

    int r = target(path, &p, why);
    if (r)
        return r;
    if (p.entry.directory)
        return refuse(why, 550, "That is a folder");
    r = h6_delete_file(stick, p.full, reason, sizeof reason) ? written(why) : 0;
    changed();
    return r;
}

static int fs_make_dir(const char *path, const char **why)
{
    place_t p;

    int r = may_write(path, why);
    if (!r)
        r = locate(path, &p, why);
    if (r)
        return r;
    if (p.exists)
        return refuse(why, 550, "That name is taken");
    if ((r = free_place(p.full, why)))
        return r;
    if (h6_name_ok(last_part(p.full), reason, sizeof reason))
        return refuse(why, 553, reason);
    r = stored(store->make_dir(p.full), why);
    store->flush();
    changed();
    return r;
}

static int fs_remove_dir(const char *path, const char **why)
{
    place_t p;

    int r = target(path, &p, why);
    if (r)
        return r;
    if (!p.entry.directory)
        return refuse(why, 550, "Not a folder");
    if (p.entry.readonly)
        return refuse(why, 550, "It is read-only");
    r = stored(store->remove(p.full), why);
    store->flush();
    changed();
    return r;
}

static int fs_rename(const char *from, const char *to, const char **why)
{
    static place_t a, b;

    int r = target(from, &a, why);
    if (r)
        return r;
    if ((r = may_write(to, why)) || (r = locate(to, &b, why)) || (r = free_place(b.full, why)))
        return r;
    if (b.exists && !same(a.full, b.full))
        return refuse(why, 550, "That name is taken");
    /* a folder may go to another folder; a file's rename stays where it is */
    uint32_t cut = (uint32_t)(last_part(a.full) - a.full), to_cut = (uint32_t)(last_part(b.full) - b.full);
    int moved = cut != to_cut;
    for (uint32_t i = 0; !moved && i < cut; i++) {
        char x = a.full[i], y = b.full[i];
        moved = (x >= 'A' && x <= 'Z' ? x + 32 : x) != (y >= 'A' && y <= 'Z' ? y + 32 : y);
    }
    if (moved && !a.entry.directory)
        return refuse(why, 553, "A file's rename stays in its folder");
    if (moved) {
        uint32_t i = 0;
        for (; a.full[i]; i++) {
            char x = a.full[i], y = b.full[i];
            if ((x >= 'A' && x <= 'Z' ? x + 32 : x) != (y >= 'A' && y <= 'Z' ? y + 32 : y))
                break;
        }
        if (!a.full[i] && b.full[i] == '/')
            return refuse(why, 550, "A folder cannot go into itself");
    }
    /* the new name as it was asked for, whatever its case on the stick */
    char name[FULL_MOST + 1];
    if (latin1(last_part(to), name, sizeof name) || h6_name_ok(name, reason, sizeof reason))
        return refuse(why, 553, "That name cannot be used");
    if (a.entry.directory) {
        static char full[FULL_MOST + 1];
        uint32_t n = length_of(name);
        if (a.entry.readonly)
            return refuse(why, 550, "It is read-only");
        if (to_cut + n > FULL_MOST)
            return refuse(why, 553, "The path is too long");
        copy(full, b.full, to_cut);
        copy(full + to_cut, name, n + 1);
        r = stored(store->rename(a.full, full), why);
        store->flush();
    } else {
        /* a rename must not bring in what an upload would be refused */
        if (same(b.full, IMAGE) && !same(a.full, IMAGE)) {
            uint8_t head[HEAD];
            if (a.entry.size < IMAGE_LEAST || share_read(&a.entry, 0, head, HEAD) != HEAD ||
                !image_start(head, a.entry.size))
                return refuse(why, 550, "That is not an Emu68 image");
        }
        r = h6_rename_file(stick, a.full, name, reason, sizeof reason) ? written(why) : 0;
    }
    changed();
    return r;
}

static int fs_reboot_check(const char **why)
{
    if (up.open || h6_job_active())
        return refuse(why, 450, "A file is still being made");
    return 0;
}

static void fs_reboot(void)
{
    h6_ftp_reboot();
}

static const ftp_fs_t files = {
    .stat = fs_stat, .dir_open = fs_dir_open, .dir_next = fs_dir_next, .read_open = fs_read_open, .read = fs_read,
    .read_close = fs_read_close, .write_open = fs_write_open, .write = fs_write, .write_end = fs_write_end,
    .write_abort = fs_write_abort, .remove = fs_remove, .make_dir = fs_make_dir, .remove_dir = fs_remove_dir,
    .rename = fs_rename, .reboot_check = fs_reboot_check, .reboot = fs_reboot
};

/* ---- the sockets: kept, so that an Amiga reset leaves them ---- */

static int n_socket(void)
{
    int s = ns_socket(NS_STREAM);
    if (s >= 0)
        ns_keep(s);
    return s;
}

static int n_bind(int s, uint16_t port)
{
    return ns_bind(s, 0, port);
}

static int n_listen(int s, int backlog)
{
    return ns_listen(s, backlog);
}

static int n_accept(int s, uint32_t *ip)
{
    uint16_t port;
    int c = ns_accept(s, ip, &port);
    if (c >= 0)
        ns_keep(c);
    return c == -NS_EWOULDBLOCK || c == -NS_EMFILE ? FTP_AGAIN : c;
}

static int n_recv(int s, void *data, uint32_t length)
{
    int n = ns_recv(s, data, length, 0);
    return n == -NS_EWOULDBLOCK ? FTP_AGAIN : n;
}

static int n_send(int s, const void *data, uint32_t length)
{
    int n = ns_send(s, data, length);
    return n == -NS_EWOULDBLOCK || n == -NS_ENOBUFS ? FTP_AGAIN : n;
}

static void n_close(int s, int reset)
{
    if (reset)
        ns_setopt(s, NS_OPT_LINGER0, 1);
    ns_close(s);
}

static int n_local_ip(int s, uint32_t *ip)
{
    uint16_t port;
    return ns_getsockname(s, ip, &port) ? -1 : 0;
}

static const ftp_net_t sockets = {
    .socket = n_socket, .bind = n_bind, .listen = n_listen, .accept = n_accept, .recv = n_recv, .send = n_send,
    .close = n_close, .local_ip = n_local_ip
};

/* ---- api.txt ---- */

/* off, then on again if the text says so: also after the settings were changed on the screen */
int h6_ftp_start(write_raw_t raw, const char *t, uint32_t length)
{
    static h6_access_t access;

    if (on)
        ftp_stop(&ftp);
    on = 0;
    h6_access_parse(&access, t, length, 0);
    if (!access.ftp)
        return 0;
    stick = raw;
    store = h6_store(raw, usb_h6_disk_flush, 0);
    ftp_start(&ftp, &sockets, &files, &access.password, PORT, DATA_PORT);
    on = 1;
    return 1;
}

int h6_ftp_uploading(void)
{
    return on && up.open;
}

void h6_ftp_poll(uint32_t now_ms)
{
    if (!on || !net_present())
        return;
    ftp_poll(&ftp, now_ms);
    /* h6_menu_poll() lets go of the store each turn: held again until the upload is over */
    if (up.open)
        h6_store_hold(1);
}
