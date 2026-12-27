/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The Wi-Fi settings on the stick, encrypted and authenticated with a key made from the H6's chip ID: SHA-256
 * (FIPS 180-4), HMAC (RFC 2104) and ChaCha20 (RFC 8439), encrypt then MAC. It keeps the passphrase from whoever finds
 * the stick. It does not keep it from whoever has the machine or its chip ID too: the source is public.
 *
 * The file: "BMWIFI1\n", a 12 byte nonce, the ciphertext, and the HMAC of all before it. In the plaintext each string is
 * a length byte and room for the longest, so the file's size says nothing about them.
 *
 * Bytes are read and written one at a time, so that the big-endian machine and a PC agree. Tested by secrettest/
 */

#include <stdint.h>

#include "secret_h6.h"

#define MAGIC       "BMWIFI1\n"
#define PLAIN       (1 + H6_WIFI_SSID_MOST + 1 + H6_WIFI_PASS_MOST)
#define AT_NONCE    8
#define AT_DATA     20
#define AT_TAG      (AT_DATA + PLAIN)

/* ---- SHA-256 ---- */

static const uint32_t k256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

static uint32_t ror(uint32_t x, int n) { return x >> n | x << (32 - n); }

static void compress(uint32_t h[8], const uint8_t block[64])
{
    uint32_t w[64], v[8];

    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)block[4 * i] << 24 | (uint32_t)block[4 * i + 1] << 16 | (uint32_t)block[4 * i + 2] << 8 |
               block[4 * i + 3];
    for (int i = 16; i < 64; i++)
        w[i] = w[i - 16] + w[i - 7] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) +
               (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
    for (int i = 0; i < 8; i++)
        v[i] = h[i];
    for (int i = 0; i < 64; i++) {
        uint32_t a = v[0], e = v[4];
        uint32_t t1 = v[7] + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & v[5]) ^ (~e & v[6])) + k256[i] + w[i];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & v[1]) ^ (a & v[2]) ^ (v[1] & v[2]));
        for (int j = 7; j > 0; j--)
            v[j] = v[j - 1];
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++)
        h[i] += v[i];
}

void h6_sha256_init(h6_sha256_t *s)
{
    static const uint32_t start[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
    };

    for (int i = 0; i < 8; i++)
        s->h[i] = start[i];
    s->size = 0;
}

void h6_sha256_add(h6_sha256_t *s, const void *data, uint32_t size)
{
    const uint8_t *p = data;

    while (size--) {
        s->block[s->size++ & 63] = *p++;
        if (!(s->size & 63))
            compress(s->h, s->block);
    }
}

void h6_sha256_done(h6_sha256_t *s, uint8_t out[32])
{
    uint64_t bits = s->size * 8;
    uint8_t pad = 0x80, length[8];

    h6_sha256_add(s, &pad, 1);
    pad = 0;
    while ((s->size & 63) != 56)
        h6_sha256_add(s, &pad, 1);
    for (int i = 0; i < 8; i++)
        length[i] = (uint8_t)(bits >> (56 - 8 * i));
    h6_sha256_add(s, length, 8);
    for (int i = 0; i < 32; i++)
        out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}

/* ---- HMAC ---- */

