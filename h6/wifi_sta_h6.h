/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Being a station on a WPA2 network with a passphrase: 802.11 authentication and association, the four way handshake and
 * its group key updates, CCMP, and Ethernet frames in and out. Knows nothing of the chip: it is given what was received
 * and hands back what is to be sent, so wifitest/ can be the access point.
 *
 * Only CCMP, for both keys. No protected management frames, no WMM or 802.11n rates, no power saving.
 */
#ifndef WIFI_STA_H6_H
#define WIFI_STA_H6_H

#include <stdint.h>

#include "wifi_crypto_h6.h"

#define H6_STA_FRAME_MOST   1600        /* of an 802.11 frame, header to check */

enum { H6_STA_IDLE, H6_STA_AUTH, H6_STA_ASSOC, H6_STA_KEYS, H6_STA_UP };
enum { H6_STA_MANAGEMENT, H6_STA_DATA };

typedef struct {
    /* a frame to transmit, without its check: management and the handshake go slowly and surely */
    void (*send)(void *ctx, const uint8_t *frame, int length, int kind);
    void *ctx;

    int state;
    uint8_t mac[6], bssid[6];
    uint8_t ssid[32], ssid_length;
    uint8_t psk[32];
    uint32_t aid;
    const char *trouble;                /* why the last try ended, or 0 */
    uint32_t tries;                     /* joins begun */

    uint32_t since_ms, sent_ms, now_ms;
    int resent;
    uint16_t sequence;

    uint8_t anonce[32], snonce[32];
    uint8_t ptk[48];                    /* KCK, KEK, TK */
    int have_ptk, installed, fresh;     /* fresh: ptk is newer than the key in use */
    uint64_t replay;                    /* of the access point's last handshake frame that checked out */
    int have_replay;
    h6_aes_t pairwise, group[4];
    int have_group[4];
    uint8_t group_key[4][16];
    uint64_t tx_number, rx_number, group_number[4];     /* CCMP's packet numbers */
    uint8_t seed[20];

    uint8_t out[H6_STA_FRAME_MOST];
} h6_sta_t;

/* set send and ctx first. psk is h6_wpa_psk()'s; seed differs from one start to the next */
void h6_sta_start(h6_sta_t *sta, const uint8_t mac[6], const uint8_t bssid[6], const uint8_t *ssid, int ssid_length,
                  const uint8_t psk[32], uint64_t seed, uint32_t now_ms);
/* call often: asks again for what has not been answered, and begins anew when a try has failed */
void h6_sta_tick(h6_sta_t *sta, uint32_t now_ms);
/* one received 802.11 frame without its check: the length of the Ethernet frame written to ether, or 0 */
int h6_sta_receive(h6_sta_t *sta, const uint8_t *frame, int length, uint8_t *ether, int most);
/* an Ethernet frame to the network: 0, or -1 when not joined or too long */
int h6_sta_send(h6_sta_t *sta, const uint8_t *ether, int length);

#endif
