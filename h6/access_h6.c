/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * trapdoor/config/network.txt (access_h6.h). The password is kept as SHA-256, salted and repeated: hash = SHA256(salt, password),
 * then SHA256(hash, salt, password) again and again. The API and FTP still take the password itself, over plain HTTP
 * and FTP; the hash is so that the stick does not show it.
 */
#include "access_h6.h"
#include "secret_h6.h"

#define ROUNDS_MOST 100000              /* a file asking for more would stop the machine for each try */

static uint32_t length_of(const char *s)
{
    uint32_t n = 0;

    while (n <= H6_PASSWORD_MOST && s[n])
        n++;
    return n;
}

static void once(const uint8_t *before, const uint8_t salt[H6_SALT], const char *password, uint32_t n, uint8_t out[32])
{
    h6_sha256_t s;

    h6_sha256_init(&s);
    if (before)
        h6_sha256_add(&s, before, 32);
    h6_sha256_add(&s, salt, H6_SALT);
    h6_sha256_add(&s, password, n);
    h6_sha256_done(&s, out);
}

static void work(const uint8_t salt[H6_SALT], uint32_t rounds, const char *password, uint32_t n, uint8_t out[32])
{
    once(0, salt, password, n, out);
    for (uint32_t i = 1; i < rounds; i++)
        once(out, salt, password, n, out);
}

/* the same time however much of it is right */
static int same32(const uint8_t *a, const uint8_t *b)
{
    uint32_t differ = 0;

    for (int i = 0; i < 32; i++)
        differ |= (uint32_t)(a[i] ^ b[i]);
    return !differ;
}

int h6_password_set(h6_password_t *p, const char *password, const uint8_t salt[H6_SALT])
{
    uint32_t n = length_of(password);

    if (n < H6_PASSWORD_LEAST || n > H6_PASSWORD_MOST)
        return -1;
    for (int i = 0; i < H6_SALT; i++)
        p->salt[i] = salt ? salt[i] : 0;
    p->rounds = H6_ACCESS_ROUNDS;
    work(p->salt, p->rounds, password, n, p->hash);
    p->have_seen = 0;
    return 0;
}

int h6_password_right(h6_password_t *p, const char *given)
{
    uint8_t quick[32], slow[32];
    uint32_t n = length_of(given);

    if (n > H6_PASSWORD_MOST)
        return 0;
    if (p->key_rounds) {
        work(p->key_salt, p->key_rounds, given, n, slow);
        if (same32(slow, p->key_hash))
            return 1;
    }
    if (!p->rounds)
        return 0;
    once(0, p->salt, given, n, quick);
    if (p->have_seen && same32(quick, p->seen))
        return 1;
    work(p->salt, p->rounds, given, n, slow);
    if (!same32(slow, p->hash))
        return 0;
    for (int i = 0; i < 32; i++)
        p->seen[i] = quick[i];
    p->have_seen = 1;
    return 1;
}

static int is(const char *a, uint32_t n, const char *word)
{
    uint32_t i = 0;

    for (; i < n && word[i]; i++)
        if (a[i] != word[i])
            return 0;
    return i == n && !word[i];
}

