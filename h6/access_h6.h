/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * baremetal/api.txt: whether the web API and FTP are on, and the password, which is kept as a salted hash only
 */
#ifndef ACCESS_H6_H
#define ACCESS_H6_H

#include <stdint.h>

#define H6_PASSWORD_LEAST   8
#define H6_PASSWORD_MOST    64
#define H6_SALT             16
#define H6_ACCESS_ROUNDS    2000        /* for a new password: about a millisecond on the A1200 */
#define H6_ACCESS_FILE      512         /* enough for h6_access_write() */

typedef struct {
    uint8_t salt[H6_SALT], hash[32];
    uint32_t rounds;                    /* 0: no password */
    uint8_t key_salt[H6_SALT], key_hash[32];    /* a second secret, for a program on a PC: a long random key */
    uint32_t key_rounds;                /* 0: none */
    uint8_t seen[32];                   /* the last one found right, so that it is not worked out again */
    uint8_t have_seen;
} h6_password_t;

typedef struct {
    uint8_t api, ftp, developer, memory_write;
    uint8_t plain;                      /* the file held the password itself: write it back, hashed */
    uint16_t port;
    h6_password_t password;
} h6_access_t;

/*
 * The text of api.txt. salt: for a password found in the clear; 0 is all zeros. Lines: api=on|off (without one: on if there is a password),
 * ftp=on, developer=on, memory-write=on, port=, password-hash=sha256$rounds$salt$hash, password=in the clear,
 * key-hash= in the form of password-hash
 */
void h6_access_parse(h6_access_t *a, const void *text, uint32_t size, const uint8_t salt[H6_SALT]);
/* the file for these settings, at most H6_ACCESS_FILE bytes: its length */
uint32_t h6_access_write(const h6_access_t *a, char *out);
/* 0, or -1: shorter than H6_PASSWORD_LEAST or longer than H6_PASSWORD_MOST */
int h6_password_set(h6_password_t *p, const char *password, const uint8_t salt[H6_SALT]);
/* 1 if this is the password or the key. With neither set nothing is */
int h6_password_right(h6_password_t *p, const char *given);

#endif
