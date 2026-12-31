/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * h6/api/http.c and api.c on a PC, against a pretend machine: see run.sh.   usage: apitest [fuzz rounds]
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "api.h"

static int checks, failures;

#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("%s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

/* ---- the pretend machine ---- */

typedef struct {
    char name[128], text[API_TEXT_MAX + 1];
} fake_config_t;

typedef struct {
    int busy, stopped, resets, reboots, readies, reads, inserts, ejects, discards, starts, powers, writes, renames;
    int ready_fails, read_fails, insert_fails, mem_fails;
    int drives;
    char image[4][256];
    fake_config_t config[8];
    int configs;
    char standard[128];
    char opened[128];
    uint32_t opened_size, inserted_size;
    int inserted_right;
    uint32_t max_read;
    int list_many;                      /* so many long names instead */
    int cp_calls, cp_unit, cp_action;
    uint32_t cp_mb;
} fake_t;

static fake_t fake;

static uint8_t pattern(uint32_t at) { return (uint8_t)(at * 7 + (at >> 8) + (at >> 16)); }

static void fake_reset(void)
{
    memset(&fake, 0, sizeof fake);
    fake.drives = 2;
    strcpy(fake.image[0], "floppies/Workbench3.1.adf");
    fake.configs = 2;
    strcpy(fake.config[0].name, "A1200-Fast");
    strcpy(fake.config[0].text, "kickstart=roms/kick31.rom\ndf0=floppies/Workbench3.1.adf\n");
    strcpy(fake.config[1].name, "Caf\xe9 \"one\"");        /* Latin-1 */
    strcpy(fake.config[1].text, "# \xc3\xa9 and a bad byte \xff, a tab\t\nkickstart=\n");
    strcpy(fake.standard, "a1200-fast");
}

static int find(const char *name)
{
    for (int i = 0; i < fake.configs; i++)
        if (!strcmp(fake.config[i].name, name))
            return i;
    return -1;
}

static int no_config(char *err) { strcpy(err, "there is no such configuration"); return API_NOT_FOUND; }

static void f_info(void *ctx, api_info_t *out)
{
    CHECK(ctx == &fake);
    out->version = "0.1.0";
    strcpy(out->config, "A1200-Fast");
    out->stopped = fake.stopped;
}
static int f_busy(void *ctx) { (void)ctx; return fake.busy; }
static int f_reset(void *ctx, char *err) { (void)ctx; (void)err; fake.resets++; return API_OK; }
static void f_reboot(void *ctx) { (void)ctx; fake.reboots++; }
static int f_power(void *ctx, int on, char *err) { (void)ctx; (void)err; fake.powers++; fake.stopped = !on; return API_OK; }
static int f_drive_count(void *ctx) { (void)ctx; return fake.drives; }
static void f_drive_info(void *ctx, int d, api_drive_t *out)
{
    (void)ctx;
    CHECK(d >= 0 && d < 4);
    strcpy(out->image, fake.image[d]);
    out->writable = fake.image[d][0] != 0;
}
static int f_drive_ready(void *ctx, int d, char *err)
{
    (void)ctx;
    CHECK(d >= 0 && d < fake.drives);
    fake.readies++;
    if (fake.ready_fails) {
        strcpy(err, "the disk could not be saved");
        return API_CONFLICT;
    }
    return API_OK;
}
static int f_image_open(void *ctx, const char *name, uint32_t *size, char *err)
{
    (void)ctx;
    CHECK(name[0] && !strchr(name, '/') && !strchr(name, '\\') && !strstr(name, "..") && strlen(name) <= API_NAME_MAX);
    snprintf(fake.opened, sizeof fake.opened, "%s", name);
    if (!strcmp(name, "Game.adf") || !strcmp(name, "Workbench3.1.adf") || !strcmp(name, "Caf\xe9 2.adf"))
        *size = 901120;
    else if (!strcmp(name, "Big.adf"))
        *size = 1802240;
    else if (!strcmp(name, "Odd.adf"))
        *size = 1000;
    else {
        strcpy(err, "there is no such file");
        return API_NOT_FOUND;
    }
    fake.opened_size = *size;
    return API_OK;
}
static int f_image_read(void *ctx, uint32_t offset, void *to, uint32_t n)
{
    (void)ctx;
    fake.reads++;
    if (n > fake.max_read)
        fake.max_read = n;
    CHECK(offset + n <= fake.opened_size);
    if (fake.read_fails)
        return -1;
    for (uint32_t i = 0; i < n; i++)
        ((uint8_t *)to)[i] = pattern(offset + i);
    return 0;
}
static int f_drive_insert(void *ctx, int d, const void *data, uint32_t size, char *err)
{
    (void)ctx;
    if (fake.insert_fails) {
        strcpy(err, "no");
        return API_CONFLICT;
    }
    fake.inserts++;
    fake.inserted_size = size;
    fake.inserted_right = 1;
    for (uint32_t i = 0; i < size; i++)
        if (((const uint8_t *)data)[i] != pattern(i))
            fake.inserted_right = 0;
    snprintf(fake.image[d], sizeof fake.image[d], "floppies/%s", fake.opened);
    return API_OK;
}
static int cd_drive;
static char cd_image[API_PATH_MAX + 1];
static int f_cd_info(void *ctx, char *image)
{
    (void)ctx;
    strcpy(image, cd_image);
    return cd_drive;
}
static int f_cd_change(void *ctx, const char *path, char *err)
{
    (void)ctx;
    CHECK(strlen(path) <= API_PATH_MAX && !strstr(path, "..") && !strchr(path, '\\'));
    if (strstr(path, "bad")) {
        strcpy(err, "not a CD image");
        return API_BAD;
    }
    strcpy(cd_image, path);
    return API_OK;
}
static int f_drive_eject(void *ctx, int d, int discard, char *err)
{
    (void)ctx; (void)err;
    fake.ejects++;
    fake.discards += discard;
    fake.image[d][0] = 0;
    return API_OK;
}
static int f_list(void *ctx, int what, char *to, uint32_t room, char *err)
{
    static const char *const other[] = { "", "Game.adf\0Caf\xe9 2.adf\0", "roms/kick31.rom\0", "harddrives/system.vhd\0",
                                         "shared\0shared/games\0", "/Amiga/cdroms/One.iso\0" };
    static const int counts[] = { 0, 2, 1, 1, 2, 1 };
    uint32_t used = 0;
    int n = 0;

    (void)ctx; (void)err;
    CHECK(what >= API_LIST_CONFIGS && what <= API_LIST_CDROMS);
    if (fake.list_many) {
        for (; n < fake.list_many && used + 101 <= room; n++) {
            memset(to + used, 1, 100);          /* the worst to escape */
            used += 100;
            to[used++] = 0;
        }
        return n;
    }
    if (what == API_LIST_CONFIGS) {
        for (; n < fake.configs; n++) {
            strcpy(to + used, fake.config[n].name);
            used += strlen(fake.config[n].name) + 1;
        }
        return n;
    }
    const char *p = other[what];
    for (n = 0; n < counts[what]; n++, p += strlen(p) + 1) {
        strcpy(to + used, p);
        used += strlen(p) + 1;
    }
    return n;
}
static int f_config_default(void *ctx, char *name) { (void)ctx; strcpy(name, fake.standard); return fake.standard[0] != 0; }
static int f_config_read(void *ctx, const char *name, char *text, uint32_t room, char *err)
{
    (void)ctx;
    int i = find(name);
    if (i < 0)
        return no_config(err);
    CHECK(strlen(fake.config[i].text) <= room);
    memcpy(text, fake.config[i].text, strlen(fake.config[i].text));
    return (int)strlen(fake.config[i].text);
}
static int f_config_write(void *ctx, const char *name, const char *text, uint32_t length, char *err)
{
    (void)ctx;
    CHECK(strlen(text) == length && length <= API_TEXT_MAX);
    if (!strncmp(text, "nonsense", 8)) {
        strcpy(err, "line 1: expected key=value");
        return API_BAD;
    }
    int i = find(name);
    if (i < 0) {
        if (fake.configs == 8) {
            strcpy(err, "too many");
            return API_CONFLICT;
        }
        i = fake.configs++;
        snprintf(fake.config[i].name, sizeof fake.config[i].name, "%s", name);
    }
    strcpy(fake.config[i].text, text);
    fake.writes++;
    return API_OK;
}
static int f_config_delete(void *ctx, const char *name, char *err)
{
    (void)ctx;
    int i = find(name);
    if (i < 0)
        return no_config(err);
    memmove(fake.config + i, fake.config + i + 1, (size_t)(--fake.configs - i) * sizeof *fake.config);
    return API_OK;
}
static int f_config_rename(void *ctx, const char *name, const char *to, char *err)
{
    (void)ctx;
    int i = find(name);
    if (i < 0)
        return no_config(err);
    if (find(to) >= 0) {
        strcpy(err, "there is one with that name already");
        return API_CONFLICT;
    }
    snprintf(fake.config[i].name, sizeof fake.config[i].name, "%s", to);
    fake.renames++;
    return API_OK;
}
static int f_config_start(void *ctx, const char *name, char *err)
{
    (void)ctx;
    if (find(name) < 0)
        return no_config(err);
    fake.starts++;
    return API_OK;
}
static int f_config_set_default(void *ctx, const char *name, char *err)
{
    (void)ctx; (void)err;
    snprintf(fake.standard, sizeof fake.standard, "%s", name ? name : "");
    return API_OK;
}
#define LOG_FIRST 100u                  /* what is older has been overwritten */
static const char fake_log[] = "[H6] started\r\n\x01 quote \" \xe9\n";
static uint32_t f_log_read(void *ctx, uint32_t from, char *to, uint32_t room, uint32_t *first)
{
    (void)ctx;
    uint32_t end = LOG_FIRST + sizeof fake_log - 1;
    if (from < LOG_FIRST)
        from = LOG_FIRST;
    if (from > end)
        from = end;
    *first = from;
    uint32_t n = end - from < room ? end - from : room;
    memcpy(to, fake_log + (from - LOG_FIRST), n);
    return n;
}
static void f_status(void *ctx, char *to, uint32_t room) { (void)ctx; snprintf(to, room, "up 5 s\nspeed 100%%\n"); }
static int f_mem_check(void *ctx, uint32_t address, uint32_t length)
{
    (void)ctx;
    CHECK(length >= 1 && length <= API_MEM_MAX);
    return address < 0x200000 && length <= 0x200000 - address;
}
static int f_mem_read(void *ctx, uint32_t address, void *to, uint32_t length)
{
    (void)ctx;
    if (fake.mem_fails && !--fake.mem_fails)
        return -1;
    CHECK(f_mem_check(&fake, address, length));
    for (uint32_t i = 0; i < length; i++)
        ((uint8_t *)to)[i] = pattern(address + i);
    return 0;
}