void h6_hmac_sha256(const void *key, uint32_t key_size, const h6_part_t *parts, int count, uint8_t out[32])
{
    h6_sha256_t s;
    uint8_t k[64], pad[64], inner[32];

    for (int i = 0; i < 64; i++)
        k[i] = 0;
    if (key_size > 64) {
        h6_sha256_init(&s);
        h6_sha256_add(&s, key, key_size);
        h6_sha256_done(&s, k);
    } else {
        for (uint32_t i = 0; i < key_size; i++)
            k[i] = ((const uint8_t *)key)[i];
    }
    for (int i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x36;
    h6_sha256_init(&s);
    h6_sha256_add(&s, pad, 64);
    for (int i = 0; i < count; i++)
        h6_sha256_add(&s, parts[i].data, parts[i].size);
    h6_sha256_done(&s, inner);
    for (int i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x5c;
    h6_sha256_init(&s);
    h6_sha256_add(&s, pad, 64);
    h6_sha256_add(&s, inner, 32);
    h6_sha256_done(&s, out);
}

/* ---- ChaCha20 ---- */

static uint32_t little(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t rol(uint32_t x, int n) { return x << n | x >> (32 - n); }

static void quarter(uint32_t x[16], int a, int b, int c, int d)
{
    x[a] += x[b];
    x[d] = rol(x[d] ^ x[a], 16);
    x[c] += x[d];
    x[b] = rol(x[b] ^ x[c], 12);
    x[a] += x[b];
    x[d] = rol(x[d] ^ x[a], 8);
    x[c] += x[d];
    x[b] = rol(x[b] ^ x[c], 7);
}

void h6_chacha20(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter, uint8_t *data, uint32_t size)
{
    uint32_t in[16] = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574 }, x[16];

    for (int i = 0; i < 8; i++)
        in[4 + i] = little(key + 4 * i);
    for (int i = 0; i < 3; i++)
        in[13 + i] = little(nonce + 4 * i);
    for (uint32_t at = 0; at < size; counter++) {
        in[12] = counter;
        for (int i = 0; i < 16; i++)
            x[i] = in[i];
        for (int i = 0; i < 10; i++) {
            quarter(x, 0, 4, 8, 12);
            quarter(x, 1, 5, 9, 13);
            quarter(x, 2, 6, 10, 14);
            quarter(x, 3, 7, 11, 15);
            quarter(x, 0, 5, 10, 15);
            quarter(x, 1, 6, 11, 12);
            quarter(x, 2, 7, 8, 13);
            quarter(x, 3, 4, 9, 14);
        }
        for (int i = 0; i < 16; i++)
            x[i] += in[i];
        for (int i = 0; i < 64 && at < size; i++, at++)
            data[at] ^= (uint8_t)(x[i / 4] >> (8 * (i % 4)));
    }
}

/* ---- the file ---- */

/* two keys from the chip ID, one to encrypt and one to authenticate: HMAC of a fixed label for each use */
static void keys(const uint8_t chip_id[H6_CHIP_ID], uint8_t encrypt[32], uint8_t authenticate[32])
{
    static const char one[] = "BareMetal1200 wifi.txt 1 encrypt", two[] = "BareMetal1200 wifi.txt 1 authenticate";
    h6_part_t label = { one, sizeof one - 1 };

    h6_hmac_sha256(chip_id, H6_CHIP_ID, &label, 1, encrypt);
    label = (h6_part_t){ two, sizeof two - 1 };
    h6_hmac_sha256(chip_id, H6_CHIP_ID, &label, 1, authenticate);
}

static void put_field(uint8_t *to, const char *from, int most)
{
    int n = 0;

    for (; n < most && from[n]; n++)
        to[1 + n] = (uint8_t)from[n];
    to[0] = (uint8_t)n;
    for (; n < most; n++)
        to[1 + n] = 0;
}

void h6_wifi_seal(const uint8_t chip_id[H6_CHIP_ID], uint64_t fresh, const char *ssid, const char *pass,
                  uint8_t out[H6_WIFI_FILE])
{
    uint8_t encrypt[32], authenticate[32], seed[8], nonce[32];

    keys(chip_id, encrypt, authenticate);
    for (int i = 0; i < 8; i++) {
        out[i] = (uint8_t)MAGIC[i];
        seed[i] = (uint8_t)(fresh >> (8 * i));
    }
    put_field(out + AT_DATA, ssid, H6_WIFI_SSID_MOST);
    put_field(out + AT_DATA + 1 + H6_WIFI_SSID_MOST, pass, H6_WIFI_PASS_MOST);
    /* the nonce hangs on the plaintext too, so that a counter that repeats cannot give two texts the same one */
    const h6_part_t from[] = { { "nonce", 5 }, { seed, 8 }, { out + AT_DATA, PLAIN } };
    h6_hmac_sha256(authenticate, 32, from, 3, nonce);
    for (int i = 0; i < 12; i++)
        out[AT_NONCE + i] = nonce[i];
    h6_chacha20(encrypt, out + AT_NONCE, 1, out + AT_DATA, PLAIN);
    const h6_part_t all = { out, AT_TAG };
    h6_hmac_sha256(authenticate, 32, &all, 1, out + AT_TAG);
}

int h6_wifi_open(const uint8_t chip_id[H6_CHIP_ID], const uint8_t *file, uint32_t size,
                 char ssid[H6_WIFI_SSID_MOST + 1], char pass[H6_WIFI_PASS_MOST + 1])
{
    uint8_t encrypt[32], authenticate[32], tag[32], plain[PLAIN], differs = 0;

    ssid[0] = pass[0] = 0;
    if (size != H6_WIFI_FILE)
        return -1;
    for (int i = 0; i < 8; i++)
        differs |= (uint8_t)(file[i] ^ (uint8_t)MAGIC[i]);
    if (differs)
        return -1;
    keys(chip_id, encrypt, authenticate);
    const h6_part_t all = { file, AT_TAG };
    h6_hmac_sha256(authenticate, 32, &all, 1, tag);
    for (int i = 0; i < 32; i++)
        differs |= (uint8_t)(tag[i] ^ file[AT_TAG + i]);        /* all of it, however early it differs */
    if (differs)
        return -1;
    for (int i = 0; i < PLAIN; i++)
        plain[i] = file[AT_DATA + i];
    h6_chacha20(encrypt, file + AT_NONCE, 1, plain, PLAIN);
    int s = plain[0], p = plain[1 + H6_WIFI_SSID_MOST];
    if (s > H6_WIFI_SSID_MOST || p > H6_WIFI_PASS_MOST)
        return -1;
    for (int i = 0; i < s; i++)
        ssid[i] = (char)plain[1 + i];
    ssid[s] = 0;
    for (int i = 0; i < p; i++)
        pass[i] = (char)plain[2 + H6_WIFI_SSID_MOST + i];
    pass[p] = 0;
    return 0;
}
