/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The calls of the network API, as a state machine with no socket in it: api_receive() collects the request, api_step()
 * does one small piece of work, api_pull() gives what is to be sent. The machine is reached only through api_machine_t,
 * so all of this is tested on a PC against a pretend one (apitest/).
 *
 *   GET  /                            the web page (no password)
 *   GET  /v1/info
 *   GET  /v1/settings                 what the screen's Machine tab has
 *   PUT  /v1/settings/NAME            timezone, hostname, ssid, passphrase, api, ftp, password; the body is the value
 *   PUT  /v1/machine:linux            exit to trapdoor (the name is from when it went to Linux)
 *   PUT  /v1/machine:menu             open or close the menu on the screen
 *   PUT  /v1/machine:reset, :reboot, :poweroff, :poweron
 *   GET  /v1/drives                   the floppy drives, and under "hardDrives" hd0 and hd1 with their checkpoints
 *   PUT  /v1/drives/dfN:mount?image=NAME, :remove[?discard=1]
 *   PUT  /v1/drives/hdN:checkpoint[?size=MB], :revert, :merge         only with the Amiga off
 *   PUT  /v1/drives/cd0:mount?image=PATH, :remove   PATH as /v1/cdroms has them. In /v1/drives it is "cdDrive", if there
 *   GET  /v1/floppies, /v1/roms, /v1/hardfiles, /v1/shared, /v1/cdroms
 *   PUT  /v1/floppies/NAME:new, :copy?to=NAME, :rename?to=NAME; DELETE /v1/floppies/NAME
 *   the same below /v1/hardfiles/, :new?size=MB (&ready=0: a partition table only, not formatted), :newfolder and :tovhd (an .hdf); GET /v1/hardfiles:job while a file is written
 *   GET  /v1/configs
 *   GET, PUT, DELETE /v1/configs/NAME
 *   PUT  /v1/configs/NAME:start, :default[?clear=1], :rename?to=NAME
 *   with developer=on:
 *   GET  /v1/debug/log?from=N, /v1/debug/status, /v1/machine:readmem?address=A&length=N
 *
 * Every JSON answer has "errors", empty on success. Names in a path are percent-encoded UTF-8.
 *
 * No C library: it builds into Emu68 and on a PC. Text is made a byte at a time, so the processor's byte order does
 * not matter.
 */

#include <stdint.h>

#include "api.h"
#include "page_h6.h"

enum { IDLE, READING, MOUNTING, SENDING, DROPPED };

#define JSON    "application/json"
/* the page may run its own script and style and talk to where it came from, and nothing else */
#define PAGE_EXTRA "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; " \
                   "img-src blob:; connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n"

/* ---- text ---- */

static uint32_t length_of(const char *s)
{
    uint32_t n = 0;

    while (s[n])
        n++;
    return n;
}

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

static uint8_t fold(uint8_t c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7))
        return c + 32;
    return c;
}

/* as FAT compares names */
static int same_name(const char *a, const char *b)
{
    while (*a && fold((uint8_t)*a) == fold((uint8_t)*b))
        a++, b++;
    return fold((uint8_t)*a) == fold((uint8_t)*b);
}

/* the rest of s after prefix, or 0 */
static const char *after(const char *s, const char *prefix)
{
    while (*prefix)
        if (*s++ != *prefix++)
            return 0;
    return s;
}

/* ---- JSON, into a->out ---- */

typedef struct {
    char *at;
    uint32_t room, used;
    int full;
} json_t;

static void raw_byte(json_t *j, char c)
{
    if (j->used < j->room)
        j->at[j->used++] = c;
    else
        j->full = 1;
}

static void raw(json_t *j, const char *s)
{
    while (*s)
        raw_byte(j, *s++);
}

static void number(json_t *j, uint32_t n)
{
    char digits[11];
    int i = sizeof digits - 1;

    digits[i] = 0;
    do
        digits[--i] = (char)('0' + n % 10);
    while (n /= 10);
    raw(j, digits + i);
}

/* one Latin-1 byte inside a string */
static void escaped(json_t *j, uint8_t c)
{
    static const char hex[] = "0123456789abcdef";

    if (c == '"' || c == '\\') {
        raw_byte(j, '\\');
        raw_byte(j, (char)c);
    } else if (c == '\n') {
        raw(j, "\\n");
    } else if (c < 32 || c == 127 || (c >= 0x80 && c < 0xa0)) {
        raw(j, "\\u00");
        raw_byte(j, hex[c >> 4]);
        raw_byte(j, hex[c & 15]);
    } else if (c < 0x80) {
        raw_byte(j, (char)c);
    } else {
        raw_byte(j, (char)(0xc0 | c >> 6));
        raw_byte(j, (char)(0x80 | (c & 0x3f)));
    }
}

/* a string from Latin-1 */
static void text_latin1(json_t *j, const char *s, uint32_t n)
{
    raw_byte(j, '"');
    for (uint32_t i = 0; i < n; i++)
        escaped(j, (uint8_t)s[i]);
    raw_byte(j, '"');
}

static void string(json_t *j, const char *s)
{
    text_latin1(j, s, length_of(s));
}

