/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * trapdoor/config/network.txt, the network settings of trapdoor and BareMetal1200 alike: this file and access_h6.c are
 * the same in both. The password is kept as a salted hash only. What one of them does not use it still keeps when it
 * writes the file: developer= and memory-write= are BareMetal1200's, and so is use=
 */
#ifndef ACCESS_H6_H
#define ACCESS_H6_H

#include <stdint.h>

#define H6_PASSWORD_LEAST   8
#define H6_PASSWORD_MOST    64
#define H6_SALT             16
#define H6_ACCESS_ROUNDS    2000        /* for a new password: about a millisecond on the A1200 */
#define H6_HOST_MOST        31
#define H6_NTP_MOST         40
#define H6_ZONE_LEAST       (-12 * 60)
#define H6_ZONE_MOST        (14 * 60)
#define H6_ACCESS_FILE      768         /* enough for h6_access_write() */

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
    uint8_t manual;                     /* the address below, and not one from the router */
    uint32_t ip, mask, gateway, dns;    /* 0: none. Kept while automatic, for another time */
    char ntp[H6_NTP_MOST + 1];          /* the time server: "" the usual one, "-" none */
    int16_t zone;                       /* minutes east of UTC */
    char host[H6_HOST_MOST + 1];        /* its name on the network; "": a1200 */
    uint8_t use;                        /* 1 the cable, 2 Wi-Fi; 0: neither has been picked */
    h6_password_t password;
} h6_access_t;

/*
 * The text of the file. salt: for a password found in the clear; 0 is all zeros. Lines: api=on|off (without one: off),
 * ftp=on, developer=on, memory-write=on, port=, password-hash=sha256$rounds$salt$hash, password=in the clear,
 * key-hash= in the form of password-hash, address=manual, ip=, netmask=, gateway=, dns=,
 * ntp=name|off, utc=-05:00, hostname=, use=ethernet|wifi
 */
void h6_access_parse(h6_access_t *a, const void *text, uint32_t size, const uint8_t salt[H6_SALT]);
/* "192.168.1.40", n characters: 0 and the number, or -1 */
int h6_address_parse(const char *text, uint32_t n, uint32_t *address);
/* the other way, at most 16 bytes with the 0: the end of it */
char *h6_address_text(char *out, uint32_t address);
/* a name for the machine: 1 if it can be one */
int h6_host_ok(const char *text, uint32_t n);
/* a name or address for ntp: 1 if it can be one */
int h6_server_ok(const char *text, uint32_t n);
/* "-05:00", 7 bytes with the 0: the end of it */
char *h6_zone_text(char *out, int minutes);
/* the file for these settings, at most H6_ACCESS_FILE bytes: its length */
uint32_t h6_access_write(const h6_access_t *a, char *out);
/* 0, or -1: shorter than H6_PASSWORD_LEAST or longer than H6_PASSWORD_MOST */
int h6_password_set(h6_password_t *p, const char *password, const uint8_t salt[H6_SALT]);
/* 1 if this is the password or the key. With neither set nothing is */
int h6_password_right(h6_password_t *p, const char *given);

#endif
