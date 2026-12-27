/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Test h6/secret_h6.c on a PC: the primitives against published vectors, and the file. With a path as argument, a
 * sealed file is also written there, for check.py to open with other people's code
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "secret_h6.h"

static int failed;

#define CHECK(x) do { if (!(x)) { printf("FAIL: line %d: %s\n", __LINE__, #x); failed = 1; } } while (0)

static int is(const uint8_t *got, const char *hex)
{
    for (size_t i = 0; hex[2 * i]; i++) {
        unsigned v;
        sscanf(hex + 2 * i, "%2x", &v);
        if (got[i] != v)
            return 0;
    }
    return 1;
}

static void sha(const char *text, long times, const char *want, int line)
{
    h6_sha256_t s;
    uint8_t out[32];

    h6_sha256_init(&s);
    for (long i = 0; i < times; i++)
        h6_sha256_add(&s, text, (uint32_t)strlen(text));
    h6_sha256_done(&s, out);
    if (!is(out, want)) {
        printf("FAIL: SHA-256, line %d\n", line);
        failed = 1;
    }
}

static void hmac(const uint8_t *key, uint32_t key_size, const void *data, uint32_t size, const char *want, int line)
{
    uint8_t out[32], split[32];
    const h6_part_t one = { data, size };
    const h6_part_t two[] = { { data, size / 3 }, { (const uint8_t *)data + size / 3, size - size / 3 } };

    h6_hmac_sha256(key, key_size, &one, 1, out);
    h6_hmac_sha256(key, key_size, two, 2, split);
    if (!is(out, want) || memcmp(out, split, 32)) {
        printf("FAIL: HMAC, line %d\n", line);
        failed = 1;
    }
}

int main(int argc, char **argv)
{
    /* FIPS 180-2, appendix B, and the empty message */
    sha("abc", 1, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", __LINE__);
    sha("", 1, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", __LINE__);
    sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 1,
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", __LINE__);
    sha("a", 1000000, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", __LINE__);

    /* RFC 4231, cases 1, 2, 3 and 6 */
    uint8_t key[131], data[50];
    memset(key, 0x0b, 20);
    hmac(key, 20, "Hi There", 8, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7", __LINE__);
    hmac((const uint8_t *)"Jefe", 4, "what do ya want for nothing?", 28,
         "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", __LINE__);
    memset(key, 0xaa, sizeof key);
    memset(data, 0xdd, sizeof data);
    hmac(key, 20, data, 50, "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe", __LINE__);
    hmac(key, 131, "Test Using Larger Than Block-Size Key - Hash Key First", 54,
         "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54", __LINE__);

    /* RFC 8439, 2.3.2: a block of key stream, and 2.4.2: a text */
    uint8_t k[32], block[64] = { 0 };
    for (int i = 0; i < 32; i++)
        k[i] = (uint8_t)i;
    static const uint8_t nonce1[12] = { 0, 0, 0, 9, 0, 0, 0, 0x4a }, nonce2[12] = { 0, 0, 0, 0, 0, 0, 0, 0x4a };
    h6_chacha20(k, nonce1, 1, block, sizeof block);
    CHECK(is(block, "10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4e"
                    "d2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e"));
    char sunscreen[] = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, "
                       "sunscreen would be it.";
    h6_chacha20(k, nonce2, 1, (uint8_t *)sunscreen, (uint32_t)strlen(sunscreen));
    CHECK(is((uint8_t *)sunscreen,
             "6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0bf91b65c5524733ab8f593dabcd62b357"
             "1639d624e65152ab8f530c359f0861d807ca0dbf500d6a6156a38e088a22b65e52bc514d16ccf806818ce91ab7793736"
             "5af90bbf74a35be6b40b8eedf2785e42874d"));

    /* the file */
    static const uint8_t id[16] = { 0x82, 0xc0, 0x00, 0x04, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    uint8_t file[H6_WIFI_FILE], again[H6_WIFI_FILE], other[16];
    char ssid[33], pass[64], long_ssid[41], long_pass[81];

    CHECK(H6_WIFI_FILE == 149);
    h6_wifi_seal(id, 1, "Home network", "a passphrase", file);
    CHECK(!h6_wifi_open(id, file, sizeof file, ssid, pass));
    CHECK(!strcmp(ssid, "Home network") && !strcmp(pass, "a passphrase"));
    for (int i = 0; i + 4 <= H6_WIFI_FILE; i++)
        CHECK(memcmp(file + i, "Home", 4) && memcmp(file + i, "pass", 4));
    if (argc > 1) {
        FILE *f = fopen(argv[1], "wb");
        CHECK(f && fwrite(file, 1, sizeof file, f) == sizeof file && !fclose(f));
    }

    /* fresh each time: with another count, and even with the same count if the text differs */
    h6_wifi_seal(id, 2, "Home network", "a passphrase", again);
    CHECK(memcmp(file + 8, again + 8, 12) && memcmp(file + 20, again + 20, 97));
    h6_wifi_seal(id, 1, "Home network", "a passphrasf", again);
    CHECK(memcmp(file + 8, again + 8, 12));

    /* empty, and longer than fits */
    h6_wifi_seal(id, 3, "", "", again);
    CHECK(!h6_wifi_open(id, again, sizeof again, ssid, pass) && !ssid[0] && !pass[0]);
    memset(long_ssid, 's', 40), long_ssid[40] = 0;
    memset(long_pass, 'p', 80), long_pass[80] = 0;
    h6_wifi_seal(id, 4, long_ssid, long_pass, again);
    CHECK(!h6_wifi_open(id, again, sizeof again, ssid, pass) && strlen(ssid) == 32 && strlen(pass) == 63);

    /* any bit changed, any other size, any other chip: refused, and nothing comes out */
    for (int i = 0; i < H6_WIFI_FILE * 8; i++) {
        memcpy(again, file, sizeof file);
        again[i / 8] ^= (uint8_t)(1 << i % 8);
        strcpy(ssid, "x"), strcpy(pass, "x");
        CHECK(h6_wifi_open(id, again, sizeof again, ssid, pass) == -1 && !ssid[0] && !pass[0]);
    }
    CHECK(h6_wifi_open(id, file, sizeof file - 1, ssid, pass) == -1);
    CHECK(h6_wifi_open(id, file, 0, ssid, pass) == -1);
    for (int i = 0; i < 128; i++) {
        memcpy(other, id, 16);
        other[i / 8] ^= (uint8_t)(1 << i % 8);
        CHECK(h6_wifi_open(other, file, sizeof file, ssid, pass) == -1 && !ssid[0] && !pass[0]);
    }

    puts(failed ? "secrettest: FAILED" : "secrettest: OK");
    return failed;
}
