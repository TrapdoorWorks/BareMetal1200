/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The Realtek RTL8188EU Wi-Fi adapter: see wifi_h6.c
 */
#ifndef WIFI_H6_H
#define WIFI_H6_H

#include <stdint.h>

#define H6_WIFI_FIRMWARE_MOST   0x8000u

typedef struct {
    /* a vendor register transfer of len bytes at addr: the bytes moved, or -1 */
    int (*reg)(void *ctx, int write, uint16_t addr, void *buf, int len);
    void (*wait_us)(void *ctx, uint32_t us);
    void *ctx;
} h6_wifi_bus_t;

typedef struct {
    uint8_t mac[6];
    uint16_t version, revision;         /* of the firmware */
    uint32_t chip;                      /* REG_SYS_CFG */
} h6_wifi_info_t;

/*
 * Power the chip, read its address and start its firmware (the file rtl8188eufw.bin, header and all): 0 with info
 * filled in, or -1 with *why saying what failed. Nothing is sent over the air.
 */
int h6_wifi_wake(const h6_wifi_bus_t *bus, const uint8_t *firmware, uint32_t size, h6_wifi_info_t *info,
                 const char **why);

#endif
