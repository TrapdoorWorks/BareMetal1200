/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * What joining a WPA2 network needs: SHA-1 and HMAC (FIPS 180-4, RFC 2104), the passphrase's key (IEEE 802.11i, PBKDF2),
 * its PRF, AES-128 (FIPS 197), the key unwrapping of RFC 3394, and CCMP, which is CCM with an 8 byte check. Byte by
 * byte throughout, so the same on either kind of machine.
 */
#ifndef WIFI_CRYPTO_H6_H
#define WIFI_CRYPTO_H6_H

#include <stdint.h>

void h6_sha1(const uint8_t *data, uint32_t length, uint8_t out[20]);
/* of two pieces, one after the other; key at most 64 bytes, a and b together at most 512 */
void h6_hmac_sha1(const uint8_t *key, uint32_t key_length, const uint8_t *a, uint32_t a_length, const uint8_t *b,
                  uint32_t b_length, uint8_t out[20]);
/* the network's key from its name and passphrase */
void h6_wpa_psk(const char *passphrase, const uint8_t *ssid, uint32_t ssid_length, uint8_t psk[32]);
/* length bytes (at most 80) from a key, a label and data (at most 100 bytes) */
void h6_wpa_prf(const uint8_t key[32], const char *label, const uint8_t *data, uint32_t data_length, uint8_t *out,
                uint32_t length);

typedef struct {
    uint8_t round[176];
} h6_aes_t;

void h6_aes_key(h6_aes_t *aes, const uint8_t key[16]);
void h6_aes_encrypt(const h6_aes_t *aes, const uint8_t in[16], uint8_t out[16]);
void h6_aes_decrypt(const h6_aes_t *aes, const uint8_t in[16], uint8_t out[16]);
/* blocks of 8 bytes, length of them with the 8 that check them: 0 and length - 8 bytes, or -1 */
int h6_aes_unwrap(const uint8_t key[16], const uint8_t *in, uint32_t length, uint8_t *out);
/*
 * CCM with a 13 byte nonce and an 8 byte check. Encrypting writes length + 8 bytes; decrypting takes length + 8, writes
 * length and returns 0, or -1 if the check does not fit. in and out may be the same
 */
void h6_ccm_encrypt(const h6_aes_t *aes, const uint8_t nonce[13], const uint8_t *aad, uint32_t aad_length,
                    const uint8_t *in, uint32_t length, uint8_t *out);
int h6_ccm_decrypt(const h6_aes_t *aes, const uint8_t nonce[13], const uint8_t *aad, uint32_t aad_length,
                   const uint8_t *in, uint32_t length, uint8_t *out);

#endif
