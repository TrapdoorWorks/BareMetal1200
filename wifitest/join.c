/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * h6/wifi_crypto_h6.c against the published examples, and h6/wifi_sta_h6.c against a pretend access point: joining,
 * the keys, frames both ways, a new group key, repeats, damage and a wrong passphrase.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wifi_sta_h6.h"

static int checks, failures;

#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static void hex(const char *s, uint8_t *out)
{
    for (unsigned v; sscanf(s, "%2x", &v) == 1; s += 2)
        *out++ = (uint8_t)v;
}

static int is(const uint8_t *got, const char *want)
{
    uint8_t w[64];
    hex(want, w);
    return !memcmp(got, w, strlen(want) / 2);
}

static void published(void)
{
    uint8_t out[64], key[32], in[32], nonce[13], aad[32], text[64];
    h6_aes_t aes;

    h6_sha1((const uint8_t *)"abc", 3, out);
    CHECK(is(out, "a9993e364706816aba3e25717850c26c9cd0d89d"));
    h6_wpa_psk("password", (const uint8_t *)"IEEE", 4, out);                /* IEEE 802.11i, annex H */
    CHECK(is(out, "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e"));
    h6_wpa_psk("ThisIsAPassword", (const uint8_t *)"ThisIsASSID", 11, out);
    CHECK(is(out, "0dc0d6eb90555ed6419756b9a15ec3e3209b63df707dd508d14581f8982721af"));

    hex("000102030405060708090a0b0c0d0e0f", key);                            /* FIPS 197 */
    hex("00112233445566778899aabbccddeeff", in);
    h6_aes_key(&aes, key);
    h6_aes_encrypt(&aes, in, out);
    CHECK(is(out, "69c4e0d86a7b0430d8cdb78070b4c55a"));
    h6_aes_decrypt(&aes, out, text);
    CHECK(!memcmp(text, in, 16));
    hex("1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5", in);              /* RFC 3394 */
    CHECK(!h6_aes_unwrap(key, in, 24, out) && is(out, "00112233445566778899aabbccddeeff"));
    in[3] ^= 1;
    CHECK(h6_aes_unwrap(key, in, 24, out) == -1);

    /* IEEE 802.11's CCMP example */
    hex("c97c1f67ce371185514a8a19f2bdd52f", key);
    hex("005030f1844408b5039776e70c", nonce);
    hex("08400fd2e128a57c5030f1844408abaea5b8fcba0000", aad);
    hex("f8ba1a55d02f85ae967bb62fb6cda8eb7e78a050", in);
    h6_aes_key(&aes, key);
    h6_ccm_encrypt(&aes, nonce, aad, 22, in, 20, out);
    CHECK(is(out, "f3d0a2fe9a3dbf2342a643e43246e80c3c04d0197845ce0b16f97623"));
    CHECK(!h6_ccm_decrypt(&aes, nonce, aad, 22, out, 20, text) && !memcmp(text, in, 20));
    out[5] ^= 1;
    CHECK(h6_ccm_decrypt(&aes, nonce, aad, 22, out, 20, text) == -1);
}

/* ---- the access point --------------------------------------------------------------------------------------------- */

static const uint8_t AP[6] = { 0x02, 0, 0, 0, 0, 0x0a }, STA[6] = { 0x02, 0, 0, 0, 0, 0x55 };
static const uint8_t OTHER[6] = { 0x02, 0, 0, 0, 0, 0x99 };

static uint8_t tk[16];                   /* the key in use, while ptk may already be the next */
static uint8_t pmk[32], ptk[48], gtk[16], anonce[32], sent[H6_STA_FRAME_MOST];
static int sent_length, sends, gtk_id = 1;
static uint64_t ap_number = 1, group_number = 1, replay = 1;
static h6_sta_t sta;
static uint8_t ether[1600];

static void sends_frame(void *ctx, const uint8_t *frame, int length, int kind)
{
    (void)ctx;
    (void)kind;
    memcpy(sent, frame, (size_t)length);
    sent_length = length;
    sends++;
}

/* a frame from the access point; to is address 1, third address 3 */
static int give(uint8_t type, uint8_t flags, const uint8_t *to, const uint8_t *third, const uint8_t *body, int n)
{
    uint8_t *f = calloc(1, (size_t)(24 + n));       /* its own size, so that reading past it shows */
    f[0] = type;
    f[1] = flags;
    memcpy(f + 4, to, 6);
    memcpy(f + 10, AP, 6);
    memcpy(f + 16, third, 6);
    memcpy(f + 24, body, (size_t)n);
    int got = h6_sta_receive(&sta, f, 24 + n, ether, sizeof ether);
    free(f);
    return got;
}

