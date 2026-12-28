/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * See wifi_crypto_h6.h. Written for this; the checks in wifitest/ are the published ones.
 */
#include "wifi_crypto_h6.h"

static void put(uint8_t *to, const uint8_t *from, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        to[i] = from[i];
}

/* ---- SHA-1 -------------------------------------------------------------------------------------------------------- */

typedef struct {
    uint32_t h[5], length;
    uint8_t block[64];
} sha1_t;

#define ROL(x, n)   (((x) << (n)) | ((x) >> (32 - (n))))

static void sha1_block(sha1_t *s)
{
    uint32_t w[80], a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];

    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)s->block[4 * i] << 24 | (uint32_t)s->block[4 * i + 1] << 16 |
               (uint32_t)s->block[4 * i + 2] << 8 | s->block[4 * i + 3];
    for (int i = 16; i < 80; i++)
        w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    for (int i = 0; i < 80; i++) {
        uint32_t f = i < 20 ? ((b & c) | (~b & d)) + 0x5a827999u : i < 40 ? (b ^ c ^ d) + 0x6ed9eba1u :
                     i < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8f1bbcdcu : (b ^ c ^ d) + 0xca62c1d6u;
        uint32_t t = ROL(a, 5) + f + e + w[i];
        e = d, d = c, c = ROL(b, 30), b = a, a = t;
    }
    s->h[0] += a, s->h[1] += b, s->h[2] += c, s->h[3] += d, s->h[4] += e;
}

static void sha1_start(sha1_t *s)
{
    s->h[0] = 0x67452301u, s->h[1] = 0xefcdab89u, s->h[2] = 0x98badcfeu, s->h[3] = 0x10325476u, s->h[4] = 0xc3d2e1f0u;
    s->length = 0;
}

static void sha1_add(sha1_t *s, const uint8_t *p, uint32_t n)
{
    while (n--) {
        s->block[s->length++ & 63] = *p++;
        if (!(s->length & 63))
            sha1_block(s);
    }
}

static void sha1_end(sha1_t *s, uint8_t out[20])
{
    uint64_t bits = (uint64_t)s->length * 8;
    uint8_t pad = 0x80, tail[8];

    sha1_add(s, &pad, 1);
    pad = 0;
    while ((s->length & 63) != 56)
        sha1_add(s, &pad, 1);
    for (int i = 0; i < 8; i++)
        tail[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha1_add(s, tail, 8);
    for (int i = 0; i < 20; i++)
        out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}

void h6_sha1(const uint8_t *data, uint32_t length, uint8_t out[20])
{
    sha1_t s;
    sha1_start(&s);
    sha1_add(&s, data, length);
    sha1_end(&s, out);
}

/* the two halves of HMAC started with the key, to be used again and again */
static void hmac_key(sha1_t *inner, sha1_t *outer, const uint8_t *key, uint32_t n)
{
    uint8_t pad[64];

    for (int k = 0; k < 2; k++) {
        sha1_t *s = k ? outer : inner;
        for (uint32_t i = 0; i < 64; i++)
            pad[i] = (uint8_t)((i < n ? key[i] : 0) ^ (k ? 0x5c : 0x36));
        sha1_start(s);
        sha1_add(s, pad, 64);
    }
}

static void hmac_of(const sha1_t *inner, const sha1_t *outer, const uint8_t *a, uint32_t an, const uint8_t *b,
                    uint32_t bn, uint8_t out[20])
{
    sha1_t s = *inner;

    sha1_add(&s, a, an);
    sha1_add(&s, b, bn);
    sha1_end(&s, out);
    s = *outer;
    sha1_add(&s, out, 20);
    sha1_end(&s, out);
}

void h6_hmac_sha1(const uint8_t *key, uint32_t key_length, const uint8_t *a, uint32_t a_length, const uint8_t *b,
                  uint32_t b_length, uint8_t out[20])
{
    sha1_t inner, outer;

    hmac_key(&inner, &outer, key, key_length);
    hmac_of(&inner, &outer, a, a_length, b, b_length, out);
}

void h6_wpa_psk(const char *passphrase, const uint8_t *ssid, uint32_t ssid_length, uint8_t psk[32])
{
    sha1_t inner, outer;
    uint32_t n = 0;

    while (n < 64 && passphrase[n])
        n++;
    hmac_key(&inner, &outer, (const uint8_t *)passphrase, n);
    for (uint32_t block = 1, done = 0; done < 32; block++) {
        uint8_t count[4] = { 0, 0, 0, (uint8_t)block }, u[20], t[20];

        hmac_of(&inner, &outer, ssid, ssid_length, count, 4, u);
        put(t, u, 20);
        for (int i = 1; i < 4096; i++) {
            hmac_of(&inner, &outer, u, 20, u, 0, u);
            for (int k = 0; k < 20; k++)
                t[k] ^= u[k];
        }
        for (int k = 0; k < 20 && done < 32; k++)
            psk[done++] = t[k];
    }
}

void h6_wpa_prf(const uint8_t key[32], const char *label, const uint8_t *data, uint32_t data_length, uint8_t *out,
                uint32_t length)
{
    uint8_t text[160], digest[20];
    uint32_t n = 0;

    while (label[n] && n < 40) {
        text[n] = (uint8_t)label[n];
        n++;
    }
    text[n++] = 0;
    put(text + n, data, data_length);
    n += data_length;
    for (uint8_t i = 0; length; i++) {
        h6_hmac_sha1(key, 32, text, n, &i, 1, digest);
        uint32_t take = length < 20 ? length : 20;
        put(out, digest, take);
        out += take;
        length -= take;
    }
}

/* ---- AES-128 ------------------------------------------------------------------------------------------------------ */

static const uint8_t sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16 };

