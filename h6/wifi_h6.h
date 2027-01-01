/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The Realtek RTL8188EU and RTL8188CUS Wi-Fi adapters: see wifi_h6.c
 */
#ifndef WIFI_H6_H
#define WIFI_H6_H

#include <stdint.h>

#define H6_WIFI_FIRMWARE_MOST   0x8000u

enum { H6_WIFI_8188EU, H6_WIFI_8188CUS };

typedef struct {
    /* a vendor register transfer of len bytes at addr: the bytes moved, or -1 */
    int (*reg)(void *ctx, int write, uint16_t addr, void *buf, int len);
    void (*wait_us)(void *ctx, uint32_t us);
    /* the next transfer from the adapter's receive pipe: its bytes, with *data at them, or 0 if none came in time */
    int (*receive)(void *ctx, const uint8_t **data, uint32_t timeout_us);
    uint64_t (*now_us)(void *ctx);
    int out_pipes;                      /* how many bulk OUT endpoints the adapter has */
    /* queue one transfer on send pipe 0 or 1: 0, or -1 if there is no room. The data is copied */
    int (*send)(void *ctx, int pipe, const uint8_t *data, int length);
    void *ctx;
    int chip;                           /* H6_WIFI_8188EU or H6_WIFI_8188CUS, from the adapter's USB numbers */
} h6_wifi_bus_t;

typedef struct {
    uint8_t mac[6];
    uint16_t version, revision;         /* of the firmware */
    uint32_t chip;                      /* REG_SYS_CFG */
    uint8_t restarted;                  /* RTL8188CUS: its processor had to be reset for the firmware to start */
} h6_wifi_info_t;

/*
 * Power the chip, read its address and start its firmware (the chip's file, header and all): 0 with info
 * filled in, or -1 with *why saying what failed. Nothing is sent over the air.
 */
int h6_wifi_wake(const h6_wifi_bus_t *bus, const uint8_t *firmware, uint32_t size, h6_wifi_info_t *info,
                 const char **why);

#define H6_WIFI_NETWORKS        32

typedef struct {
    char ssid[33];                      /* empty: the network does not say its name */
    uint8_t bssid[6];
    uint8_t channel;
    int8_t signal;                      /* dBm, roughly */
    uint8_t security;                   /* H6_WIFI_* */
} h6_wifi_network_t;

enum { H6_WIFI_OPEN, H6_WIFI_WEP, H6_WIFI_WPA, H6_WIFI_WPA2, H6_WIFI_WPA3 };

/* after h6_wifi_wake(): the radio set up, for listening. 0, or -1 with *why */
int h6_wifi_radio(const char **why);
/* listen on channels 1 to 13 and list who announces itself, strongest first: how many, at most most */
int h6_wifi_scan(h6_wifi_network_t *found, int most);
/* the same without holding the caller up: start, then step until it is 0. count starts at 0 */
void h6_wifi_scan_start(void);
int h6_wifi_scan_step(h6_wifi_network_t *found, int *count, int most, uint32_t wait_us);
/* what one transfer from the receive pipe says, added to the list: for h6_wifi_scan() and the test */
void h6_wifi_heard(const uint8_t *data, int length, int channel, h6_wifi_network_t *found, int *count, int most);

/*
 * After h6_wifi_radio(): begin joining a WPA2 network the scan heard (wifi_sta_h6.h). It goes on, and is kept up, as
 * h6_wifi_receive() is called. seed differs from one start to the next
 */
void h6_wifi_join(const h6_wifi_network_t *network, const char *passphrase, uint64_t seed);
int h6_wifi_joining(void);                  /* h6_wifi_join() has been called */
int h6_wifi_joined(void);                   /* and the keys are agreed */
const char *h6_wifi_trouble(void);          /* why the last try failed, or 0 */

/* for the log when joining fails */
typedef struct {
    uint32_t sent, refused;             /* frames given to the send pipes, and those there was no room for */
    uint32_t heard, to_us;              /* frames from the access point joined, and those addressed to the adapter */
    uint32_t reports;                   /* the chip's word on frames it sent */
    uint8_t report[8];                  /* and the last of them */
    uint8_t trim, cck, ofdm;            /* the crystal's trim and the transmit power in use */
    /* while joined: data addressed to the adapter, how often sent again, what could not be used, and at what rates
       it came (1 to 11 Mbps, 6 to 18, 24 to 54) */
    uint32_t data_in, retried, unused, rate[3];
    uint32_t acked, unacked, tries;     /* of data sent: the access point's answers, and the sends again it took */
    int8_t signal;                      /* of the last of the data, dBm */
    uint32_t joins;                     /* joins begun */
} h6_wifi_counts_t;

void h6_wifi_counts(h6_wifi_counts_t *counts);
void h6_wifi_address(uint8_t mac[6]);
/* take in what was received, without waiting: an Ethernet frame's length, or 0 */
int h6_wifi_receive(uint8_t *ether, int most);
int h6_wifi_send(const uint8_t *ether, int length);     /* 0, or -1 */

/* start_h6.c, for the Network page: join with the settings as they are now; and how the last try went */
void h6_wifi_join_now(void);
void h6_wifi_disconnect(void);
/* net/net_ecm.c: which adapter carries the network: 1 Ethernet, 2 Wi-Fi, 0 the cable while it is in */
void h6_link_choose(int which);
/* Wi-Fi is picked, or nothing is and there is no cable: otherwise it is not to connect at all */
int h6_link_wants_wifi(void);
int h6_link_now(void);                          /* which is in use: 0 none, 1 Ethernet, 2 Wi-Fi */
/* wifi_h6.c: no longer on the network, until h6_wifi_join() */
void h6_wifi_leave(void);
const char *h6_wifi_result(void);

/* start_h6.c, for the details popup: how far the adapter got */
enum { H6_WIFI_SAY_FIRMWARE, H6_WIFI_SAY_HEARD, H6_WIFI_SAY_YOURS, H6_WIFI_SAY_JOIN, H6_WIFI_SAY_TRAFFIC };
void h6_wifi_detail(int what, char out[96]);

/* start_h6.c, for the list of networks: listen afresh, then join again as set unless disconnected */
/* floppy_h6.c: switches to a saved network that was heard, when the one in use was not */
void h6_menu_wifi_choose(const h6_wifi_network_t *heard, int count);
void h6_wifi_scan_now(void);
int h6_wifi_scanned(void);                  /* -1 while listening, else how many were heard */
const h6_wifi_network_t *h6_wifi_found(int i);      /* strongest first */

#endif
