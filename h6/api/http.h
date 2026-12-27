/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The small part of HTTP/1.1 the network API needs: see http.c
 */
#ifndef HTTP_H
#define HTTP_H

#include <stdint.h>

#include "../access_h6.h"

#define HTTP_HEAD_MAX       2048        /* request line and headers, with the empty line */
#define HTTP_BODY_MAX       4096
#define HTTP_PASSWORD_MAX   64          /* bytes of a password */
#define HTTP_WRONG_MAX      5           /* wrong passwords before the lock */
#define HTTP_LOCK_MS        60000u

enum { HTTP_MORE, HTTP_DONE, HTTP_BAD, HTTP_UNSUPPORTED };
enum { HTTP_GET, HTTP_PUT, HTTP_POST, HTTP_DELETE, HTTP_OTHER };

typedef struct {
    char buf[HTTP_HEAD_MAX + HTTP_BODY_MAX + 1];
    uint32_t used, scanned;
    uint32_t head_length, body_length;
    int state;                          /* HTTP_* */

    /* once state is HTTP_DONE; strings and body lie in buf */
    int method;
    const char *path;                   /* from the '/', without the query, still percent-encoded */
    const char *query;                  /* after the '?', or "" */
    const char *password;               /* X-Password, or 0 if there was none */
    const char *body;                   /* body_length bytes, and a 0 after them */
} http_t;

void http_start(http_t *h);
/* more bytes of the request, in pieces of any size: the state after them. Bytes past the end of a request are ignored */
int http_feed(http_t *h, const void *data, uint32_t length);

/* percent-decoding of length bytes into out, which gets a 0: the decoded length, or -1 (bad escape, %00, no room) */
int http_decode(const char *from, uint32_t length, char *out, uint32_t room);
/* the value of name= in a query, decoded into out: its length, -1 if it is not there, -2 if it cannot be decoded */
int http_query(const char *query, const char *name, char *out, uint32_t room);

/* the lock on wrong passwords; all zeros to begin with */
typedef struct {
    uint32_t since;
    uint8_t wrong, locked;
} http_gate_t;

/* 1 while everything is to be refused */
int http_locked(http_gate_t *gate, uint32_t now_ms);
/* 1 right, 0 wrong or missing (given 0), -1 locked. The time taken does not depend on where the two differ */
int http_password(http_gate_t *gate, const char *given, h6_password_t *wanted, uint32_t now_ms);

/*
 * The head of an answer, into out: its length, or 0 if it does not fit. extra: more header lines, each ending in CR LF,
 * or 0
 */
uint32_t http_head(char *out, uint32_t room, int status, const char *type, uint32_t length, const char *extra);

#endif