/* a string from a file that should be UTF-8; a byte that is not is taken as Latin-1 */
static void text_utf8(json_t *j, const char *s, uint32_t n)
{
    const uint8_t *p = (const uint8_t *)s;

    raw_byte(j, '"');
    for (uint32_t i = 0; i < n;) {
        uint32_t c = p[i], more = 0, least = 0, value = 0;

        if (c >= 0xc2 && c <= 0xdf)
            more = 1, least = 0x80, value = c & 0x1f;
        else if (c >= 0xe0 && c <= 0xef)
            more = 2, least = 0x800, value = c & 0x0f;
        else if (c >= 0xf0 && c <= 0xf4)
            more = 3, least = 0x10000, value = c & 0x07;
        uint32_t k = 0;
        while (k < more && i + 1 + k < n && (p[i + 1 + k] & 0xc0) == 0x80)
            value = value << 6 | (p[i + 1 + k++] & 0x3f);
        if (more && k == more && value >= least && value <= 0x10ffff && (value < 0xd800 || value > 0xdfff)) {
            for (k = 0; k <= more; k++)
                raw_byte(j, (char)p[i++]);
        } else {
            escaped(j, (uint8_t)c);
            i++;
        }
    }
    raw_byte(j, '"');
}

/* ---- answers ---- */

static json_t json(api_t *a)
{
    json_t j = { a->out, sizeof a->out, 0, 0 };

    return j;
}

static void answer(api_t *a, int status, const char *type, const char *extra, const void *data, uint32_t length,
                   uint32_t total)
{
    a->head_length = http_head(a->head, sizeof a->head, status, type, total, extra);
    a->head_sent = 0;
    a->data = data;
    a->data_length = length;
    a->data_sent = 0;
    a->state = SENDING;
}

/* {"errors":[...]} with status; message 0: no error */
static void reply(api_t *a, int status, const char *message)
{
    json_t j = json(a);

    raw(&j, "{\"errors\":[");
    if (message)
        string(&j, message);
    raw(&j, "]}");
    a->mem_left = 0;
    answer(a, status, JSON, 0, a->out, j.used, j.used);
}

/* close an object that was begun with "{" and some members, and send it */
static void send_json(api_t *a, json_t *j)
{
    raw(j, ",\"errors\":[]}");
    if (j->full)
        reply(a, 409, "the answer is too long");
    else
        answer(a, 200, JSON, 0, a->out, j->used, j->used);
}

/* a machine function's answer */
static void result(api_t *a, int r, const char *err)
{
    if (r >= 0)
        reply(a, 200, 0);
    else
        reply(a, r == API_BAD ? 400 : r == API_NOT_FOUND ? 404 : 409, err[0] ? err : "it could not be done");
}

/* ---- api.txt ---- */

int api_settings_parse(api_settings_t *s, const void *text, uint32_t size)
{
    h6_access_t a;

    h6_access_parse(&a, text, size, 0);
    s->password = a.password;
    s->port = a.port;
    s->developer = a.developer;
    s->memory_write = a.developer || a.memory_write;
    return a.api;
}

/* ---- names ---- */

/* UTF-8 into the Latin-1 name of a file in one of our folders: 0, or -1 for anything that is not one plain file name */
static int plain_text(const char *utf, char out[API_NAME_MAX + 1])
{
    uint32_t n = 0;

    for (const uint8_t *p = (const uint8_t *)utf; *p; p++) {
        uint32_t c = *p;
        if (c >= 0x80) {
            if ((c != 0xc2 && c != 0xc3) || (p[1] & 0xc0) != 0x80)
                return -1;
            c = (c & 3) << 6 | (p[1] & 0x3f);
            p++;
        }
        if (c < 32 || (c >= 127 && c < 0xa0) || c == '/' || c == '\\' || c == ':' || n >= API_NAME_MAX)
            return -1;
        if (c == '.' && n && out[n - 1] == '.')
            return -1;                  /* no ".." */
        out[n++] = (char)c;
    }
    out[n] = 0;
    return !n || out[0] == '.' ? -1 : 0;
}

/* a path as a configuration has it, each part a plain name: 0, or -1 */
static int path_text(const char *utf, char out[API_PATH_MAX + 1])
{
    char part[2 * API_NAME_MAX + 1], plain[API_NAME_MAX + 1];
    uint32_t used = 0;

    if (*utf == '/')
        out[used++] = *utf++;
    for (;;) {
        uint32_t n = 0;
        for (; *utf && *utf != '/'; utf++) {
            if (n == sizeof part - 1)
                return -1;
            part[n++] = *utf;
        }
        part[n] = 0;
        if (plain_text(part, plain))
            return -1;
        for (n = 0; plain[n]; n++) {
            if (used == API_PATH_MAX)
                return -1;
            out[used++] = plain[n];
        }
        if (!*utf)
            break;
        if (used == API_PATH_MAX)
            return -1;
        out[used++] = *utf++;
    }
    out[used] = 0;
    return 0;
}

/* the same, percent-encoded */
static int plain_name(const char *from, uint32_t length, char out[API_NAME_MAX + 1])
{
    char utf[2 * API_NAME_MAX + 1];

    return http_decode(from, length, utf, sizeof utf) < 0 ? -1 : plain_text(utf, out);
}

/* a floppy's or drive's file: a plain name, or one after "/Amiga/floppies/" or "/Amiga/harddrives/", which stays */
static int file_text(const char *utf, int hard, char out[API_FILE_MAX + 1])
{
    const char *folder = hard ? "/Amiga/harddrives/" : "/Amiga/floppies/", *rest = after(utf, folder);
    uint32_t n = 0;

    for (; rest && folder[n]; n++)
        out[n] = folder[n];
    return plain_text(rest ? rest : utf, out + n);
}

/* name=, a file name, from the query: 0, or -1 */
static int query_name(const char *query, const char *key, char out[API_NAME_MAX + 1])
{
    char decoded[2 * API_NAME_MAX + 1], again[6 * API_NAME_MAX + 1];
    static const char hex[] = "0123456789ABCDEF";
    uint32_t n = 0;

    if (http_query(query, key, decoded, sizeof decoded) < 0)
        return -1;
    /* encoded once more, so that plain_name() decodes exactly once */
    for (const uint8_t *p = (const uint8_t *)decoded; *p; p++) {
        again[n++] = '%';
        again[n++] = hex[*p >> 4];
        again[n++] = hex[*p & 15];
    }
    return plain_name(again, n, out);
}