/* CCMP's nonce and checked header, for a data frame without QoS */
static void parts(const uint8_t *f, uint64_t number, uint8_t *nonce, uint8_t *aad)
{
    nonce[0] = 0;
    memcpy(nonce + 1, f + 10, 6);
    for (int i = 0; i < 6; i++)
        nonce[7 + i] = (uint8_t)(number >> (40 - 8 * i));
    aad[0] = f[0] & 0x8f;
    aad[1] = (uint8_t)((f[1] & 0xc7) | 0x40);
    memcpy(aad + 2, f + 4, 18);
    aad[20] = aad[21] = 0;
}

/* data from the access point, encrypted with key (0: not) */
static int data(const uint8_t *to, uint16_t type, const uint8_t *payload, int n, const uint8_t *key, int id,
                uint64_t number)
{
    uint8_t f[24], body[1700], nonce[13], aad[22], *p = body + (key ? 8 : 0);
    static const uint8_t snap[6] = { 0xaa, 0xaa, 3, 0, 0, 0 };

    memcpy(p, snap, 6);
    p[6] = (uint8_t)(type >> 8);
    p[7] = (uint8_t)type;
    memcpy(p + 8, payload, (size_t)n);
    n += 8;
    memset(f, 0, sizeof f);
    f[0] = 0x08;
    f[1] = (uint8_t)(0x02 | (key ? 0x40 : 0));
    memcpy(f + 4, to, 6);
    memcpy(f + 10, AP, 6);
    memcpy(f + 16, OTHER, 6);
    if (key) {
        h6_aes_t aes;
        body[0] = (uint8_t)number, body[1] = (uint8_t)(number >> 8), body[2] = 0;
        body[3] = (uint8_t)(0x20 | id << 6);
        for (int i = 2; i < 6; i++)
            body[2 + i] = (uint8_t)(number >> (8 * i));
        parts(f, number, nonce, aad);
        h6_aes_key(&aes, key);
        h6_ccm_encrypt(&aes, nonce, aad, 22, p, (uint32_t)n, p);
        n += 16;
    }
    return give(0x08, f[1], to, OTHER, body, n);
}

/* what the station sent, decrypted if it was: the payload after the SNAP header, its type and length */
static int taken(uint8_t *payload, uint16_t *type)
{
    uint8_t plain[1700], nonce[13], aad[22];
    const uint8_t *p = sent + 24;
    int n = sent_length - 24;

    if (sent[0] != 0x08 || !(sent[1] & 0x01))
        return -1;
    if (sent[1] & 0x40) {
        h6_aes_t aes;
        uint64_t number = p[0] | (uint64_t)p[1] << 8;
        for (int i = 2; i < 6; i++)
            number |= (uint64_t)p[2 + i] << (8 * i);
        parts(sent, number, nonce, aad);
        h6_aes_key(&aes, tk);
        n -= 16;
        if (h6_ccm_decrypt(&aes, nonce, aad, 22, p + 8, (uint32_t)n, plain))
            return -1;
        p = plain;
    }
    *type = (uint16_t)(p[6] << 8 | p[7]);
    memcpy(payload, p + 8, (size_t)(n - 8));
    return n - 8;
}

static void wrap(const uint8_t *key, const uint8_t *in, int n, uint8_t *out)
{
    h6_aes_t aes;
    uint8_t a[8], b[16];
    int blocks = n / 8;

    h6_aes_key(&aes, key);
    memset(a, 0xa6, 8);
    memcpy(out + 8, in, (size_t)n);
    for (int j = 0; j < 6; j++)
        for (int i = 1; i <= blocks; i++) {
            memcpy(b, a, 8);
            memcpy(b + 8, out + 8 * i, 8);
            h6_aes_encrypt(&aes, b, b);
            memcpy(a, b, 8);
            a[7] ^= (uint8_t)(blocks * j + i);
            memcpy(out + 8 * i, b + 8, 8);
        }
    memcpy(out, a, 8);
}