static int f_hd_info(void *ctx, int unit, api_hd_t *out)
{
    (void)ctx;
    CHECK(unit == 0 || unit == 1);
    if (unit)
        return 0;
    strcpy(out->image, "harddrives/Caf\xe9.vhd");
    out->checkpoint = "active";
    out->percent = 85;
    out->size_mb = 256;
    out->warning = 1;
    return 1;
}
static int f_checkpoint(void *ctx, int unit, int action, uint32_t mb, char *err)
{
    (void)ctx;
    fake.cp_calls++;
    fake.cp_unit = unit;
    fake.cp_action = action;
    fake.cp_mb = mb;
    if (!fake.stopped) {
        strcpy(err, "the Amiga is running: power it off first");
        return API_CONFLICT;
    }
    return API_OK;
}

static char set_name[32], set_value[80];
static int linux_asked;
static void f_settings_get(void *ctx, api_settings_info_t *out)
{
    (void)ctx;
    out->zone = -300;
    strcpy(out->host, "a1200");
    strcpy(out->ssid, "home");
    out->passphrase_set = out->password_set = out->api = 1;
}
static int f_settings_set(void *ctx, const char *name, const char *value, char *err)
{
    (void)ctx; (void)err;
    snprintf(set_name, sizeof set_name, "%s", name);
    snprintf(set_value, sizeof set_value, "%s", value);
    return API_OK;
}
static int f_linux(void *ctx, char *err) { (void)ctx; (void)err; linux_asked++; return API_OK; }

static int menus;
static int f_menu(void *ctx, char *err) { (void)ctx; (void)err; menus++; return API_OK; }

static char disk_call[256];
static int f_disk_file(void *ctx, int hard, const char *what, const char *name, const char *to, uint32_t mb, char *err)
{
    (void)ctx; (void)err;
    snprintf(disk_call, sizeof disk_call, "%s%s|%s|%s|%u", hard ? "hd " : "", what, name, to, (unsigned)mb);
    return API_OK;
}
static int f_file_job(void *ctx, int *percent, char *message)
{
    (void)ctx;
    *percent = 40;
    message[0] = 0;
    return 1;
}

static int no_picture;
static int f_screen_row(void *ctx, uint32_t y, uint8_t *to)
{
    (void)ctx;
    if (no_picture || y >= API_SCREEN_H)
        return -1;
    for (uint32_t x = 0; x < API_SCREEN_W; x++, to += 3)
        to[0] = (uint8_t)x, to[1] = (uint8_t)y, to[2] = (uint8_t)(y >> 8);
    return 0;
}

static const api_machine_t machine = {
    .screen_row = f_screen_row,
    .hd_info = f_hd_info, .checkpoint = f_checkpoint,
    .settings_get = f_settings_get, .settings_set = f_settings_set, .linux_restart = f_linux, .menu = f_menu, .disk_file = f_disk_file, .file_job = f_file_job,
    .info = f_info, .busy = f_busy, .reset = f_reset, .reboot = f_reboot, .power = f_power,
    .drive_count = f_drive_count, .drive_info = f_drive_info, .drive_ready = f_drive_ready, .image_open = f_image_open,
    .image_read = f_image_read, .drive_insert = f_drive_insert, .drive_eject = f_drive_eject, .list = f_list,
    .cd_info = f_cd_info, .cd_change = f_cd_change,
    .config_default = f_config_default, .config_read = f_config_read, .config_write = f_config_write,
    .config_delete = f_config_delete, .config_rename = f_config_rename, .config_start = f_config_start,
    .config_set_default = f_config_set_default, .log_read = f_log_read, .status = f_status, .mem_check = f_mem_check,
    .mem_read = f_mem_read
};

/* ---- is it JSON, and UTF-8? ---- */

static const char *space(const char *p) { while (*p == ' ' || *p == '\n') p++; return p; }

static const char *json_string(const char *p)
{
    if (*p++ != '"')
        return 0;
    while (*p != '"') {
        uint8_t c = (uint8_t)*p;
        if (c < 32)
            return 0;
        if (c == '\\') {
            p++;
            if (*p == 'u') {
                for (int i = 0; i < 4; i++)
                    if (!*++p || !strchr("0123456789abcdefABCDEF", *p))
                        return 0;
            } else if (!*p || !strchr("\"\\/bfnrt", *p))
                return 0;
            p++;
        } else if (c < 0x80) {
            p++;
        } else {
            int more = c >= 0xc2 && c <= 0xdf ? 1 : c >= 0xe0 && c <= 0xef ? 2 : c >= 0xf0 && c <= 0xf4 ? 3 : 0;
            if (!more)
                return 0;
            for (p++; more; more--, p++)
                if (((uint8_t)*p & 0xc0) != 0x80)
                    return 0;
        }
    }
    return p + 1;
}