static int query_is(const char *query, const char *key, const char *value)
{
    char v[8];

    return http_query(query, key, v, sizeof v) >= 0 && equal(v, value);
}

/* key=, decimal or 0x hex: 1, 0 if absent, -1 if not a 32 bit number */
static int query_number(const char *query, const char *key, uint32_t *out)
{
    char v[16];
    int r = http_query(query, key, v, sizeof v);
    const char *p = v;
    uint32_t base = 10, n = 0;

    if (r == -1)
        return 0;
    if (r <= 0)
        return -1;
    if (p[0] == '0' && (p[1] | 32) == 'x')
        base = 16, p += 2;
    if (!*p)
        return -1;
    for (; *p; p++) {
        uint32_t c = (uint8_t)*p, d;
        d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : 99;
        if (d >= base || n > (0xffffffffu - d) / base)
            return -1;
        n = n * base + d;
    }
    *out = n;
    return 1;
}

/* ---- the calls ---- */

static void call_info(api_t *a)
{
    api_info_t info;
    json_t j = json(a);

    info.version = "";
    info.config[0] = 0;
    info.stopped = 0;
    a->machine->info(a->ctx, &info);
    raw(&j, "{\"product\":\"BareMetal1200\",\"version\":");
    string(&j, info.version);
    raw(&j, ",\"config\":");
    string(&j, info.config);
    raw(&j, ",\"state\":");
    string(&j, info.stopped ? "stopped" : "running");
    raw(&j, ",\"capabilities\":[\"info\",\"reset\",\"reboot\",\"power\",\"drives\",\"floppies\",\"configs\",\"checkpoint\"");
    if (a->settings.developer)
        raw(&j, ",\"log\",\"status\",\"readmem\"");
    raw(&j, "]");
    /* a nearly full checkpoint is said here too: writes to that drive will soon fail */
    int said = 0;
    for (int unit = 0; unit < 2; unit++) {
        api_hd_t hd;

        hd.warning = 0;
        hd.percent = 0;
        if (!a->machine->hd_info(a->ctx, unit, &hd) || !hd.warning)
            continue;
        raw(&j, said++ ? ",\"hd" : ",\"warnings\":[\"hd");
        number(&j, (uint32_t)unit);
        raw(&j, ": the checkpoint is ");
        number(&j, hd.percent);
        raw(&j, "% full\"");
    }
    if (said)
        raw(&j, "]");
    send_json(a, &j);
}

static void call_drives(api_t *a)
{
    json_t j = json(a);
    int count = a->machine->drive_count(a->ctx);

    raw(&j, "{\"drives\":[");
    for (int d = 0; d < count && d < 4; d++) {
        api_drive_t drive;
        char name[4] = { 'd', 'f', (char)('0' + d), 0 };

        drive.image[0] = 0;
        drive.writable = drive.busy = 0;
        a->machine->drive_info(a->ctx, d, &drive);
        raw(&j, d ? ",{\"name\":" : "{\"name\":");
        string(&j, name);
        raw(&j, ",\"image\":");
        string(&j, drive.image);
        raw(&j, drive.writable ? ",\"writable\":true" : ",\"writable\":false");
        raw(&j, drive.busy ? ",\"busy\":true}" : ",\"busy\":false}");
    }
    raw(&j, "],\"hardDrives\":[");
    for (int unit = 0, listed = 0; unit < 2; unit++) {
        api_hd_t hd;
        char name[4] = { 'h', 'd', (char)('0' + unit), 0 };

        hd.image[0] = hd.error[0] = 0;
        hd.checkpoint = "none";
        hd.percent = hd.size_mb = hd.progress = 0;
        hd.warning = hd.busy = 0;
        if (!a->machine->hd_info(a->ctx, unit, &hd))
            continue;
        hd.image[API_PATH_MAX] = hd.error[API_ERR_MAX - 1] = 0;
        raw(&j, listed++ ? ",{\"name\":" : "{\"name\":");
        string(&j, name);
        raw(&j, ",\"image\":");
        string(&j, hd.image);
        raw(&j, ",\"checkpoint\":");
        string(&j, hd.checkpoint);
        raw(&j, ",\"percent\":");
        number(&j, hd.percent);
        raw(&j, ",\"sizeMB\":");
        number(&j, hd.size_mb);
        raw(&j, hd.warning ? ",\"warning\":true" : ",\"warning\":false");
        raw(&j, hd.busy ? ",\"busy\":true" : ",\"busy\":false");
        raw(&j, ",\"progress\":");
        number(&j, hd.progress);
        raw(&j, ",\"error\":");
        string(&j, hd.error);
        raw(&j, "}");
    }
    raw(&j, "]");
    char cd[API_PATH_MAX + 1] = "";
    if (a->machine->cd_info(a->ctx, cd)) {
        cd[API_PATH_MAX] = 0;
        raw(&j, ",\"cdDrive\":{\"image\":");
        string(&j, cd);
        raw(&j, "}");
    }
    send_json(a, &j);
}