/* an EAPOL-Key frame from the access point, with the group key if with_key */
static void key_frame(uint16_t info, int with_key, int protect, int damage)
{
    static uint8_t e[256];
    uint8_t mic[20];
    int n = 99;

    memset(e, 0, sizeof e);
    e[0] = 2, e[1] = 3, e[4] = 2;
    e[5] = (uint8_t)(info >> 8), e[6] = (uint8_t)info;
    for (int i = 0; i < 8; i++)
        e[9 + i] = (uint8_t)(replay >> (56 - 8 * i));
    memcpy(e + 17, anonce, 32);
    if (with_key) {
        uint8_t plain[32] = { 0xdd, 22, 0x00, 0x0f, 0xac, 1, 0, 0 };
        plain[6] = (uint8_t)gtk_id;
        memcpy(plain + 8, gtk, 16);
        plain[24] = 0xdd;                           /* the padding */
        wrap(ptk + 16, plain, 32, e + 99);
        e[98] = 40;
        n += 40;
    }
    e[3] = (uint8_t)(n - 4);
    if (info & 0x100) {
        h6_hmac_sha1(ptk, 16, e, (uint32_t)n, e, 0, mic);
        memcpy(e + 81, mic, 16);
    }
    if (damage)
        e[81] ^= 1;
    data(STA, 0x888e, e, n, protect ? tk : 0, 0, ap_number++);
}

/* check an answer of the station's, and give its information word */
static int answer(uint8_t *e)
{
    uint16_t type;
    uint8_t copy[256], mic[20];
    int n = taken(e, &type);

    if (n < 99 || type != 0x888e)
        return -1;
    if (ptk[0] || ptk[1]) {
        memcpy(copy, e, (size_t)n);
        memset(copy + 81, 0, 16);
        h6_hmac_sha1(ptk, 16, copy, (uint32_t)n, copy, 0, mic);
        CHECK(!memcmp(mic, e + 81, 16));
    }
    return e[5] << 8 | e[6];
}

static void derive(const uint8_t *snonce)
{
    uint8_t d[76];
    int a_first = memcmp(AP, STA, 6) < 0, n_first = memcmp(anonce, snonce, 32) < 0;

    memcpy(d, a_first ? AP : STA, 6);
    memcpy(d + 6, a_first ? STA : AP, 6);
    memcpy(d + 12, n_first ? anonce : snonce, 32);
    memcpy(d + 44, n_first ? snonce : anonce, 32);
    h6_wpa_prf(pmk, "Pairwise key expansion", d, 76, ptk, 48);
}

static void associate(uint32_t now)
{
    static const uint8_t yes_auth[6] = { 0, 0, 2, 0, 0, 0 }, yes_join[6] = { 0x31, 4, 0, 0, 1, 0xc0 };

    CHECK(sent[0] == 0xb0 && sent_length == 30 && !memcmp(sent + 4, AP, 6) && !memcmp(sent + 10, STA, 6));
    h6_sta_tick(&sta, now);
    give(0xb0, 0, STA, AP, yes_auth, 6);
    CHECK(sent[0] == 0x00 && sent[28] == 0 && sent[29] == 4 && !memcmp(sent + 30, "Home", 4));
    give(0x10, 0, STA, AP, yes_join, 6);
    CHECK(sta.state == H6_STA_KEYS && sta.aid == 1);
}

static void joined(const char *passphrase, int good)
{
    static const uint8_t ssid[4] = { 'H', 'o', 'm', 'e' };
    uint8_t e[1700], psk[32];

    memset(ptk, 0, sizeof ptk);
    h6_wpa_psk("correct horse", ssid, 4, pmk);
    h6_wpa_psk(passphrase, ssid, 4, psk);
    memset(&sta, 0, sizeof sta);
    sta.send = sends_frame;
    h6_sta_start(&sta, STA, AP, ssid, 4, psk, 1234, 1000);
    associate(1010);

    for (int i = 0; i < 32; i++)
        anonce[i] = (uint8_t)rand();
    key_frame(0x008a, 0, 0, 0);                                 /* 1 of 4 */
    uint16_t type;
    CHECK(taken(e, &type) == 121 && type == 0x888e && e[6] == 0x0a && e[5] == 0x01);
    derive(e + 17);
    if (good)
        CHECK(answer(e) == 0x010a);
    if (!good) {
        static const uint8_t reason[2] = { 15, 0 };
        give(0xc0, 0, STA, AP, reason, 2);
        CHECK(sta.state == H6_STA_IDLE && sta.trouble && strstr(sta.trouble, "passphrase"));
        h6_sta_tick(&sta, 6000);
        CHECK(sta.state == H6_STA_AUTH && sta.tries == 2);
        return;
    }

    gtk_id = 1;
    for (int i = 0; i < 16; i++)
        gtk[i] = (uint8_t)rand();
    replay++;
    int before = sends;
    key_frame(0x13ca, 1, 0, 1);                                 /* 3 of 4, damaged */
    CHECK(sends == before && sta.state == H6_STA_KEYS);
    key_frame(0x13ca, 1, 0, 0);
    CHECK(sends == before + 1 && answer(e) == 0x030a && !(sent[1] & 0x40) && sta.state == H6_STA_UP);
    memcpy(tk, ptk + 32, 16);
    before = sends;
    key_frame(0x13ca, 1, 0, 0);                                 /* the same again: a replay */
    CHECK(sends == before);
}