static const char *json_value(const char *p, int depth)
{
    p = space(p);
    if (depth > 8)
        return 0;
    if (*p == '"')
        return json_string(p);
    if (*p == '{' || *p == '[') {
        char close = *p == '{' ? '}' : ']';
        p = space(p + 1);
        if (*p == close)
            return p + 1;
        for (;;) {
            if (close == '}') {
                p = json_string(space(p));
                if (!p || *(p = space(p)) != ':')
                    return 0;
                p++;
            }
            p = json_value(p, depth + 1);
            if (!p)
                return 0;
            p = space(p);
            if (*p == close)
                return p + 1;
            if (*p++ != ',')
                return 0;
        }
    }
    if (!strncmp(p, "true", 4))
        return p + 4;
    if (!strncmp(p, "false", 5))
        return p + 5;
    if (*p == '-' && p[1] >= '0' && p[1] <= '9')
        p++;
    if (*p >= '0' && *p <= '9') {
        while (*p >= '0' && *p <= '9')
            p++;
        return p;
    }
    return 0;
}

/* ---- a client ---- */

static api_t *api;
static uint8_t *image;
static uint32_t now;

static struct {
    char all[300000];
    uint32_t length;
    int status, steps;
    char *body;
    uint32_t body_length;
} got;

static void start(const char *text)
{
    api_settings_t s;
    char on[256];
    snprintf(on, sizeof on, "api=on\n%s", text);
    CHECK(api_settings_parse(&s, on, (uint32_t)strlen(on)) == 1);
    memset(api, 0xa5, sizeof *api);
    api_init(api, &machine, &fake, &s, image, API_IMAGE_MAX);
    now = 1000;
}

static uint32_t random_to(uint32_t n) { return (uint32_t)rand() % n; }

/* take some of what there is, up to `most` bytes */
static void take(uint32_t most)
{
    const uint8_t *p;
    uint32_t n = api_pull(api, &p);
    if (n > most)
        n = most;
    if (!n)
        return;
    CHECK(got.length + n < sizeof got.all);
    memcpy(got.all + got.length, p, n);
    got.length += n;
    api_sent(api, n, now);
}

/* what came: a whole answer with the length it says, and if it is JSON, good JSON */
static void look(void)
{
    got.all[got.length] = 0;
    got.status = 0;
    got.body = "";
    got.body_length = 0;
    if (!got.length)
        return;
    CHECK(sscanf(got.all, "HTTP/1.1 %d ", &got.status) == 1);
    char *end = strstr(got.all, "\r\n\r\n"), *cl = strstr(got.all, "Content-Length: ");
    CHECK(end && cl && cl < end);
    if (!end || !cl)
        return;
    got.body = end + 4;
    got.body_length = got.length - (uint32_t)(got.body - got.all);
    CHECK((uint32_t)atoi(cl + 16) == got.body_length);
    char *type = strstr(got.all, "application/json");
    if (type && type < end) {
        const char *after = json_value(got.body, 0);
        CHECK(after == got.body + got.body_length);
        CHECK(strstr(got.body, "\"errors\":["));
    }
}

/* the whole exchange. piece: bytes per api_receive, 0 for random */
static void exchange_bytes(const void *request, uint32_t length, uint32_t piece)
{
    uint32_t at = 0;

    got.length = 0;
    got.steps = 0;
    api_open(api, now);
    while (!api_done(api)) {
        if (at < length) {
            uint32_t n = piece ? piece : 1 + random_to(700);
            if (n > length - at)
                n = length - at;
            api_receive(api, (const char *)request + at, n);
            at += n;
        }
        int reads = fake.reads;
        api_step(api, now);
        CHECK(fake.reads - reads <= 1);         /* one piece a step */
        take(piece ? 100000 : 1 + random_to(5000));
        now += 1;
        if (++got.steps > 100000) {
            CHECK(!"it does not end");
            break;
        }
        if (at >= length && got.steps > 100 && api->http.state == HTTP_MORE)
            now += 1000;
    }
    api_close(api);
    look();
}

#define PASS "secret password"

static void send_with(const char *method, const char *path, const char *password, const char *body)
{
    static char r[8000];
    int n = snprintf(r, sizeof r, "%s %s HTTP/1.1\r\nHost: a1200\r\n", method, path);
    if (password)
        n += snprintf(r + n, sizeof r - n, "X-Password: %s\r\n", password);
    if (body)
        n += snprintf(r + n, sizeof r - n, "Content-Length: %u\r\n", (unsigned)strlen(body));
    n += snprintf(r + n, sizeof r - n, "\r\n%s", body ? body : "");
    exchange_bytes(r, (uint32_t)n, 0);
}

static int call(const char *method, const char *path)
{
    send_with(method, path, PASS, 0);
    return got.status;
}

#define HAS(s) (strstr(got.body, s) != 0)

/* ---- the tests ---- */

static void test_settings(void)
{
    api_settings_t s;
    const char *t;
#define PARSE(x) (t = x, api_settings_parse(&s, t, (uint32_t)strlen(t)))
    CHECK(PARSE("api=on\npassword=12345678\n") == 1 && s.port == 80 && !s.developer && !s.memory_write);
    CHECK(PARSE("\xef\xbb\xbf# c\r\napi=on\n password = at least eight \r\nport=8080\r\nmemory-write=on") == 1);
    CHECK(h6_password_right(&s.password, "at least eight") && s.port == 8080 && s.memory_write && !s.developer);
    CHECK(PARSE("api=on\ndeveloper=on\npassword=abcdefgh") == 1 && s.developer && s.memory_write);
    CHECK(PARSE("password=1234567\n") == 0 && !s.password.rounds);
    CHECK(PARSE("api=on\n") == 1 && !s.password.rounds);
    CHECK(PARSE("password=12345678\n") == 0 && s.password.rounds);      /* only when it is said */
    CHECK(PARSE("api=off\npassword=12345678\n") == 0);
    /* a deploy key works with or without a password, and is kept when the file is written again */
    {
        static const char keyed[] = "api=on\nkey-hash=sha256$1$000102030405060708090a0b0c0d0e0f$867ae3a2952d99b544e7afdeb718ee5a3ff9cfd07f0325dd8af29eab5d762d5c\n";
        h6_access_t k, again;
        char out[H6_ACCESS_FILE];
        h6_access_parse(&k, keyed, sizeof keyed - 1, 0);
        CHECK(k.password.key_rounds == 1 && !k.password.rounds);
        CHECK(h6_password_right(&k.password, "0123456789abcdef0123456789abcdef0123456789abcdef") && !h6_password_right(&k.password, "wrong one"));
        CHECK(!h6_password_set(&k.password, "open sesame 1", 0));
        h6_access_parse(&again, out, h6_access_write(&k, out), 0);
        CHECK(h6_password_right(&again.password, "0123456789abcdef0123456789abcdef0123456789abcdef") && h6_password_right(&again.password, "open sesame 1"));
    }
    CHECK(PARSE("") == 0);
    CHECK(PARSE("#password=abcdefghij") == 0);
    CHECK(PARSE("api=on\npassword=abcdefgh\nport=0\n") == 1 && s.port == 80);
    CHECK(PARSE("api=on\npassword=abcdefgh\nport=65536\n") == 1 && s.port == 80);
    CHECK(PARSE("api=on\npassword=abcdefgh\nport=99999999999999\n") == 1 && s.port == 80);
    CHECK(PARSE("api=on\npassword=0123456789012345678901234567890123456789012345678901234567890123") == 1);
    CHECK(PARSE("password=01234567890123456789012345678901234567890123456789012345678901234") == 0);
}

static int try_password(http_gate_t *g, const char *given, const char *wanted, uint32_t now_ms)
{
    static h6_password_t p;

    if (h6_password_set(&p, wanted, 0))
        p.rounds = 0;
    return http_password(g, given, &p, now_ms);
}