/* a list of names under `key`; configurations get their marks */
static void call_list(api_t *a, int what, const char *key)
{
    char err[API_ERR_MAX], standard[API_NAME_MAX + 1];
    api_info_t info;
    json_t j = json(a);
    int count, more = 0, has_standard = 0;
    uint32_t at = 0;

    err[0] = 0;
    count = a->machine->list(a->ctx, what, a->names, sizeof a->names, err);
    if (count < 0) {
        result(a, count, err);
        return;
    }
    info.version = "";
    info.config[0] = 0;
    info.stopped = 0;
    standard[0] = 0;
    if (what == API_LIST_CONFIGS) {
        a->machine->info(a->ctx, &info);
        has_standard = a->machine->config_default(a->ctx, standard) == 1;
    }

    raw(&j, "{\"");
    raw(&j, key);
    raw(&j, "\":[");
    for (int i = 0; i < count && at < sizeof a->names; i++) {
        const char *name = a->names + at;
        uint32_t n = 0;

        while (at + n < sizeof a->names && name[n])
            n++;
        if (at + n >= sizeof a->names)
            break;
        at += n + 1;
        if (j.room - j.used < 6 * n + 200) {    /* keep room for the end */
            more = 1;
            break;
        }
        if (i)
            raw(&j, ",");
        if (what == API_LIST_CONFIGS) {
            raw(&j, "{\"name\":");
            string(&j, name);
            raw(&j, has_standard && same_name(name, standard) ? ",\"default\":true" : ",\"default\":false");
            raw(&j, !info.stopped && same_name(name, info.config) ? ",\"running\":true}" : ",\"running\":false}");
        } else {
            string(&j, name);
        }
    }
    raw(&j, more ? "],\"more\":true" : "]");
    send_json(a, &j);
}

/* 1, and the answer made, when the settings screen or an upload is in the way */
static int screen_busy(api_t *a)
{
    if (!a->machine->busy(a->ctx))
        return 0;
    reply(a, 409, "the settings screen or an FTP upload is in use");
    return 1;
}

static void call_mount(api_t *a, int drive)
{
    char name[API_FILE_MAX + 1], utf[2 * API_FILE_MAX + 1], path[API_PATH_MAX + 1], err[API_ERR_MAX];
    const char *folder = "floppies/";
    api_drive_t now;
    uint32_t n = 0, size = 0;
    int r;

    if (http_query(a->http.query, "image", utf, sizeof utf) < 0 || file_text(utf, 0, name)) {
        reply(a, 400, "image= must be the name of a file in floppies/, or /Amiga/floppies/ and a name");
        return;
    }
    while (name[0] != '/' && *folder)
        path[n++] = *folder++;
    for (const char *p = name; *p; p++)
        path[n++] = *p;
    path[n] = 0;

    for (int d = 0, count = a->machine->drive_count(a->ctx); d < count && d < 4; d++) {
        now.image[0] = 0;
        a->machine->drive_info(a->ctx, d, &now);
        if (!same_name(now.image, path))
            continue;
        /* one file in two drives, or read while it is being saved, would not be what is on the stick */
        if (d == drive)
            reply(a, 200, 0);
        else
            reply(a, 409, "that disk is in another drive");
        return;
    }
    if (screen_busy(a))
        return;
    err[0] = 0;
    r = a->machine->drive_ready(a->ctx, drive, err);
    if (r >= 0)
        r = a->machine->image_open(a->ctx, name, &size, err);
    if (r < 0) {
        result(a, r, err);
        return;
    }
    if (size != 901120 && size != 1802240) {
        reply(a, 400, "not an .adf disk image (880 KB or 1760 KB)");
        return;
    }
    if (size > a->image_room) {
        reply(a, 409, "there is no room for an image that big");
        return;
    }
    now.image[0] = 0;
    a->machine->drive_info(a->ctx, drive, &now);
    for (n = 0; n < API_PATH_MAX && now.image[n]; n++)
        a->before[n] = now.image[n];
    a->before[n] = 0;
    a->drive = drive;
    a->size = size;
    a->offset = 0;
    a->state = MOUNTING;
}

/* one piece of the image; after the last, a step of its own puts the disk in */
static void mount_step(api_t *a)
{
    char err[API_ERR_MAX];
    api_drive_t now;
    int r;

    if (a->offset < a->size) {
        uint32_t n = a->size - a->offset < API_PIECE ? a->size - a->offset : API_PIECE;
        if (a->machine->image_read(a->ctx, a->offset, a->image + a->offset, n))
            reply(a, 409, "the image cannot be read from the stick");
        else
            a->offset += n;
        return;
    }
    if (screen_busy(a))
        return;
    now.image[0] = 0;
    if (a->drive < a->machine->drive_count(a->ctx))
        a->machine->drive_info(a->ctx, a->drive, &now);
    else
        now.image[0] = 1, now.image[1] = 0;
    now.image[API_PATH_MAX] = 0;
    if (!equal(now.image, a->before)) {
        reply(a, 409, "the drive was changed meanwhile");
        return;
    }
    err[0] = 0;
    r = a->machine->drive_ready(a->ctx, a->drive, err);     /* what the Amiga wrote while we read */
    if (r >= 0)
        r = a->machine->drive_insert(a->ctx, a->drive, a->image, a->size, err);
    result(a, r, err);
}

static void call_remove(api_t *a, int drive)
{
    char err[API_ERR_MAX];
    int discard = query_is(a->http.query, "discard", "1"), r = API_OK;

    if (screen_busy(a))
        return;
    err[0] = 0;
    if (!discard)
        r = a->machine->drive_ready(a->ctx, drive, err);
    if (r >= 0)
        r = a->machine->drive_eject(a->ctx, drive, discard, err);
    result(a, r, err);
}