int main(void)
{
    uint8_t e[1700], payload[1500], frame[1514];
    uint16_t type;

    published();
    srand(1);
    joined("wrong horse", 0);
    joined("correct horse", 1);

    /* from the network */
    for (int i = 0; i < 1500; i++)
        payload[i] = (uint8_t)rand();
    int got = data(STA, 0x0800, payload, 1500, ptk + 32, 0, ap_number);
    CHECK(got == 1514 && !memcmp(ether, STA, 6) && !memcmp(ether + 6, OTHER, 6) && ether[12] == 8 && !ether[13]);
    CHECK(!memcmp(ether + 14, payload, 1500));
    CHECK(data(STA, 0x0800, payload, 40, ptk + 32, 0, ap_number) == 0);                 /* heard before */
    ap_number++;
    CHECK(data(STA, 0x0800, payload, 40, 0, 0, 0) == 0);                               /* not encrypted */
    CHECK(data(OTHER, 0x0800, payload, 40, ptk + 32, 0, ap_number++) == 0);            /* someone else's */
    static const uint8_t all[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    CHECK(data(all, 0x0806, payload, 28, gtk, 1, group_number++) == 42);
    CHECK(data(all, 0x0806, payload, 28, gtk, 2, group_number++) == 0);                 /* no such key */

    /* to the network */
    memcpy(frame, OTHER, 6);
    memcpy(frame + 6, STA, 6);
    frame[12] = 8, frame[13] = 0;
    memcpy(frame + 14, payload, 1500);
    for (int n = 14; n <= 1514; n += 250) {
        CHECK(!h6_sta_send(&sta, frame, n));
        CHECK((sent[1] & 0x40) && !memcmp(sent + 16, OTHER, 6) && !memcmp(sent + 4, AP, 6));
        CHECK(taken(e, &type) == n - 14 && type == 0x0800 && !memcmp(e, payload, (size_t)(n - 14)));
    }
    CHECK(h6_sta_send(&sta, frame, 1515) == -1);

    /* a new group key */
    gtk_id = 2;
    for (int i = 0; i < 16; i++)
        gtk[i] = (uint8_t)rand();
    replay++;
    key_frame(0x1382, 1, 1, 0);
    CHECK(answer(e) == 0x0302 && (sent[1] & 0x40));
    CHECK(data(all, 0x0806, payload, 28, gtk, 2, group_number++) == 42);

    /* new pairwise keys, asked for and answered under the old ones */
    for (int i = 0; i < 32; i++)
        anonce[i] = (uint8_t)rand();
    replay++;
    key_frame(0x008a, 0, 1, 0);
    CHECK(taken(e, &type) == 121 && (sent[1] & 0x40));
    derive(e + 17);
    CHECK(answer(e) == 0x010a);
    CHECK(data(STA, 0x0800, payload, 40, tk, 0, ap_number++) == 54);                    /* still the old ones */
    replay++;
    key_frame(0x13ca, 1, 1, 0);
    CHECK(answer(e) == 0x030a && sta.state == H6_STA_UP);
    memcpy(tk, ptk + 32, 16);
    ap_number = 1;
    CHECK(data(STA, 0x0800, payload, 40, tk, 0, ap_number++) == 54);
    CHECK(!h6_sta_send(&sta, frame, 60) && taken(e, &type) == 46);

    /* rubbish, short and long: only ignored */
    for (int i = 0; i < 100000; i++) {
        int n = rand() % 200;
        uint8_t *junk = malloc((size_t)n + 1);
        for (int k = 0; k < n; k++)
            junk[k] = (uint8_t)rand();
        if (n >= 24) {
            memcpy(junk + 10, AP, 6);
            if (i & 1)
                memcpy(junk + 4, STA, 6), junk[0] = (i & 2) ? 0x08 : 0x88, junk[1] = (uint8_t)(0x02 | (i & 4 ? 0x40 : 0));
        }
        if (n >= 24 && (junk[0] == 0xc0 || junk[0] == 0xa0))
            junk[0] = 0x80;
        h6_sta_receive(&sta, junk, n, ether, sizeof ether);
        free(junk);
    }
    CHECK(sta.state == H6_STA_UP);

    static const uint8_t reason[2] = { 3, 0 };
    give(0xc0, 0, STA, AP, reason, 2);
    CHECK(sta.state == H6_STA_IDLE && h6_sta_send(&sta, frame, 60) == -1);

    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