static void test_http(void)
{
    static http_t h;
    const char *r = "PUT /v1/a%20b?x=1&image=c%2e HTTP/1.1\r\nx-password:  pw \r\nCONTENT-LENGTH: 3\r\n\r\nabcEXTRA";
    http_start(&h);
    for (const char *p = r; *p; p++)
        http_feed(&h, p, 1);
    CHECK(h.state == HTTP_DONE && h.method == HTTP_PUT && !strcmp(h.path, "/v1/a%20b"));
    CHECK(!strcmp(h.query, "x=1&image=c%2e") && !strcmp(h.password, "pw") && h.body_length == 3 && !strcmp(h.body, "abc"));
    char out[16];
    CHECK(http_query(h.query, "image", out, sizeof out) == 2 && !strcmp(out, "c."));
    CHECK(http_query(h.query, "imag", out, sizeof out) == -1);
    CHECK(http_decode("a%00", 4, out, sizeof out) == -1);
    CHECK(http_decode("a%4", 3, out, sizeof out) == -1);
    CHECK(http_decode("a%zz", 4, out, sizeof out) == -1);
    CHECK(http_decode("abcd", 4, out, 4) == -1);
    CHECK(http_decode("abc", 3, out, 4) == 3);

    static const struct { const char *request; int state; } bad[] = {
        { "\r\n\r\n", HTTP_BAD }, { "GET\r\n\r\n", HTTP_BAD }, { "GET / \r\n\r\n", HTTP_BAD },
        { "GET x HTTP/1.1\r\n\r\n", HTTP_BAD }, { "GET / HTTP/2\r\n\r\n", HTTP_BAD },
        { "GET / HTTP/1.1\r\nNoColon\r\n\r\n", HTTP_BAD }, { "GET / HTTP/1.1\r\nA : b\r\n\r\n", HTTP_BAD },
        { "GET / HTTP/1.1\r\n folded\r\n\r\n", HTTP_BAD },
        { "GET / HTTP/1.1\r\nContent-Length: 4097\r\n\r\n", HTTP_BAD },
        { "GET / HTTP/1.1\r\nContent-Length: 99999999999999999999\r\n\r\n", HTTP_BAD },
        { "GET / HTTP/1.1\r\nContent-Length: -1\r\n\r\n", HTTP_BAD },
        { "GET / HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\n", HTTP_BAD },
        { "GET / HTTP/1.1\r\nX-Password: a\r\nX-Password: b\r\n\r\n", HTTP_BAD },
        { "GET / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n", HTTP_UNSUPPORTED },
        { "GET / HTTP/1.1\r\nA: \x01\r\n\r\n", HTTP_BAD }, { "GET / HTTP/1.1\r\nA: b\rc\r\n\r\n", HTTP_BAD },
        { "GET /\x80 HTTP/1.1\r\n\r\n", HTTP_BAD }, { "GET / HTTP/1.0\n\n", HTTP_DONE },
    };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
        http_start(&h);
        CHECK(http_feed(&h, bad[i].request, (uint32_t)strlen(bad[i].request)) == bad[i].state);
    }

    /* the head limit is exact */
    static char big[HTTP_HEAD_MAX + 10];
    for (int total = HTTP_HEAD_MAX; total <= HTTP_HEAD_MAX + 1; total++) {
        int n = sprintf(big, "GET / HTTP/1.1\r\nA: ");
        while (n < total - 4)
            big[n++] = 'x';
        memcpy(big + n, "\r\n\r\n", 4);
        http_start(&h);
        CHECK(http_feed(&h, big, (uint32_t)total) == (total <= HTTP_HEAD_MAX ? HTTP_DONE : HTTP_BAD));
    }

    http_gate_t g = { 0, 0, 0 };
    CHECK(try_password(&g, "abcdefgh", "abcdefgh", 0) == 1);
    CHECK(try_password(&g, "abcdefg", "abcdefgh", 0) == 0);
    CHECK(try_password(&g, "abcdefghi", "abcdefgh", 0) == 0);
    CHECK(try_password(&g, "", "abcdefgh", 0) == 0);
    for (int i = 0; i < 20; i++)
        CHECK(try_password(&g, 0, "abcdefgh", 0) == 0);        /* none is no guess */
    static char longer[200];
    memset(longer, 'a', 199);
    char full[HTTP_PASSWORD_MAX + 1];
    memset(full, 'a', HTTP_PASSWORD_MAX);
    full[HTTP_PASSWORD_MAX] = 0;
    CHECK(try_password(&g, longer, full, 0) == 0);
    CHECK(try_password(&g, full, full, 0) == 1);              /* and the count starts again */
    for (int i = 0; i < 5; i++)
        CHECK(try_password(&g, "no", "abcdefgh", 0xffffff00u) == 0);
    CHECK(try_password(&g, "abcdefgh", "abcdefgh", 0xffffff01u) == -1);
    CHECK(try_password(&g, "abcdefgh", "abcdefgh", 59000) == -1);      /* the clock has wrapped */
    CHECK(try_password(&g, "abcdefgh", "abcdefgh", 0xffffff00u + HTTP_LOCK_MS) == 1);

    char small[10];
    CHECK(http_head(small, sizeof small, 200, "a", 1, 0) == 0);
}