static void call_hd(api_t *a, const char *rest)
{
    char err[API_ERR_MAX];
    int action = -1;
    uint32_t mb = 0;

    if (rest[2] >= '0' && rest[2] <= '1' && rest[3] == ':' && a->http.method == HTTP_PUT)
        action = equal(rest + 4, "checkpoint") ? API_CP_TAKE : equal(rest + 4, "revert") ? API_CP_REVERT
               : equal(rest + 4, "merge") ? API_CP_MERGE : -1;
    if (action < 0) {
        reply(a, 404, "no such call");
        return;
    }
    int size = action == API_CP_TAKE ? query_number(a->http.query, "size", &mb) : 0;
    if (size < 0 || (size && (mb < 4 || mb > 4095))) {
        reply(a, 400, "size= must be 4 to 4095, in MB");
        return;
    }
    if (screen_busy(a))
        return;
    err[0] = 0;
    result(a, a->machine->checkpoint(a->ctx, rest[2] - '0', action, mb, err), err);
}

static void call_cd(api_t *a, const char *verb)
{
    char utf[2 * API_PATH_MAX + 1], path[API_PATH_MAX + 1], err[API_ERR_MAX];

    path[0] = 0;
    if (!equal(verb, "mount") && !equal(verb, "remove")) {
        reply(a, 404, "no such call");
        return;
    }
    if (!a->machine->cd_info(a->ctx, path)) {
        reply(a, 404, "there is no CD drive: it comes with cd= in the configuration, at the next start");
        return;
    }
    path[0] = 0;
    if (equal(verb, "mount") && (http_query(a->http.query, "image", utf, sizeof utf) < 0 || path_text(utf, path))) {
        reply(a, 400, "image= must be a CD image as /v1/cdroms names it");
        return;
    }
    if (screen_busy(a))
        return;
    err[0] = 0;
    result(a, a->machine->cd_change(a->ctx, path, err), err);
}

static void call_drive(api_t *a, const char *rest)
{
    if (rest[0] == 'c' && rest[1] == 'd' && rest[2] == '0' && rest[3] == ':' && a->http.method == HTTP_PUT) {
        call_cd(a, rest + 4);
        return;
    }
    if (rest[0] == 'h' && rest[1] == 'd') {
        call_hd(a, rest);
        return;
    }
    if (rest[0] != 'd' || rest[1] != 'f' || rest[2] < '0' || rest[2] > '3' || rest[3] != ':' || a->http.method != HTTP_PUT) {
        reply(a, 404, "no such call");
        return;
    }
    int drive = rest[2] - '0';
    const char *verb = rest + 4;
    if (!equal(verb, "mount") && !equal(verb, "remove")) {
        reply(a, 404, "no such call");
        return;
    }
    if (drive >= a->machine->drive_count(a->ctx)) {
        reply(a, 404, "no such drive");
        return;
    }
    if (equal(verb, "mount"))
        call_mount(a, drive);
    else
        call_remove(a, drive);
}

/* /v1/configs/NAME and NAME:verb */
static void call_config(api_t *a, const char *rest)
{
    char name[API_NAME_MAX + 1], to[API_NAME_MAX + 1], err[API_ERR_MAX];
    uint32_t n = 0;
    const char *verb = 0;
    int method = a->http.method, r;

    while (rest[n] && rest[n] != ':')
        n++;
    if (rest[n] == ':')
        verb = rest + n + 1;
    if (plain_name(rest, n, name)) {
        reply(a, 400, "that is not the name of a configuration");
        return;
    }
    err[0] = 0;

    if (!verb && method == HTTP_GET) {
        r = a->machine->config_read(a->ctx, name, a->text, API_TEXT_MAX, err);
        if (r < 0) {
            result(a, r, err);
            return;
        }
        json_t j = json(a);
        raw(&j, "{\"name\":");
        string(&j, name);
        raw(&j, ",\"text\":");
        text_utf8(&j, a->text, r > API_TEXT_MAX ? API_TEXT_MAX : (uint32_t)r);
        send_json(a, &j);
        return;
    }

    if (!verb && method == HTTP_PUT) {
        if (!a->http.body_length) {
            reply(a, 400, "the body must be the text of the .cfg file");
            return;
        }
        for (uint32_t i = 0; i < a->http.body_length; i++)
            if (!a->http.body[i]) {
                reply(a, 400, "this is not a plain text file");
                return;
            }
        if (!screen_busy(a))
            result(a, a->machine->config_write(a->ctx, name, a->http.body, a->http.body_length, err), err);
        return;
    }
    if (!verb && method == HTTP_DELETE) {
        if (!screen_busy(a))
            result(a, a->machine->config_delete(a->ctx, name, err), err);
        return;
    }
    if (verb && method == HTTP_PUT && equal(verb, "start")) {
        if (!screen_busy(a))
            result(a, a->machine->config_start(a->ctx, name, err), err);
        return;
    }
    if (verb && method == HTTP_PUT && equal(verb, "default")) {
        if (screen_busy(a))
            return;
        if (query_is(a->http.query, "clear", "1")) {
            /* only if it is this one */
            to[0] = 0;
            if (a->machine->config_default(a->ctx, to) == 1 && same_name(to, name))
                result(a, a->machine->config_set_default(a->ctx, 0, err), err);
            else
                reply(a, 200, 0);
        } else {
            result(a, a->machine->config_set_default(a->ctx, name, err), err);
        }
        return;
    }
    if (verb && method == HTTP_PUT && equal(verb, "rename")) {
        if (query_name(a->http.query, "to", to))
            reply(a, 400, "to= must be a name");
        else if (!screen_busy(a))
            result(a, a->machine->config_rename(a->ctx, name, to, err), err);
        return;
    }
    reply(a, 404, "no such call");
}

