/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The small part of HTTP/1.1 the network API needs: one request per connection, read in whatever pieces it arrives in,
 * the password in X-Password, and the head of the answer.
 *
 * It faces the network, so it refuses what it does not need: a head over 2 KB, a body over 4 KB or without a plain
 * Content-Length, control characters, a header given twice that matters.
 *
 * No C library: it builds into Emu68 and on a PC (apitest/). Text is taken a byte at a time, so the processor's byte
 * order does not matter.
 */

#include <stdint.h>

#include "http.h"

void http_start(http_t *h)
{
    h->used = h->scanned = 0;
    h->head_length = h->body_length = 0;
    h->state = HTTP_MORE;
    h->method = HTTP_OTHER;
    h->path = h->query = h->body = "";
    h->password = 0;
}

static int lower(int c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static int same_word(const char *a, const char *b)     /* b in lower case */
{
    while (*a && lower((uint8_t)*a) == *b)
        a++, b++;
    return !*a && !*b;
}

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

/* the next line of the head, ended by a 0 instead of its LF or CR LF; 0 at the empty line */
static char *next_line(char **at)
{
    char *line = *at, *p = line;

    while (*p != '\n')
        p++;
    *at = p + 1;
    if (p > line && p[-1] == '\r')
        p--;
    *p = 0;
    return p == line ? 0 : line;
}

static int request_line(http_t *h, char *line)
{
    char *p = line, *target, *version;

    while (*p && *p != ' ')
        p++;
    if (!*p || p == line)
        return HTTP_BAD;
    *p++ = 0;
    target = p;
    while (*p && *p != ' ')
        p++;
    if (!*p || *target != '/')
        return HTTP_BAD;
    *p++ = 0;
    version = p;
    if (!equal(version, "HTTP/1.1") && !equal(version, "HTTP/1.0"))
        return HTTP_BAD;

    h->method = equal(line, "GET") ? HTTP_GET : equal(line, "PUT") ? HTTP_PUT : equal(line, "POST") ? HTTP_POST :
                equal(line, "DELETE") ? HTTP_DELETE : HTTP_OTHER;
    h->path = target;
    for (p = target; *p; p++) {
        if (*p == '\t' || (uint8_t)*p >= 0x80 || *p == '#')
            return HTTP_BAD;
        if (*p == '?') {
            *p = 0;
            h->query = p + 1;
            break;
        }
    }
    return HTTP_DONE;
}

/* the head is whole, in buf: take it apart */
static int parse(http_t *h)
{
    char *at = h->buf, *line;
    int lengths = 0;

    for (uint32_t i = 0; i < h->head_length; i++) {
        uint8_t c = (uint8_t)h->buf[i];
        if (c == '\r' && h->buf[i + 1] != '\n')
            return HTTP_BAD;
        if ((c < 32 && c != '\r' && c != '\n' && c != '\t') || c == 127)
            return HTTP_BAD;
    }
    line = next_line(&at);
    if (!line || request_line(h, line) != HTTP_DONE)
        return HTTP_BAD;

    while ((line = next_line(&at)) != 0) {
        char *colon = line, *value, *end;

        while (*colon && *colon != ':' && *colon != ' ' && *colon != '\t')
            colon++;
        if (*colon != ':' || colon == line)
            return HTTP_BAD;
        *colon = 0;
        value = colon + 1;
        while (*value == ' ' || *value == '\t')
            value++;
        for (end = value; *end; end++)
            ;
        while (end > value && (end[-1] == ' ' || end[-1] == '\t'))
            *--end = 0;

        if (same_word(line, "x-password")) {
            if (h->password)
                return HTTP_BAD;
            h->password = value;
        } else if (same_word(line, "content-length")) {
            uint32_t n = 0;
            if (lengths++ || !*value)
                return HTTP_BAD;
            for (; *value; value++) {
                if (*value < '0' || *value > '9')
                    return HTTP_BAD;
                n = n * 10 + (uint32_t)(*value - '0');
                if (n > HTTP_BODY_MAX)
                    return HTTP_BAD;
            }
            h->body_length = n;
        } else if (same_word(line, "transfer-encoding")) {
            return HTTP_UNSUPPORTED;
        }
    }
    return HTTP_DONE;
}

int http_feed(http_t *h, const void *data, uint32_t length)
{
    const char *from = data;

    while (length && h->state == HTTP_MORE) {
        if (!h->head_length) {
            h->buf[h->used++] = *from++;
            length--;
            /* the empty line that ends the head: LF LF, or LF CR LF */
            uint32_t n = h->used;
            if (h->buf[n - 1] == '\n' && ((n >= 2 && h->buf[n - 2] == '\n') ||
                                          (n >= 3 && h->buf[n - 2] == '\r' && h->buf[n - 3] == '\n'))) {
                h->head_length = n;
                h->buf[n] = 0;
                int r = parse(h);
                if (r != HTTP_DONE) {
                    h->state = r;
                    break;
                }
                h->body = h->buf + n;
            } else if (n >= HTTP_HEAD_MAX) {
                h->state = HTTP_BAD;
                break;
            }
        } else if (h->used < h->head_length + h->body_length) {
            h->buf[h->used++] = *from++;
            length--;
        }
        if (h->head_length && h->used == h->head_length + h->body_length) {
            h->buf[h->used] = 0;
            h->state = HTTP_DONE;
        }
    }
    return h->state;
}

static int hex(int c)
{
    return c >= '0' && c <= '9' ? c - '0' : lower(c) >= 'a' && lower(c) <= 'f' ? lower(c) - 'a' + 10 : -1;
}

int http_decode(const char *from, uint32_t length, char *out, uint32_t room)
{
    uint32_t n = 0;

    for (uint32_t i = 0; i < length; i++) {
        int c = (uint8_t)from[i];
        if (c == '%') {
            int a = i + 2 < length ? hex((uint8_t)from[i + 1]) : -1;
            int b = a >= 0 ? hex((uint8_t)from[i + 2]) : -1;
            if (b < 0)
                return -1;
            c = a * 16 + b;
            i += 2;
        }
        if (!c || n + 1 >= room)
            return -1;
        out[n++] = (char)c;
    }
    if (n >= room)
        return -1;
    out[n] = 0;
    return (int)n;
}

int http_query(const char *query, const char *name, char *out, uint32_t room)
{
    while (*query) {
        const char *p = query, *n = name;
        uint32_t length = 0;

        while (*n && *p == *n)
            p++, n++;
        while (query[length] && query[length] != '&')
            length++;
        if (!*n && *p == '=') {
            p++;
            int r = http_decode(p, (uint32_t)(query + length - p), out, room);
            return r < 0 ? -2 : r;
        }
        query += length;
        if (*query == '&')
            query++;
    }
    return -1;
}

int http_locked(http_gate_t *g, uint32_t now_ms)
{
    if (g->locked && now_ms - g->since >= HTTP_LOCK_MS)
        g->locked = g->wrong = 0;
    return g->locked;
}

int http_password(http_gate_t *g, const char *given, const char *wanted, uint32_t now_ms)
{
    uint32_t differ = 0, g_end = 0, w_end = 0;

    if (http_locked(g, now_ms))
        return -1;
    if (!given)
        return 0;                       /* no guess: it does not count */

    /* every place is looked at, whatever came before; past its end a string counts as zeros */
    for (uint32_t i = 0; i <= HTTP_PASSWORD_MAX; i++) {
        uint8_t a = g_end ? 0 : (uint8_t)given[i];
        uint8_t b = w_end ? 0 : (uint8_t)wanted[i];
        g_end |= !a;
        w_end |= !b;
        differ |= (uint32_t)(a ^ b);
    }
    differ |= !g_end | !w_end;          /* longer than any password */

    if (!differ) {
        g->wrong = 0;
        return 1;
    }
    if (++g->wrong >= HTTP_WRONG_MAX) {
        g->locked = 1;
        g->since = now_ms;
    }
    return 0;
}

typedef struct {
    char *at;
    uint32_t room, used;
    int full;
} head_t;

static void add(head_t *t, const char *s)
{
    for (; *s; s++)
        if (t->used + 1 < t->room)
            t->at[t->used++] = *s;
        else
            t->full = 1;
}

static void add_number(head_t *t, uint32_t n)
{
    char digits[11];
    int i = sizeof digits - 1;

    digits[i] = 0;
    do
        digits[--i] = (char)('0' + n % 10);
    while (n /= 10);
    add(t, digits + i);
}

static const char *reason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 409: return "Conflict";
    case 501: return "Not Implemented";
    case 503: return "Service Unavailable";
    default:  return "Error";
    }
}

uint32_t http_head(char *out, uint32_t room, int status, const char *type, uint32_t length, const char *extra)
{
    head_t t = { out, room, 0, 0 };

    add(&t, "HTTP/1.1 ");
    add_number(&t, (uint32_t)status);
    add(&t, " ");
    add(&t, reason(status));
    add(&t, "\r\nContent-Type: ");
    add(&t, type);
    add(&t, "\r\nContent-Length: ");
    add_number(&t, length);
    add(&t, "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n");
    if (extra)
        add(&t, extra);
    add(&t, "\r\n");
    if (t.full || !room)
        return 0;
    out[t.used] = 0;
    return t.used;
}