static void test_calls(void)
{
    fake_reset();
    start("password=" PASS);

    CHECK(call("GET", "/v1/info") == 200);
    CHECK(HAS("\"product\":\"BareMetal1200\"") && HAS("\"state\":\"running\"") && HAS("\"config\":\"A1200-Fast\""));
    CHECK(!HAS("readmem"));

    /* the page needs no password */
    send_with("GET", "/", 0, 0);
    CHECK(got.status == 200 && HAS("<!DOCTYPE html>") && HAS("</html>") && strstr(got.all, "Content-Security-Policy"));

    send_with("GET", "/v1/info", 0, 0);
    CHECK(got.status == 403 && !HAS("A1200"));
    send_with("PUT", "/v1/machine:reset", "wrong password", 0);
    CHECK(got.status == 403 && fake.resets == 0);

    CHECK(call("PUT", "/v1/machine:reset") == 200 && fake.resets == 1);
    CHECK(call("GET", "/v1/machine:reset") == 404);
    CHECK(call("GET", "/v1/settings") == 200 && HAS("\"timezone\":-300,\"hostname\":\"a1200\",\"ssid\":\"home\""));
    CHECK(HAS("\"passphraseSet\":true") && HAS("\"ftp\":false") && !HAS("password\":\""));
    send_with("PUT", "/v1/settings/passphrase", PASS, "open sesame");
    CHECK(got.status == 200 && !strcmp(set_name, "passphrase") && !strcmp(set_value, "open sesame"));
    send_with("PUT", "/v1/settings/hostname", PASS, "");
    CHECK(got.status == 200 && !set_value[0]);
    send_with("PUT", "/v1/settings/ssid", PASS, "two\nlines");
    CHECK(got.status == 400);
    send_with("PUT", "/v1/settings/ssid", PASS, "0123456789012345678901234567890123456789012345678901234567890123456789");
    CHECK(got.status == 400);
    send_with("PUT", "/v1/settings/ftp", "wrong password", "on");
    CHECK(got.status == 403 && strcmp(set_name, "ftp"));
    CHECK(call("PUT", "/v1/machine:linux") == 200 && linux_asked == 1);
    CHECK(call("PUT", "/v1/machine:menu") == 200 && menus == 1 && linux_asked == 1);
    CHECK(call("PUT", "/v1/floppies/My%20Disk:new") == 200 && !strcmp(disk_call, "new|My Disk||500"));
    CHECK(call("PUT", "/v1/floppies/a.adf:copy?to=b") == 200 && !strcmp(disk_call, "copy|a.adf|b|500"));
    CHECK(call("PUT", "/v1/floppies/a.adf:rename?to=c") == 200 && !strcmp(disk_call, "rename|a.adf|c|500"));
    CHECK(call("DELETE", "/v1/floppies/a.adf") == 200 && !strcmp(disk_call, "delete|a.adf||500"));
    CHECK(call("DELETE", "/v1/floppies/..%2Fapi.txt") == 400 && !strcmp(disk_call, "delete|a.adf||500"));
    CHECK(call("DELETE", "/v1/floppies/%2FAmiga%2Ffloppies%2Fa.adf") == 200 && !strcmp(disk_call, "delete|/Amiga/floppies/a.adf||500"));
    CHECK(call("PUT", "/v1/hardfiles/%2FAmiga%2Fharddrives%2Fw.vhd:copy?to=b") == 200 &&
          !strcmp(disk_call, "hd copy|/Amiga/harddrives/w.vhd|b|500"));
    disk_call[0] = 0;
    CHECK(call("DELETE", "/v1/floppies/%2FAmiga%2Fharddrives%2Fw.vhd") == 400 && call("DELETE", "/v1/floppies/%2FAmiga%2Ffloppies%2F..%2Fa") == 400);
    CHECK(call("DELETE", "/v1/floppies/%2FAmiga%2Ffloppies%2F") == 400 && call("DELETE", "/v1/hardfiles/%2Ftrapdoor%2Fx") == 400);
    CHECK(!disk_call[0]);
    CHECK(call("PUT", "/v1/floppies/a.adf:copy") == 400 && call("GET", "/v1/floppies/a.adf") == 404);
    {   /* the picture, too big for got.all: every byte is looked at as it comes */
        static const char ask[] = "GET /v1/screen HTTP/1.1\r\nX-Password: " PASS "\r\n\r\n";
        uint32_t head = 0, at = 0, wrong = 0, steps = 0;
        char seen[600];
        api_open(api, now);
        api_receive(api, ask, sizeof ask - 1);
        while (!api_done(api) && ++steps < 100000) {
            const uint8_t *p;
            api_step(api, now);
            uint32_t n = api_pull(api, &p);
            if (n > 1460)
                n = 1460;
            for (uint32_t i = 0; i < n; i++) {
                if (head < 4 || memcmp(seen + head - 4, "\r\n\r\n", 4)) {
                    CHECK(head < sizeof seen - 1);
                    seen[head++] = (char)p[i];
                    continue;
                }
                if (at >= 54) {
                    uint32_t x = (at - 54) % 3840 / 3, y = (at - 54) / 3840, c = (at - 54) % 3;
                    wrong += p[i] != (uint8_t)(c == 0 ? x : c == 1 ? y : y >> 8);
                } else if (at < 2) {
                    wrong += p[i] != "BM"[at];
                }
                at++;
            }
            if (n)
                api_sent(api, n, now);
            now++;
        }
        api_close(api);
        seen[head] = 0;
        CHECK(strstr(seen, "200") && strstr(seen, "image/bmp") && strstr(seen, "Content-Length: 2764854"));
        CHECK(at == 2764854 && !wrong);
        no_picture = 1;
        CHECK(call("GET", "/v1/screen") == 409);
        no_picture = 0;
    }
    CHECK(call("PUT", "/v1/hardfiles/w.hdf:tovhd") == 200 && !strcmp(disk_call, "hd tovhd|w.hdf||500"));
    CHECK(call("PUT", "/v1/floppies/a.adf:tovhd") == 404);
    CHECK(call("PUT", "/v1/hardfiles/Games:newfolder") == 200 && !strncmp(disk_call, "hd mkdir|Games|", 15));
    CHECK(call("PUT", "/v1/floppies/Games:newfolder") == 404);
    CHECK(call("PUT", "/v1/hardfiles/w.vhd:new?size=250") == 200 && !strcmp(disk_call, "hd new|w.vhd||250"));
    CHECK(call("PUT", "/v1/hardfiles/w.vhd:new?size=big") == 400);
    CHECK(call("PUT", "/v1/hardfiles/w.vhd:new?size=250&ready=1") == 200 && !strcmp(disk_call, "hd new|w.vhd||250"));
    CHECK(call("PUT", "/v1/hardfiles/w.vhd:new?size=250&ready=0") == 200 && !strcmp(disk_call, "hd newtable|w.vhd||250"));
    CHECK(call("PUT", "/v1/hardfiles/w.vhd:new?size=250&ready=2") == 400);
    CHECK(call("GET", "/v1/hardfiles:job") == 200 && HAS("\"busy\":true,\"percent\":40"));
    CHECK(call("PUT", "/v1/machine:poweroff") == 200 && fake.stopped);
    CHECK(call("GET", "/v1/info") == 200 && HAS("\"state\":\"stopped\""));
    CHECK(call("PUT", "/v1/machine:poweron") == 200 && !fake.stopped);
    CHECK(call("PUT", "/v1/machine:writemem") == 501);
    CHECK(call("PUT", "/v1/machine:explode") == 404);
    CHECK(call("GET", "/v1/nothing") == 404);
    CHECK(call("GET", "/v1/machine:readmem?address=0&length=4") == 404);      /* not a developer */
    CHECK(call("GET", "/v1/debug/log?from=0") == 404);
    CHECK(call("GET", "/v1/debug/status") == 404);

    CHECK(call("GET", "/v1/drives") == 200);
    CHECK(HAS("{\"name\":\"df0\",\"image\":\"floppies/Workbench3.1.adf\",\"writable\":true,\"busy\":false}"));
    CHECK(HAS("{\"name\":\"df1\",\"image\":\"\""));
    CHECK(call("GET", "/v1/floppies") == 200 && HAS("{\"floppies\":[\"Game.adf\",\"Caf\xc3\xa9 2.adf\"]"));
    CHECK(call("GET", "/v1/roms") == 200 && HAS("roms/kick31.rom"));
    CHECK(call("GET", "/v1/hardfiles") == 200 && HAS("harddrives/system.vhd"));
    CHECK(call("GET", "/v1/shared") == 200 && HAS("shared/games"));
    CHECK(call("GET", "/v1/cdroms") == 200 && HAS("{\"cdroms\":[\"/Amiga/cdroms/One.iso\"]"));
    CHECK(call("PUT", "/v1/drives/cd0:mount?image=a.iso") == 404);
    CHECK(call("GET", "/v1/drives") == 200 && !HAS("cdDrive"));
    cd_drive = 1;
    CHECK(call("GET", "/v1/drives") == 200 && HAS("\"cdDrive\":{\"image\":\"\"}"));
    CHECK(call("PUT", "/v1/drives/cd0:mount?image=%2FAmiga%2Fcdroms%2FCaf%C3%A9.iso") == 200);
    CHECK(!strcmp(cd_image, "/Amiga/cdroms/Caf\xe9.iso"));
    CHECK(call("GET", "/v1/drives") == 200 && HAS("\"cdDrive\":{\"image\":\"/Amiga/cdroms/Caf\xc3\xa9.iso\"}"));
    CHECK(call("PUT", "/v1/drives/cd0:mount?image=../x.iso") == 400 && call("PUT", "/v1/drives/cd0:mount") == 400);
    CHECK(call("PUT", "/v1/drives/cd0:mount?image=cdroms//x.iso") == 400);
    CHECK(call("PUT", "/v1/drives/cd0:mount?image=bad.iso") == 400 && HAS("not a CD image"));
    CHECK(call("PUT", "/v1/drives/cd0:eject") == 404 && call("GET", "/v1/drives/cd0:remove") == 404 && cd_image[0]);
    CHECK(call("PUT", "/v1/drives/cd0:remove") == 200 && !cd_image[0]);
    cd_drive = 0;

    /* configurations */
    CHECK(call("GET", "/v1/configs") == 200);
    CHECK(HAS("{\"name\":\"A1200-Fast\",\"default\":true,\"running\":true}"));
    CHECK(HAS("{\"name\":\"Caf\xc3\xa9 \\\"one\\\"\",\"default\":false,\"running\":false}"));
    CHECK(call("GET", "/v1/configs/A1200-Fast") == 200 && HAS("df0=floppies/Workbench3.1.adf\\n"));
    CHECK(call("GET", "/v1/configs/Caf%C3%A9%20%22one%22") == 200);
    CHECK(HAS("# \xc3\xa9 and a bad byte \xc3\xbf, a tab\\u0009\\n"));
    CHECK(call("GET", "/v1/configs/none") == 404 && HAS("no such configuration"));

    send_with("PUT", "/v1/configs/New%20one", PASS, "kickstart=a\n");
    CHECK(got.status == 200 && find("New one") >= 0 && !strcmp(fake.config[find("New one")].text, "kickstart=a\n"));
    send_with("PUT", "/v1/configs/x", PASS, "nonsense");
    CHECK(got.status == 400 && HAS("line 1"));
    CHECK(call("PUT", "/v1/configs/x") == 400);
    CHECK(call("PUT", "/v1/configs/New%20one:start") == 200 && fake.starts == 1);
    CHECK(call("PUT", "/v1/configs/New%20one:default") == 200 && !strcmp(fake.standard, "New one"));
    CHECK(call("PUT", "/v1/configs/A1200-Fast:default?clear=1") == 200 && !strcmp(fake.standard, "New one"));
    CHECK(call("PUT", "/v1/configs/New%20one:default?clear=1") == 200 && !fake.standard[0]);
    CHECK(call("PUT", "/v1/configs/New%20one:rename?to=A1200-Fast") == 409);
    CHECK(call("PUT", "/v1/configs/New%20one:rename?to=Caf%C3%A9") == 200 && find("Caf\xe9") >= 0);
    CHECK(call("PUT", "/v1/configs/Caf%C3%A9:rename?to=..%2Fx") == 400);
    CHECK(call("PUT", "/v1/configs/Caf%C3%A9:rename") == 400);
    CHECK(call("PUT", "/v1/configs/Caf%C3%A9:dance") == 404);
    CHECK(call("GET", "/v1/configs/Caf%C3%A9:start") == 404);
    CHECK(call("DELETE", "/v1/configs/Caf%C3%A9") == 200 && find("Caf\xe9") < 0);
    CHECK(call("DELETE", "/v1/configs/Caf%C3%A9") == 404);

    /* names that are not one plain file */
    static const char *const names[] = {
        "a%2Fb", "a/b", "a%5Cb", "a\\b", "..", "%2e%2e", "a..b", ".hidden", "", "a%00", "a%3Ab", "a%01", "a%C3",
        "%E2%82%AC", "%FF", "%C2%80", "bad%g1",
    };
    int writes = fake.writes;
    for (unsigned i = 0; i < sizeof names / sizeof *names; i++) {
        char path[300];
        snprintf(path, sizeof path, "/v1/configs/%s", names[i]);
        send_with("PUT", path, PASS, "kickstart=a\n");
        CHECK(got.status == 400 || got.status == 404);
        snprintf(path, sizeof path, "/v1/drives/df1:mount?image=%s", names[i]);
        CHECK(call("PUT", path) == 400);
    }
    CHECK(fake.writes == writes && !fake.opened[0]);
    char longest[400] = "/v1/configs/";
    memset(longest + 12, 'n', API_NAME_MAX + 1);
    send_with("PUT", longest, PASS, "kickstart=a\n");
    CHECK(got.status == 400);
    longest[12 + API_NAME_MAX] = 0;
    send_with("PUT", longest, PASS, "kickstart=a\n");
    CHECK(got.status == 200);

    /* everything that changes answers 409 while the screen is in use; reading goes on */
    fake.busy = 1;
    static const struct { const char *method, *path; } changes[] = {
        { "PUT", "/v1/machine:reset" }, { "PUT", "/v1/machine:reboot" }, { "PUT", "/v1/machine:poweroff" },
        { "PUT", "/v1/machine:poweron" }, { "PUT", "/v1/drives/df1:mount?image=Game.adf" },
        { "PUT", "/v1/drives/df0:remove" }, { "PUT", "/v1/drives/df0:remove?discard=1" },
        { "DELETE", "/v1/configs/A1200-Fast" }, { "PUT", "/v1/configs/A1200-Fast:start" },
        { "PUT", "/v1/configs/A1200-Fast:default" }, { "PUT", "/v1/configs/A1200-Fast:default?clear=1" },
        { "PUT", "/v1/configs/A1200-Fast:rename?to=b" }, { "PUT", "/v1/settings/ftp" }, { "PUT", "/v1/machine:linux" },
    };
    static fake_t before;
    memcpy(&before, &fake, sizeof fake);
    for (unsigned i = 0; i < sizeof changes / sizeof *changes; i++)
        CHECK(call(changes[i].method, changes[i].path) == 409 && HAS("in use"));
    send_with("PUT", "/v1/configs/A1200-Fast", PASS, "kickstart=a\n");
    CHECK(got.status == 409);
    CHECK(!memcmp(&before, &fake, sizeof fake));
    CHECK(call("GET", "/v1/drives") == 200 && call("GET", "/v1/configs") == 200);
}