/* GET /v1/hardfiles:job: how far the file being written is */
static void call_job(api_t *a)
{
    char message[API_ERR_MAX];
    int percent = 0;
    json_t j = json(a);

    message[0] = 0;
    int busy = a->machine->file_job(a->ctx, &percent, message);
    raw(&j, busy ? "{\"busy\":true,\"percent\":" : "{\"busy\":false,\"percent\":");
    number(&j, (uint32_t)percent);
    raw(&j, ",\"message\":");
    string(&j, message);
    send_json(a, &j);
}

/* /v1/floppies/NAME and NAME:verb, and the same below /v1/hardfiles/ */
static void call_disk(api_t *a, int hard, const char *rest)
{
    uint32_t mb = 500;
    char name[API_FILE_MAX + 1], utf[2 * API_FILE_MAX + 1], to[API_NAME_MAX + 1], err[API_ERR_MAX];
    uint32_t n = 0;
    const char *verb = 0, *what = 0;
    int method = a->http.method;

    while (rest[n] && rest[n] != ':')
        n++;
    if (rest[n] == ':')
        verb = rest + n + 1;
    if (http_decode(rest, n, utf, sizeof utf) < 0 || file_text(utf, hard, name)) {
        reply(a, 400, "that is not the name of a file");
        return;
    }
    err[0] = to[0] = 0;
    if (!verb && method == HTTP_DELETE)
        what = "delete";
    else if (hard && verb && method == HTTP_PUT && equal(verb, "tovhd"))
        what = "tovhd";
    else if (hard && verb && method == HTTP_PUT && equal(verb, "newfolder"))
        what = "mkdir";
    else if (verb && method == HTTP_PUT && equal(verb, "new")) {
        what = "new";
        if (query_number(a->http.query, "size", &mb) < 0) {
            reply(a, 400, "size= must be a number of MB");
            return;
        }
        uint32_t ready = 1;
        if (query_number(a->http.query, "ready", &ready) < 0 || ready > 1) {
            reply(a, 400, "ready= must be 0 or 1");
            return;
        }
        if (hard && !ready)
            what = "newtable";
    }
    else if (verb && method == HTTP_PUT && (equal(verb, "copy") || equal(verb, "rename"))) {
        what = verb[0] == 'c' ? "copy" : "rename";
        if (query_name(a->http.query, "to", to)) {
            reply(a, 400, "to= must be a name");
            return;
        }
    }
    if (!what)
        reply(a, 404, "no such call");
    else if (!screen_busy(a))
        result(a, a->machine->disk_file(a->ctx, hard, what, name, to, mb, err), err);
}

static void call_machine(api_t *a, const char *verb)
{
    char err[API_ERR_MAX];
    int power = equal(verb, "poweron") ? 1 : equal(verb, "poweroff") ? 0 : -1;

    if (a->http.method == HTTP_PUT && equal(verb, "writemem")) {
        reply(a, 501, "not in this version");
        return;
    }
    if (a->http.method == HTTP_PUT && (equal(verb, "linux") || equal(verb, "menu"))) {
        if (!screen_busy(a)) {
            err[0] = 0;
            result(a, verb[0] == 'l' ? a->machine->linux_restart(a->ctx, err) : a->machine->menu(a->ctx, err), err);
        }
        return;
    }
    if (a->http.method != HTTP_PUT || (power < 0 && !equal(verb, "reset") && !equal(verb, "reboot"))) {
        reply(a, 404, "no such call");
        return;
    }
    if (screen_busy(a))
        return;
    if (equal(verb, "reboot")) {
        a->reboot = 1;                  /* api_step() does it when the answer is away */
        a->reboot_timed = 0;
        reply(a, 200, 0);
        return;
    }
    err[0] = 0;
    result(a, power < 0 ? a->machine->reset(a->ctx, err) : a->machine->power(a->ctx, power, err), err);
}

static void call_settings(api_t *a)
{
    api_settings_info_t s;
    json_t j = json(a);

    s.zone = 0;
    s.host[0] = s.ssid[0] = 0;
    s.passphrase_set = s.api = s.ftp = s.password_set = s.key_set = 0;
    a->machine->settings_get(a->ctx, &s);
    raw(&j, "{\"timezone\":");
    if (s.zone < 0)
        raw(&j, "-");
    number(&j, (uint32_t)(s.zone < 0 ? -s.zone : s.zone));
    raw(&j, ",\"hostname\":");
    string(&j, s.host);
    raw(&j, ",\"ssid\":");
    string(&j, s.ssid);
    raw(&j, s.passphrase_set ? ",\"passphraseSet\":true" : ",\"passphraseSet\":false");
    raw(&j, s.api ? ",\"api\":true" : ",\"api\":false");
    raw(&j, s.ftp ? ",\"ftp\":true" : ",\"ftp\":false");
    raw(&j, s.password_set ? ",\"passwordSet\":true" : ",\"passwordSet\":false");
    raw(&j, s.key_set ? ",\"keySet\":true" : ",\"keySet\":false");
    send_json(a, &j);
}

/* PUT /v1/settings/NAME, the value in the body: a password is not to be in an address */
static void call_setting(api_t *a, const char *name)
{
    char value[65], err[API_ERR_MAX];
    uint32_t n = a->http.body_length;

    if (a->http.method != HTTP_PUT) {
        reply(a, 404, "no such call");
        return;
    }
    if (n >= sizeof value) {
        reply(a, 400, "that is too long");
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        value[i] = (char)a->http.body[i];
        if (value[i] < 32 || value[i] > 126) {
            reply(a, 400, "only plain characters can be set from here");
            return;
        }
    }
    value[n] = 0;
    err[0] = 0;
    if (!screen_busy(a))
        result(a, a->machine->settings_set(a->ctx, name, value, err), err);
}