static uint8_t twice(uint8_t x)
{
    return (uint8_t)((x << 1) ^ (x & 0x80 ? 0x1b : 0));
}

void h6_aes_key(h6_aes_t *aes, const uint8_t key[16])
{
    uint8_t *w = aes->round, rcon = 1;

    put(w, key, 16);
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4];
        put(t, w + i - 4, 4);
        if (!(i & 15)) {
            uint8_t first = t[0];
            t[0] = (uint8_t)(sbox[t[1]] ^ rcon);
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[first];
            rcon = twice(rcon);
        }
        for (int k = 0; k < 4; k++)
            w[i + k] = (uint8_t)(w[i - 16 + k] ^ t[k]);
    }
}

static void mix_columns(uint8_t s[16])
{
    for (int c = 0; c < 16; c += 4) {
        uint8_t a = s[c], b = s[c + 1], d = s[c + 2], e = s[c + 3], all = (uint8_t)(a ^ b ^ d ^ e);
        s[c] ^= (uint8_t)(all ^ twice((uint8_t)(a ^ b)));
        s[c + 1] ^= (uint8_t)(all ^ twice((uint8_t)(b ^ d)));
        s[c + 2] ^= (uint8_t)(all ^ twice((uint8_t)(d ^ e)));
        s[c + 3] ^= (uint8_t)(all ^ twice((uint8_t)(e ^ a)));
    }
}

void h6_aes_encrypt(const h6_aes_t *aes, const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16], t[16];

    for (int i = 0; i < 16; i++)
        s[i] = in[i] ^ aes->round[i];
    for (int round = 1; round <= 10; round++) {
        for (int i = 0; i < 16; i++)
            t[i] = sbox[s[(i + 4 * (i & 3)) & 15]];     /* substituted, and row r turned left by r */
        if (round < 10)
            mix_columns(t);
        for (int i = 0; i < 16; i++)
            s[i] = t[i] ^ aes->round[16 * round + i];
    }
    put(out, s, 16);
}

/* only for unwrapping the handshake's few blocks, so the inverse box is searched rather than kept */
void h6_aes_decrypt(const h6_aes_t *aes, const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16], t[16];

    for (int i = 0; i < 16; i++)
        s[i] = in[i] ^ aes->round[160 + i];
    for (int round = 9; round >= 0; round--) {
        for (int i = 0; i < 16; i++) {
            int x = 0;
            while (sbox[x] != s[(i - 4 * (i & 3)) & 15])
                x++;
            t[i] = (uint8_t)(x ^ aes->round[16 * round + i]);
        }
        if (round)
            for (int c = 0; c < 16; c += 4) {
                uint8_t u = twice(twice((uint8_t)(t[c] ^ t[c + 2]))), v = twice(twice((uint8_t)(t[c + 1] ^ t[c + 3])));
                t[c] ^= u, t[c + 2] ^= u, t[c + 1] ^= v, t[c + 3] ^= v;
            }
        if (round)
            mix_columns(t);
        put(s, t, 16);
    }
    put(out, s, 16);
}