static void begin(const char *path)
{
    char r[500];
    int n = snprintf(r, sizeof r, "PUT %s HTTP/1.1\r\nX-Password: " PASS "\r\n\r\n", path);
    got.length = 0;
    api_open(api, now);
    api_receive(api, r, (uint32_t)n);
}

static void finish(void)
{
    for (int i = 0; i < 1000 && !api_done(api); i++) {
        api_step(api, now++);
        take(100000);
    }
    api_close(api);
    look();
}

static void test_drives(void)
{
    fake_reset();
    start("password=" PASS);

    CHECK(call("PUT", "/v1/drives/df1:mount?image=Game.adf") == 200);
    CHECK(fake.inserts == 1 && fake.inserted_right && fake.inserted_size == 901120 && fake.max_read == API_PIECE);
    CHECK(fake.reads == 901120 / 32768 + 1 && fake.readies == 2 && !strcmp(fake.image[1], "floppies/Game.adf"));
    CHECK(call("PUT", "/v1/drives/df1:mount?image=Game.adf") == 200 && fake.inserts == 1);   /* it is there */
    CHECK(call("PUT", "/v1/drives/df0:mount?image=game.ADF") == 409 && HAS("another drive"));
    CHECK(call("PUT", "/v1/drives/df1:mount?image=Caf%C3%A9%202.adf") == 200 && !strcmp(fake.image[1], "floppies/Caf\xe9 2.adf"));
    CHECK(call("PUT", "/v1/drives/df1:mount?image=Big.adf") == 200 && fake.inserted_size == 1802240 && fake.inserted_right);
    CHECK(call("PUT", "/v1/drives/df1:mount?image=Odd.adf") == 400);
    CHECK(call("PUT", "/v1/drives/df1:mount?image=Missing.adf") == 404);
    CHECK(call("PUT", "/v1/drives/df1:mount") == 400);
    CHECK(call("PUT", "/v1/drives/df2:mount?image=Game.adf") == 404);
    CHECK(call("PUT", "/v1/drives/df9:mount?image=Game.adf") == 404);
    CHECK(call("PUT", "/v1/drives/df1:shake") == 404);
    CHECK(call("GET", "/v1/drives/df1:remove") == 404);

    int inserts = fake.inserts;
    fake.ready_fails = 1;
    CHECK(call("PUT", "/v1/drives/df1:mount?image=Game.adf") == 409 && HAS("saved"));
    CHECK(call("PUT", "/v1/drives/df1:remove") == 409 && fake.ejects == 0);
    CHECK(call("PUT", "/v1/drives/df1:remove") == 409 && fake.ejects == 0);      /* asking twice throws nothing away */
    CHECK(call("PUT", "/v1/drives/df1:remove?discard=1") == 200 && fake.ejects == 1 && fake.discards == 1);
    fake.ready_fails = 0;
    CHECK(call("PUT", "/v1/drives/df0:remove") == 200 && !fake.image[0][0] && fake.discards == 1);
    fake.read_fails = 1;
    CHECK(call("PUT", "/v1/drives/df1:mount?image=Game.adf") == 409 && fake.inserts == inserts);
    fake.read_fails = 0;
    fake.insert_fails = 1;
    CHECK(call("PUT", "/v1/drives/df1:mount?image=Game.adf") == 409);
    fake.insert_fails = 0;

    /* the drive or the screen changes while the image is read */
    begin("/v1/drives/df1:mount?image=Game.adf");
    for (int i = 0; i < 5; i++)
        api_step(api, now++);
    const uint8_t *p;
    CHECK(api_pull(api, &p) == 0 && !api_done(api));
    strcpy(fake.image[1], "floppies/other.adf");
    finish();
    CHECK(got.status == 409 && HAS("changed") && fake.inserts == inserts);
    fake.image[1][0] = 0;

    begin("/v1/drives/df1:mount?image=Game.adf");
    for (int i = 0; i < 5; i++)
        api_step(api, now++);
    fake.busy = 1;
    finish();
    CHECK(got.status == 409 && fake.inserts == inserts);
    fake.busy = 0;

    /* the client goes away halfway: nothing changes, and the next one is served */
    begin("/v1/drives/df1:mount?image=Game.adf");
    for (int i = 0; i < 5; i++)
        api_step(api, now++);
    api_close(api);
    int reads = fake.reads;
    for (int i = 0; i < 50; i++)
        api_step(api, now++);
    CHECK(fake.reads == reads && fake.inserts == inserts && !fake.image[1][0]);
    CHECK(call("GET", "/v1/info") == 200);

    /* a smaller buffer */
    api->image_room = 901120;
    CHECK(call("PUT", "/v1/drives/df1:mount?image=Big.adf") == 409);
}