static int nibble(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* count bytes of hex at *p, and after them end (0: the end of the value): 0, or -1 */
static int hex(const char **p, const char *stop, uint8_t *to, int count, char end)
{
    const char *s = *p;

    for (int i = 0; i < count; i++, s += 2) {
        if (stop - s < 2 || nibble(s[0]) < 0 || nibble(s[1]) < 0)
            return -1;
        to[i] = (uint8_t)(nibble(s[0]) << 4 | nibble(s[1]));
    }
    if (end ? s >= stop || *s++ != end : s != stop)
        return -1;
    *p = s;
    return 0;
}

static int hashed(h6_password_t *p, const char *v, uint32_t n)
{
    const char *stop = v + n;
    uint32_t rounds = 0;

    if (n < 7 || !is(v, 7, "sha256$"))
        return -1;
    for (v += 7; v < stop && *v >= '0' && *v <= '9' && rounds <= ROUNDS_MOST; v++)
        rounds = rounds * 10 + (uint32_t)(*v - '0');
    if (!rounds || rounds > ROUNDS_MOST || v >= stop || *v++ != '$' || hex(&v, stop, p->salt, H6_SALT, '$') ||
        hex(&v, stop, p->hash, 32, 0))
        return -1;
    p->rounds = rounds;
    return 0;
}

static uint32_t number(const char *v, uint32_t n)
{
    uint32_t x = 0, i = 0;

    for (; i < n && v[i] >= '0' && v[i] <= '9' && x <= 65535; i++)
        x = x * 10 + (uint32_t)(v[i] - '0');
    return n && i == n && x <= 65535 ? x : 0;
}

int h6_address_parse(const char *v, uint32_t n, uint32_t *address)
{
    uint32_t i = 0, all = 0;

    for (int part = 0; part < 4; part++) {
        uint32_t x = 0, from = i;
        for (; i < n && v[i] >= '0' && v[i] <= '9' && i - from < 3; i++)
            x = x * 10 + (uint32_t)(v[i] - '0');
        if (i == from || x > 255 || (part < 3 && (i >= n || v[i++] != '.')))
            return -1;
        all = all << 8 | x;
    }
    if (i != n)
        return -1;
    *address = all;
    return 0;
}

int h6_host_ok(const char *v, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        if (!((v[i] >= 'a' && v[i] <= 'z') || (v[i] >= 'A' && v[i] <= 'Z') || (v[i] >= '0' && v[i] <= '9') ||
              (i && i + 1 < n && v[i] == '-')))
            return 0;
    return n && n <= H6_HOST_MOST;
}

int h6_server_ok(const char *v, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        if (!((v[i] >= 'a' && v[i] <= 'z') || (v[i] >= 'A' && v[i] <= 'Z') || (v[i] >= '0' && v[i] <= '9') ||
              (i && (v[i] == '.' || v[i] == '-'))))
            return 0;
    return n && n <= H6_NTP_MOST;
}

/* "-05:00": the minutes, or 0 */
static int16_t zone(const char *v, uint32_t n)
{
    if (n != 6 || (v[0] != '+' && v[0] != '-') || v[3] != ':')
        return 0;
    for (int i = 1; i < 6; i++)
        if (i != 3 && (v[i] < '0' || v[i] > '9'))
            return 0;
    int m = ((v[1] - '0') * 10 + v[2] - '0') * 60 + (v[4] - '0') * 10 + v[5] - '0';
    m = v[0] == '-' ? -m : m;
    return (int16_t)(m < H6_ZONE_LEAST || m > H6_ZONE_MOST ? 0 : m);
}

static uint32_t address(const char *v, uint32_t n)
{
    uint32_t a;

    return h6_address_parse(v, n, &a) ? 0 : a;
}

void h6_access_parse(h6_access_t *a, const void *text, uint32_t size, const uint8_t salt[H6_SALT])
{
    const char *p = text;
    uint32_t at = 0;

    for (uint32_t i = 0; i < sizeof *a; i++)
        ((uint8_t *)a)[i] = 0;
    a->port = 80;
    if (size >= 3 && (uint8_t)p[0] == 0xef && (uint8_t)p[1] == 0xbb && (uint8_t)p[2] == 0xbf)
        at = 3;                         /* Notepad's mark */

    while (at < size) {
        uint32_t from = at, end, eq;
        while (at < size && p[at] != '\n')
            at++;
        end = at;
        if (at < size)
            at++;
        while (from < end && (p[from] == ' ' || p[from] == '\t'))
            from++;
        while (end > from && (p[end - 1] == ' ' || p[end - 1] == '\t' || p[end - 1] == '\r'))
            end--;
        for (eq = from; eq < end && p[eq] != '='; eq++)
            ;
        if (eq == end || p[from] == '#')
            continue;

        uint32_t key_end = eq, value = eq + 1;
        while (key_end > from && (p[key_end - 1] == ' ' || p[key_end - 1] == '\t'))
            key_end--;
        while (value < end && (p[value] == ' ' || p[value] == '\t'))
            value++;
        const char *k = p + from, *v = p + value;
        uint32_t kn = key_end - from, vn = end - value;

        if (is(k, kn, "password")) {
            char clear[H6_PASSWORD_MOST + 1];
            int good = vn <= H6_PASSWORD_MOST;
            for (uint32_t i = 0; good && i < vn; i++) {
                if ((uint8_t)v[i] < 32 || v[i] == 127)
                    good = 0;
                clear[i] = v[i];
            }
            clear[good ? vn : 0] = 0;
            a->plain = 1;
            if (!good || h6_password_set(&a->password, clear, salt))
                a->password.rounds = 0;         /* the last line counts, and this one is no password */
            for (uint32_t i = 0; i < sizeof clear; i++)
                ((volatile char *)clear)[i] = 0;
        } else if (is(k, kn, "password-hash")) {
            if (hashed(&a->password, v, vn))
                a->password.rounds = 0;
        } else if (is(k, kn, "key-hash")) {
            h6_password_t key;
            a->password.key_rounds = 0;
            if (!hashed(&key, v, vn)) {
                for (int i = 0; i < H6_SALT; i++)
                    a->password.key_salt[i] = key.salt[i];
                for (int i = 0; i < 32; i++)
                    a->password.key_hash[i] = key.hash[i];
                a->password.key_rounds = key.rounds;
            }
        } else if (is(k, kn, "api")) {
            a->api = is(v, vn, "on");
        } else if (is(k, kn, "ftp")) {
            a->ftp = is(v, vn, "on");
        } else if (is(k, kn, "port")) {
            if (number(v, vn))
                a->port = (uint16_t)number(v, vn);
        } else if (is(k, kn, "address")) {
            a->manual = is(v, vn, "manual");
        } else if (is(k, kn, "ip")) {
            a->ip = address(v, vn);
        } else if (is(k, kn, "netmask")) {
            a->mask = address(v, vn);
        } else if (is(k, kn, "gateway")) {
            a->gateway = address(v, vn);
        } else if (is(k, kn, "dns")) {
            a->dns = address(v, vn);
        } else if (is(k, kn, "ntp")) {
            uint32_t i = 0;
            if (is(v, vn, "off"))
                a->ntp[i++] = '-';
            else if (h6_server_ok(v, vn))
                for (; i < vn; i++)
                    a->ntp[i] = v[i];
            a->ntp[i] = 0;
        } else if (is(k, kn, "hostname")) {
            uint32_t i = 0;
            if (h6_host_ok(v, vn) && !is(v, vn, "a1200"))
                for (; i < vn; i++)
                    a->host[i] = v[i];
            a->host[i] = 0;
        } else if (is(k, kn, "use")) {
            a->use = is(v, vn, "ethernet") ? 1 : is(v, vn, "wifi") ? 2 : 0;
        } else if (is(k, kn, "utc")) {
            a->zone = zone(v, vn);
        } else if (is(k, kn, "developer")) {
            a->developer = is(v, vn, "on");
        } else if (is(k, kn, "memory-write")) {
            a->memory_write = is(v, vn, "on");
        }
    }
}

static char *put(char *out, const char *s)
{
    while (*s)
        *out++ = *s++;
    return out;
}

static char *put_number(char *out, uint32_t x)
{
    char digits[10];
    int n = 0;

    do
        digits[n++] = (char)('0' + x % 10);
    while (x /= 10);
    while (n)
        *out++ = digits[--n];
    return out;
}

static char *put_hex(char *out, const uint8_t *from, int n)
{
    for (int i = 0; i < n; i++) {
        *out++ = "0123456789abcdef"[from[i] >> 4];
        *out++ = "0123456789abcdef"[from[i] & 15];
    }
    return out;
}

char *h6_address_text(char *out, uint32_t address)
{
    for (int shift = 24; shift >= 0; shift -= 8) {
        out = put_number(out, address >> shift & 255);
        if (shift)
            *out++ = '.';
    }
    *out = 0;
    return out;
}

char *h6_zone_text(char *out, int m)
{
    *out++ = m < 0 ? '-' : '+';
    m = m < 0 ? -m : m;
    *out++ = (char)('0' + m / 600);
    *out++ = (char)('0' + m / 60 % 10);
    *out++ = ':';
    *out++ = (char)('0' + m % 60 / 10);
    *out++ = (char)('0' + m % 10);
    *out = 0;
    return out;
}

static char *put_address(char *out, const char *name, uint32_t address)
{
    if (!address)
        return out;
    out = h6_address_text(put(out, name), address);
    *out++ = '\n';
    return out;
}

uint32_t h6_access_write(const h6_access_t *a, char *out)
{
    char *p = put(out, "# The network settings of trapdoor and bare metal. Set the password in either.\n");

    p = put(p, a->ftp ? "ftp=on\n" : "ftp=off\n");
    p = put(p, a->api ? "api=on\n" : "api=off\n");
    if (a->developer)
        p = put(p, "developer=on\n");
    if (a->memory_write)
        p = put(p, "memory-write=on\n");
    if (a->port != 80) {
        p = put_number(put(p, "port="), a->port);
        *p++ = '\n';
    }
    if (a->host[0]) {
        p = put(put(p, "hostname="), a->host);
        *p++ = '\n';
    }
    if (a->use)
        p = put(p, a->use == 1 ? "use=ethernet\n" : "use=wifi\n");
    if (a->manual)
        p = put(p, "address=manual\n");
    p = put_address(p, "ip=", a->ip);
    p = put_address(p, "netmask=", a->mask);
    p = put_address(p, "gateway=", a->gateway);
    p = put_address(p, "dns=", a->dns);
    if (a->ntp[0]) {
        p = put(put(p, "ntp="), a->ntp[0] == '-' ? "off" : a->ntp);
        *p++ = '\n';
    }
    if (a->zone) {
        p = h6_zone_text(put(p, "utc="), a->zone);
        *p++ = '\n';
    }
    if (a->password.rounds) {
        p = put_number(put(p, "password-hash=sha256$"), a->password.rounds);
        *p++ = '$';
        p = put_hex(p, a->password.salt, H6_SALT);
        *p++ = '$';
        p = put_hex(p, a->password.hash, 32);
        *p++ = '\n';
    }
    if (a->password.key_rounds) {
        p = put_number(put(p, "key-hash=sha256$"), a->password.key_rounds);
        *p++ = '$';
        p = put_hex(p, a->password.key_salt, H6_SALT);
        *p++ = '$';
        p = put_hex(p, a->password.key_hash, 32);
        *p++ = '\n';
    }
    return (uint32_t)(p - out);
}
