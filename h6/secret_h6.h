/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The Wi-Fi name and passphrase as the stick keeps them, encrypted for one machine: see secret_h6.c
 */
#ifndef SECRET_H6_H
#define SECRET_H6_H

#include <stdint.h>

#define H6_CHIP_ID          16      /* bytes of the H6's chip ID (SID) */
#define H6_WIFI_SSID_MOST   32
#define H6_WIFI_PASS_MOST   63
/* baremetal/wifi.txt, always this size: magic, nonce, the two fields padded to their longest, authentication tag */
#define H6_WIFI_FILE        (8 + 12 + (1 + H6_WIFI_SSID_MOST + 1 + H6_WIFI_PASS_MOST) + 32)

/*
 * out: the file for these two strings (longer ones are cut; either may be empty). fresh: anything that differs from
 * one save to the next, such as the counter
 */
void h6_wifi_seal(const uint8_t chip_id[H6_CHIP_ID], uint64_t fresh, const char *ssid, const char *pass,
                  uint8_t out[H6_WIFI_FILE]);

/* 0, and the two strings; or -1 and both empty: not such a file, damaged, changed, or another machine's */
int h6_wifi_open(const uint8_t chip_id[H6_CHIP_ID], const uint8_t *file, uint32_t size,
                 char ssid[H6_WIFI_SSID_MOST + 1], char pass[H6_WIFI_PASS_MOST + 1]);

/* the primitives, here for their tests */
typedef struct {
    uint32_t h[8];
    uint64_t size;
    uint8_t block[64];
} h6_sha256_t;

void h6_sha256_init(h6_sha256_t *s);
void h6_sha256_add(h6_sha256_t *s, const void *data, uint32_t size);
void h6_sha256_done(h6_sha256_t *s, uint8_t out[32]);

/* HMAC-SHA256 of the parts one after another (RFC 2104); a part of size 0 adds nothing */
typedef struct {
    const void *data;
    uint32_t size;
} h6_part_t;

void h6_hmac_sha256(const void *key, uint32_t key_size, const h6_part_t *parts, int count, uint8_t out[32]);

/* ChaCha20 (RFC 8439): data is encrypted, or decrypted, in place */
void h6_chacha20(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter, uint8_t *data, uint32_t size);

#endif