static void test_hard(void)
{
    fake_reset();
    start("password=" PASS);

    CHECK(call("GET", "/v1/drives") == 200 && HAS("\"hardDrives\":[{\"name\":\"hd0\",\"image\":\"harddrives/Caf"));
    CHECK(HAS("\"checkpoint\":\"active\",\"percent\":85,\"sizeMB\":256,\"warning\":true,\"busy\":false"));
    CHECK(!HAS("hd1"));
    CHECK(call("GET", "/v1/info") == 200 && HAS("\"checkpoint\""));
    CHECK(HAS("\"warnings\":[\"hd0: the checkpoint is 85% full\"]"));

    fake.stopped = 0;
    CHECK(call("PUT", "/v1/drives/hd0:checkpoint") == 409 && HAS("power it off"));
    fake.stopped = 1;
    CHECK(call("PUT", "/v1/drives/hd0:checkpoint") == 200 && fake.cp_action == API_CP_TAKE && fake.cp_mb == 0);
    CHECK(call("PUT", "/v1/drives/hd1:checkpoint?size=64") == 200 && fake.cp_unit == 1 && fake.cp_mb == 64);
    CHECK(call("PUT", "/v1/drives/hd0:revert") == 200 && fake.cp_action == API_CP_REVERT && fake.cp_unit == 0);
    CHECK(call("PUT", "/v1/drives/hd0:merge") == 200 && fake.cp_action == API_CP_MERGE);

    int calls = fake.cp_calls;
    CHECK(call("PUT", "/v1/drives/hd0:checkpoint?size=3") == 400);
    CHECK(call("PUT", "/v1/drives/hd0:checkpoint?size=4096") == 400);
    CHECK(call("PUT", "/v1/drives/hd0:checkpoint?size=lots") == 400);
    CHECK(call("PUT", "/v1/drives/hd2:merge") == 404);
    CHECK(call("PUT", "/v1/drives/hd0:shake") == 404);
    CHECK(call("PUT", "/v1/drives/hd0") == 404);
    CHECK(call("GET", "/v1/drives/hd0:merge") == 404);
    CHECK(call("PUT", "/v1/drives/hd0:mount?image=Game.adf") == 404);
    fake.busy = 1;
    CHECK(call("PUT", "/v1/drives/hd0:merge") == 409);
    fake.busy = 0;
    CHECK(fake.cp_calls == calls);
}

static void test_developer(void)
{
    fake_reset();
    start("password=" PASS "\ndeveloper=on\n");
    CHECK(call("GET", "/v1/info") == 200 && HAS("\"log\",\"status\",\"readmem\""));
    CHECK(call("GET", "/v1/debug/status") == 200 && HAS("up 5 s\\nspeed 100%"));
    CHECK(call("GET", "/v1/debug/log?from=0") == 200 && HAS("\"from\":100,"));
    CHECK(HAS("[H6] started\\u000d\\n\\u0001 quote \\\" \xc3\xa9"));
    CHECK(call("GET", "/v1/debug/log?from=110") == 200 && HAS("\"from\":110,"));
    CHECK(call("GET", "/v1/debug/log?from=4294967295") == 200 && HAS("\"text\":\"\""));
    CHECK(call("GET", "/v1/debug/log?from=4294967296") == 400);
    CHECK(call("GET", "/v1/debug/log?from=x") == 400);
    CHECK(call("GET", "/v1/debug/log") == 200);

    static const char *const good[] = { "address=0&length=1", "address=0x1000&length=65536", "length=4097&address=256",
                                        "address=0x1FFFFF&length=1" };
    static const uint32_t at[] = { 0, 0x1000, 256, 0x1fffff }, size[] = { 1, 65536, 4097, 1 };
    for (int i = 0; i < 4; i++) {
        char path[100];
        snprintf(path, sizeof path, "/v1/machine:readmem?%s", good[i]);
        CHECK(call("GET", path) == 200 && got.body_length == size[i]);
        int right = 1;
        for (uint32_t k = 0; k < got.body_length; k++)
            right &= (uint8_t)got.body[k] == pattern(at[i] + k);
        CHECK(right);
    }
    static const char *const bad[] = { "address=0&length=0", "address=0&length=65537", "address=0x200000&length=1",
                                       "address=0x1FFFFF&length=2", "address=0xFFFFFFFF&length=2", "length=1",
                                       "address=0", "address=-1&length=1", "address=0x&length=1", "address=1f&length=1" };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
        char path[100];
        snprintf(path, sizeof path, "/v1/machine:readmem?%s", bad[i]);
        CHECK(call("GET", path) == 400);
    }

    /* memory that stops being readable halfway: the connection ends short */
    fake.mem_fails = 3;
    api_open(api, now);
    const char *r = "GET /v1/machine:readmem?address=0&length=20000 HTTP/1.1\r\nX-Password: " PASS "\r\n\r\n";
    api_receive(api, r, (uint32_t)strlen(r));
    got.length = 0;
    for (int i = 0; i < 1000 && !api_done(api); i++) {
        api_step(api, now++);
        take(100000);
    }
    CHECK(api_done(api) && got.length < 20000);
    api_close(api);
}