int h6_aes_unwrap(const uint8_t key[16], const uint8_t *in, uint32_t length, uint8_t *out)
{
    h6_aes_t aes;
    uint8_t a[8], b[16];
    uint32_t n = length / 8 - 1;

    if (length < 24 || length % 8)
        return -1;
    h6_aes_key(&aes, key);
    put(a, in, 8);
    put(out, in + 8, length - 8);
    for (int j = 5; j >= 0; j--)
        for (uint32_t i = n; i >= 1; i--) {
            uint32_t t = n * (uint32_t)j + i;
            put(b, a, 8);
            for (int k = 0; k < 4; k++)
                b[7 - k] ^= (uint8_t)(t >> (8 * k));
            put(b + 8, out + 8 * (i - 1), 8);
            h6_aes_decrypt(&aes, b, b);
            put(a, b, 8);
            put(out + 8 * (i - 1), b + 8, 8);
        }
    for (int k = 0; k < 8; k++)
        if (a[k] != 0xa6)
            return -1;
    return 0;
}

/* ---- CCM ---------------------------------------------------------------------------------------------------------- */

/* the check: CBC-MAC over the nonce and length, the extra data and the text */
static void ccm_mac(const h6_aes_t *aes, const uint8_t nonce[13], const uint8_t *aad, uint32_t an, const uint8_t *text,
                    uint32_t n, uint8_t mac[16])
{
    uint32_t at = 2;

    mac[0] = 0x59;                              /* extra data, an 8 byte check, a 2 byte length */
    put(mac + 1, nonce, 13);
    mac[14] = (uint8_t)(n >> 8);
    mac[15] = (uint8_t)n;
    h6_aes_encrypt(aes, mac, mac);
    mac[0] ^= (uint8_t)(an >> 8);
    mac[1] ^= (uint8_t)an;
    for (uint32_t i = 0; i < an; i++) {
        mac[at++] ^= aad[i];
        if (at == 16) {
            h6_aes_encrypt(aes, mac, mac);
            at = 0;
        }
    }
    if (at)
        h6_aes_encrypt(aes, mac, mac);
    for (uint32_t i = 0; i < n; i += 16) {
        for (uint32_t k = 0; k < 16 && i + k < n; k++)
            mac[k] ^= text[i + k];
        h6_aes_encrypt(aes, mac, mac);
    }
}

/* the text, and the check, turned with counter blocks: block 0 is the check's */
static void ccm_turn(const h6_aes_t *aes, const uint8_t nonce[13], const uint8_t *in, uint32_t n, uint8_t *out,
                     uint8_t check[8])
{
    uint8_t counter[16], pad[16];

    counter[0] = 1;
    put(counter + 1, nonce, 13);
    for (uint32_t block = 0; block <= (n + 15) / 16; block++) {
        counter[14] = (uint8_t)(block >> 8);
        counter[15] = (uint8_t)block;
        h6_aes_encrypt(aes, counter, pad);
        if (!block) {
            for (int k = 0; k < 8; k++)
                check[k] ^= pad[k];
        } else {
            uint32_t at = 16 * (block - 1);
            for (uint32_t k = 0; k < 16 && at + k < n; k++)
                out[at + k] = in[at + k] ^ pad[k];
        }
    }
}

void h6_ccm_encrypt(const h6_aes_t *aes, const uint8_t nonce[13], const uint8_t *aad, uint32_t aad_length,
                    const uint8_t *in, uint32_t length, uint8_t *out)
{
    uint8_t mac[16];

    ccm_mac(aes, nonce, aad, aad_length, in, length, mac);
    ccm_turn(aes, nonce, in, length, out, mac);
    put(out + length, mac, 8);
}

int h6_ccm_decrypt(const h6_aes_t *aes, const uint8_t nonce[13], const uint8_t *aad, uint32_t aad_length,
                   const uint8_t *in, uint32_t length, uint8_t *out)
{
    uint8_t mac[16], check[8], differ = 0;

    put(check, in + length, 8);
    ccm_turn(aes, nonce, in, length, out, check);
    ccm_mac(aes, nonce, aad, aad_length, out, length, mac);
    for (int k = 0; k < 8; k++)
        differ |= (uint8_t)(mac[k] ^ check[k]);
    return differ ? -1 : 0;
}