static void call_log(api_t *a)
{
    uint32_t from = 0, first, n;
    json_t j = json(a);

    if (query_number(a->http.query, "from", &from) < 0) {
        reply(a, 400, "from= must be a number");
        return;
    }
    first = from;
    n = a->machine->log_read(a->ctx, from, a->names, API_LOG_PIECE, &first);
    if (n > API_LOG_PIECE)
        n = API_LOG_PIECE;
    raw(&j, "{\"from\":");
    number(&j, first);
    raw(&j, ",\"next\":");
    number(&j, first + n);
    raw(&j, ",\"text\":");
    text_latin1(&j, a->names, n);
    send_json(a, &j);
}

static void call_status(api_t *a)
{
    json_t j = json(a);

    a->names[0] = 0;
    a->machine->status(a->ctx, a->names, API_LOG_PIECE);
    a->names[API_LOG_PIECE - 1] = 0;
    raw(&j, "{\"text\":");
    string(&j, a->names);
    send_json(a, &j);
}

/* the next piece of readmem into a->out: 0, or -1 */
static int mem_piece(api_t *a)
{
    uint32_t n = a->mem_left < API_MEM_PIECE ? a->mem_left : API_MEM_PIECE;

    if (a->machine->mem_read(a->ctx, a->mem_next, a->out, n))
        return -1;
    a->mem_next += n;
    a->mem_left -= n;
    a->data = (const uint8_t *)a->out;
    a->data_length = n;
    a->data_sent = 0;
    return 0;
}

#define ROW_BYTES   (API_SCREEN_W * 3u)
#define BMP_HEAD    54u

_Static_assert(ROW_BYTES <= API_OUT_ROOM, "a line of the picture does not fit");

/* the next line of the screenshot */
static int screen_piece(api_t *a)
{
    if (a->machine->screen_row(a->ctx, a->mem_next, (uint8_t *)a->out))
        return -1;
    a->mem_next++;
    a->mem_left -= ROW_BYTES;
    a->data = (const uint8_t *)a->out;
    a->data_length = ROW_BYTES;
    a->data_sent = 0;
    return 0;
}

static void little(uint8_t *to, uint32_t value, int bytes)
{
    for (int i = 0; i < bytes; i++)
        to[i] = (uint8_t)(value >> 8 * i);
}

/* GET /v1/screen: what is on the TV, as a BMP: a header, then the lines from the top, a piece at a time */
static void call_screen(api_t *a)
{
    uint8_t *h = (uint8_t *)a->out;
    uint32_t pixels = ROW_BYTES * API_SCREEN_H;

    if (a->machine->screen_row(a->ctx, 0, h)) {
        reply(a, 409, "there is no picture");
        return;
    }
    for (uint32_t i = 0; i < BMP_HEAD; i++)
        h[i] = 0;
    h[0] = 'B', h[1] = 'M';
    little(h + 2, BMP_HEAD + pixels, 4);
    little(h + 10, BMP_HEAD, 4);
    little(h + 14, 40, 4);
    little(h + 18, API_SCREEN_W, 4);
    little(h + 22, 0u - API_SCREEN_H, 4);       /* negative: the top line comes first */
    little(h + 26, 1, 2);
    little(h + 28, 24, 2);
    little(h + 34, pixels, 4);
    little(h + 38, 2835, 4);                    /* 72 dots an inch */
    little(h + 42, 2835, 4);
    a->screen = 1;
    a->mem_next = 0;
    a->mem_left = pixels;
    answer(a, 200, "image/bmp", 0, h, BMP_HEAD, BMP_HEAD + pixels);
}

static void call_readmem(api_t *a)
{
    uint32_t address = 0, length = 0;

    if (query_number(a->http.query, "address", &address) != 1 || query_number(a->http.query, "length", &length) != 1 ||
        !length || length > API_MEM_MAX || address > 0xffffffffu - (length - 1) ||
        !a->machine->mem_check(a->ctx, address, length)) {
        reply(a, 400, "address= and length= (1 to 65536) must lie in chip or fast memory");
        return;
    }
    a->mem_next = address;
    a->mem_left = length;
    if (mem_piece(a)) {
        reply(a, 409, "the memory cannot be read");
        return;
    }
    answer(a, 200, "application/octet-stream", 0, a->out, a->data_length, length);
}