static void test_connection(void)
{
    fake_reset();
    start("password=" PASS);
    const char *info = "GET /v1/info HTTP/1.1\r\nX-Password: " PASS "\r\n\r\n";
    exchange_bytes(info, (uint32_t)strlen(info), 1);
    CHECK(got.status == 200);

    /* nothing at all: closed without a word */
    exchange_bytes("", 0, 1);
    CHECK(got.length == 0);
    /* half a request: 400 after five seconds */
    uint32_t began = now;
    exchange_bytes("GET /v1/in", 10, 1);
    CHECK(got.status == 400 && now - began >= API_REQUEST_MS);
    /* an answer nobody takes is given up */
    api_open(api, now);
    api_receive(api, info, (uint32_t)strlen(info));
    api_step(api, now);
    const uint8_t *p;
    CHECK(api_pull(api, &p) > 0 && !api_done(api));
    api_sent(api, 5, now + 100);
    api_step(api, now + 100 + API_STALL_MS - 1);
    CHECK(!api_done(api));
    api_step(api, now + 100 + API_STALL_MS);
    CHECK(api_done(api) && api_pull(api, &p) == 0);
    api_close(api);

    exchange_bytes("junk\r\n\r\n", 8, 1);
    CHECK(got.status == 400);
    const char *chunked = "PUT /v1/configs/a HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n";
    exchange_bytes(chunked, (uint32_t)strlen(chunked), 1);
    CHECK(got.status == 501);
#define NUL_HEAD "PUT /v1/configs/a HTTP/1.1\r\nX-Password: " PASS "\r\nContent-Length: 3\r\n\r\n"
    exchange_bytes(NUL_HEAD "a\0b", sizeof NUL_HEAD - 1 + 3, 7);
    CHECK(got.status == 400);

    /* a full body */
    static char body[HTTP_BODY_MAX + 1];
    memset(body, 'k', HTTP_BODY_MAX);
    send_with("PUT", "/v1/configs/a", PASS, body);
    CHECK(got.status == 200);
    send_with("GET", "/v1/configs/a", PASS, 0);
    CHECK(got.status == 200 && got.body_length > HTTP_BODY_MAX);

    /* lists too long for the answer say so and stay JSON */
    fake.list_many = 100000;
    CHECK(call("GET", "/v1/floppies") == 200);
    CHECK(call("GET", "/v1/configs") == 200);
    fake.list_many = 0;

    /* the busy answer for a second client */
    got.length = (uint32_t)strlen(API_BUSY_ANSWER);
    memcpy(got.all, API_BUSY_ANSWER, got.length);
    look();
    CHECK(got.status == 503);

    /* five wrong passwords lock everything for a minute, over connections */
    for (int i = 0; i < 5; i++) {
        send_with("GET", "/v1/info", "guess the password", 0);
        CHECK(got.status == 403);
    }
    CHECK(call("GET", "/v1/info") == 403 && HAS("minute"));
    send_with("GET", "/", 0, 0);
    CHECK(got.status == 403);
    now += HTTP_LOCK_MS - 1000;
    CHECK(call("GET", "/v1/info") == 403);
    now += 1000;
    CHECK(call("GET", "/v1/info") == 200);
}

static void test_reboot(void)
{
    fake_reset();
    start("password=" PASS);
    send_with("PUT", "/v1/machine:reboot", "wrong password", 0);
    CHECK(got.status == 403);
    CHECK(call("GET", "/v1/machine:reboot") == 404);

    /* not before the answer is away, and then a moment later, once */
    const uint8_t *p;
    begin("/v1/machine:reboot");
    for (int i = 0; i < 2000; i++)
        api_step(api, now++);
    CHECK(fake.reboots == 0 && api_pull(api, &p) > 0);
    take(100000);                       /* the head */
    api_step(api, now += 2 * API_REBOOT_MS);
    CHECK(fake.reboots == 0 && !api_done(api));
    take(100000);
    CHECK(api_done(api));
    api_close(api);
    look();
    CHECK(got.status == 200);
    api_step(api, now);
    api_step(api, now + API_REBOOT_MS - 1);
    CHECK(fake.reboots == 0);
    api_step(api, now + API_REBOOT_MS);
    api_step(api, now + 10 * API_REBOOT_MS);
    CHECK(fake.reboots == 1);

    /* a client that goes without its answer still gets the reboot */
    now += 20000;
    begin("/v1/machine:reboot");
    api_step(api, now);
    api_close(api);
    api_step(api, now);
    api_step(api, now + API_REBOOT_MS);
    CHECK(fake.reboots == 2);
}

/* ---- noise ---- */

static void fuzz(int rounds)
{
    static const char *const words[] = {
        "GET ", "PUT ", "POST ", "DELETE ", "/", "v1/", "info", "drives", "configs", "floppies", "machine:", "reset",
        "reboot", "debug/", "log", "readmem", "?", "&", "=", "address", "length", "from", "image", "to", "clear",
        "discard", "1", "df0", "df1", "df3", ":mount", ":remove", ":start", ":default", ":rename", "A1200-Fast",
        "Game.adf", "Big.adf", "%", "%2e", "%2F", "%C3%A9", "%00", "..", "\\", " HTTP/1.1", "\r\n", "\n", "\r", ": ",
        "X-Password", "Content-Length", "Transfer-Encoding", "0x", "65536", "4096", "4294967295", "\"", "\xff", "\xc3", " ",
    };
    static char r[12000];
    int served = 0, locked = 0;

    fake_reset();
    start("password=" PASS "\ndeveloper=on\n");
    for (int round = 0; round < rounds; round++) {
        int n = 0, kind = (int)random_to(10);

        if (round % 64 == 0)
            fake_reset();
        fake.busy = !random_to(20);
        fake.ready_fails = !random_to(20);
        fake.read_fails = !random_to(30);
        fake.mem_fails = !random_to(30) ? (int)random_to(4) + 1 : 0;
        fake.stopped = !random_to(5);

        if (kind < 2) {                         /* anything at all */
            n = (int)random_to(kind ? 7000 : 100);
            for (int i = 0; i < n; i++)
                r[i] = (char)random_to(256);
        } else if (kind < 4) {                  /* words strung together */
            while (n < 3000 && random_to(30))
                n += snprintf(r + n, sizeof r - n, "%s", words[random_to(sizeof words / sizeof *words)]);
            n += snprintf(r + n, sizeof r - n, "\r\n\r\n");
        } else {                                /* a request with words for a path, then perhaps damaged */
            static const char *const methods[] = { "GET", "PUT", "DELETE" };
            static const char *const paths[] = {
                "/v1/info", "/v1/drives", "/v1/configs", "/v1/configs/", "/v1/drives/df0:", "/v1/drives/df1:",
                "/v1/machine:", "/v1/machine:readmem?address=", "/v1/debug/log?from=", "/v1/debug/status", "/",
                "/v1/drives/df1:mount?image=", "/v1/configs/A1200-Fast", "/v1/floppies",
            };
            n = snprintf(r, sizeof r, "%s %s", methods[random_to(3)], paths[random_to(sizeof paths / sizeof *paths)]);
            while (random_to(3) && n < 500) {
                const char *w = words[random_to(sizeof words / sizeof *words)];
                if (!strpbrk(w, " \r\n"))
                    n += snprintf(r + n, sizeof r - n, "%s", w);
            }
            n += snprintf(r + n, sizeof r - n, " HTTP/1.1\r\nX-Password: %s\r\n", random_to(20) ? PASS : "nope nope");
            if (!random_to(3)) {
                int body = (int)random_to(random_to(4) ? 60 : 4200);
                n += snprintf(r + n, sizeof r - n, "Content-Length: %d\r\n\r\n", body);
                for (int i = 0; i < body; i++)
                    r[n++] = (char)(random_to(20) ? 'a' + random_to(26) : 1 + random_to(255));
            } else {
                n += snprintf(r + n, sizeof r - n, "\r\n");
            }
            if (kind >= 8)
                for (int k = (int)random_to(6); k >= 0; k--)
                    r[random_to((uint32_t)n)] = (char)random_to(256);
            if (!random_to(20))
                n = (int)random_to((uint32_t)n + 1);
        }
        /* a connection dropped at any moment */
        if (!random_to(20)) {
            api_open(api, now);
            api_receive(api, r, random_to((uint32_t)n + 1));
            for (int i = (int)random_to(40); i; i--) {
                api_step(api, now += 1 + random_to(20));
                got.length = 0;
                take(1 + random_to(100));
            }
            api_close(api);
            continue;
        }
        exchange_bytes(r, (uint32_t)n, 0);
        served += got.status == 200;
        locked += got.status == 403;
        if (locked > 2 || !random_to(100))
            now += HTTP_LOCK_MS, locked = 0;
    }
    printf("fuzz: %d rounds, %d answered 200\n", rounds, served);
    CHECK(served > rounds / 50);          /* or the noise never got past the door */
}

int main(int argc, char **argv)
{
    api = malloc(sizeof *api);
    image = malloc(API_IMAGE_MAX);
    srand(1);

    test_settings();
    test_http();
    test_calls();
    test_drives();
    test_hard();
    test_developer();
    test_connection();
    test_reboot();
    fuzz(argc > 1 ? atoi(argv[1]) : 20000);

    free(api);
    free(image);
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