static void dispatch(api_t *a, uint32_t now_ms)
{
    const char *path = a->http.path, *rest;
    int get = a->http.method == HTTP_GET, known;

    if (http_locked(&a->gate, now_ms)) {
        reply(a, 403, "too many wrong passwords: wait a minute");
        return;
    }
    if (get && (equal(path, "/") || equal(path, "/index.html"))) {
        answer(a, 200, "text/html; charset=utf-8", PAGE_EXTRA, api_page, sizeof api_page, sizeof api_page);
        return;
    }
    if (!a->settings.password.rounds && !a->settings.password.key_rounds) {
        reply(a, 401, "no password set: set one on the settings screen's Machine tab");
        return;
    }
    known = http_password(&a->gate, a->http.password, &a->settings.password, now_ms);
    if (known != 1) {
        reply(a, 403, "wrong or missing password");
        return;
    }

    if (get && equal(path, "/v1/info"))
        call_info(a);
    else if (get && equal(path, "/v1/drives"))
        call_drives(a);
    else if (get && equal(path, "/v1/floppies"))
        call_list(a, API_LIST_FLOPPIES, "floppies");
    else if (get && equal(path, "/v1/roms"))
        call_list(a, API_LIST_ROMS, "roms");
    else if (get && equal(path, "/v1/hardfiles"))
        call_list(a, API_LIST_HARDFILES, "hardfiles");
    else if (get && equal(path, "/v1/shared"))
        call_list(a, API_LIST_SHARED, "shared");
    else if (get && equal(path, "/v1/cdroms"))
        call_list(a, API_LIST_CDROMS, "cdroms");
    else if (get && equal(path, "/v1/configs"))
        call_list(a, API_LIST_CONFIGS, "configs");
    else if (get && equal(path, "/v1/screen"))
        call_screen(a);
    else if (get && equal(path, "/v1/settings"))
        call_settings(a);
    else if ((rest = after(path, "/v1/settings/")) != 0)
        call_setting(a, rest);
    else if ((rest = after(path, "/v1/floppies/")) != 0)
        call_disk(a, 0, rest);
    else if ((rest = after(path, "/v1/hardfiles/")) != 0)
        call_disk(a, 1, rest);
    else if (get && equal(path, "/v1/hardfiles:job"))
        call_job(a);
    else if ((rest = after(path, "/v1/configs/")) != 0)
        call_config(a, rest);
    else if ((rest = after(path, "/v1/drives/")) != 0)
        call_drive(a, rest);
    else if (get && a->settings.developer && equal(path, "/v1/machine:readmem"))
        call_readmem(a);
    else if (get && a->settings.developer && equal(path, "/v1/debug/log"))
        call_log(a);
    else if (get && a->settings.developer && equal(path, "/v1/debug/status"))
        call_status(a);
    else if ((rest = after(path, "/v1/machine:")) != 0)
        call_machine(a, rest);
    else
        reply(a, 404, "no such call");
}

/* ---- the connection ---- */

static void clear(api_t *a)
{
    a->state = IDLE;
    a->head_length = a->head_sent = 0;
    a->data = 0;
    a->data_length = a->data_sent = 0;
    a->mem_next = a->mem_left = 0;
    a->screen = 0;
    a->received = 0;
}

void api_init(api_t *a, const api_machine_t *machine, void *ctx, const api_settings_t *settings, uint8_t *image,
              uint32_t image_room)
{
    a->machine = machine;
    a->ctx = ctx;
    a->settings.password = settings->password;
    a->settings.port = settings->port;
    a->settings.developer = settings->developer;
    a->settings.memory_write = settings->memory_write;
    a->image = image;
    a->image_room = image_room;
    a->gate.since = 0;
    a->gate.wrong = a->gate.locked = 0;
    a->reboot_at = 0;
    a->reboot = a->reboot_timed = 0;
    clear(a);
}

void api_open(api_t *a, uint32_t now_ms)
{
    clear(a);
    http_start(&a->http);
    a->started = a->progress = now_ms;
    a->state = READING;
}

void api_receive(api_t *a, const void *data, uint32_t length)
{
    if (a->state != READING || !length)
        return;
    a->received = 1;
    http_feed(&a->http, data, length);
}

static int all_sent(const api_t *a)
{
    return a->head_sent == a->head_length && a->data_sent == a->data_length && !a->mem_left;
}

void api_step(api_t *a, uint32_t now_ms)
{
    if (a->reboot && !(a->state == SENDING && !all_sent(a))) {
        if (!a->reboot_timed) {
            a->reboot_timed = 1;
            a->reboot_at = now_ms;
        } else if (now_ms - a->reboot_at >= API_REBOOT_MS) {
            a->reboot = 0;
            a->machine->reboot(a->ctx);
            return;
        }
    }
    http_locked(&a->gate, now_ms);      /* lets the lock run out, however long nobody calls */
    switch (a->state) {
    case READING:
        a->progress = now_ms;
        if (a->http.state == HTTP_DONE)
            dispatch(a, now_ms);
        else if (a->http.state == HTTP_BAD)
            reply(a, 400, "the request could not be read");
        else if (a->http.state == HTTP_UNSUPPORTED)
            reply(a, 501, "not in this version");
        else if (now_ms - a->started >= API_REQUEST_MS) {
            if (a->received)
                reply(a, 400, "the request was not sent in time");
            else
                a->state = DROPPED;
        }
        break;
    case MOUNTING:
        a->progress = now_ms;
        mount_step(a);
        break;
    case SENDING:
        if (a->head_sent == a->head_length && a->data_sent == a->data_length && a->mem_left) {
            if (a->screen ? screen_piece(a) : mem_piece(a))
                a->state = DROPPED;     /* short of its Content-Length: the client sees that */
        } else if (now_ms - a->progress >= API_STALL_MS) {
            a->state = DROPPED;
        }
        break;
    default:
        break;
    }
}

uint32_t api_pull(const api_t *a, const uint8_t **data)
{
    *data = 0;
    if (a->state != SENDING)
        return 0;
    if (a->head_sent < a->head_length) {
        *data = (const uint8_t *)a->head + a->head_sent;
        return a->head_length - a->head_sent;
    }
    if (a->data_sent < a->data_length) {
        *data = a->data + a->data_sent;
        return a->data_length - a->data_sent;
    }
    return 0;
}

void api_sent(api_t *a, uint32_t length, uint32_t now_ms)
{
    const uint8_t *p;
    uint32_t n = api_pull(a, &p);

    if (length > n)
        length = n;
    if (!length)
        return;
    a->progress = now_ms;
    if (a->head_sent < a->head_length)
        a->head_sent += length;
    else
        a->data_sent += length;
}

int api_done(const api_t *a)
{
    return a->state == DROPPED || (a->state == SENDING && all_sent(a));
}

void api_close(api_t *a)
{
    clear(a);
}
