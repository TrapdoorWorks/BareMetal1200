/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Wi-Fi, stage 1: wake a Realtek RTL8188EU. The registers and the order they are written in are those of Linux's
 * rtl8xxxu driver (core.c and 8188e.c, GPL-2.0, Copyright (c) 2014 - 2017 Jes Sorensen and others). The firmware is
 * Realtek's own, read from the stick (baremetal/firmware/rtl8188eufw.bin, as linux-firmware distributes it).
 */
#include "wifi_h6.h"

#define SYS_ISO_CTRL    0x0000
#define SYS_FUNC        0x0002
#define APS_FSMCO       0x0004
#define SYS_CLKR        0x0008
#define LPLDO_CTRL      0x0023
#define AFE_XTAL_CTRL   0x0024
#define EFUSE_CTRL      0x0030
#define MCU_FW_DL       0x0080
#define EFUSE_ACCESS    0x00cf
#define SYS_CFG         0x00f0
#define CR              0x0100
#define FW_START        0x1000

#define FW_DL_ENABLE    0x01u
#define FW_DL_READY     0x02u
#define FW_DL_CSUM      0x04u
#define WINT_INIT_READY 0x40u
#define FW_RAM_SEL      0x80u

#define FW_HEADER       32u
#define FW_PAGE         4096u
#define FW_BLOCK        196u        /* bytes in one transfer */
#define EFUSE_BYTES     512u

static const h6_wifi_bus_t *bus;
static int broken;                  /* a transfer failed: all that follows is nonsense */

static uint32_t get(uint16_t addr, int len)
{
    uint8_t b[4] = { 0, 0, 0, 0 };
    if (bus->reg(bus->ctx, 0, addr, b, len) != len)
        broken = 1;
    return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static void put(uint16_t addr, uint32_t value, int len)
{
    uint8_t b[4] = { (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24) };
    if (bus->reg(bus->ctx, 1, addr, b, len) != len)
        broken = 1;
}

#define get8(a)     get(a, 1)
#define get16(a)    get(a, 2)
#define get32(a)    get(a, 4)
#define put8(a, v)  put(a, v, 1)
#define put16(a, v) put(a, v, 2)
#define put32(a, v) put(a, v, 4)

/* wait until the bits of a register are as wanted: 1, or 0 if they never are */
static int until(uint16_t addr, uint32_t bits, uint32_t wanted, int tries, uint32_t us)
{
    while (tries-- && !broken) {
        if ((get32(addr) & bits) == wanted)
            return 1;
        bus->wait_us(bus->ctx, us);
    }
    return 0;
}

static int power_on(const char **why)
{
    put16(APS_FSMCO, get16(APS_FSMCO) & ~0x1800u);             /* out of suspend */
    if (!until(APS_FSMCO, 1u << 17, 1u << 17, 500, 10)) {
        *why = "the chip's power did not come ready";
        return -1;
    }
    put8(SYS_FUNC, get8(SYS_FUNC) & ~0x03u);                   /* the radio's digital part held */
    put32(AFE_XTAL_CTRL, get32(AFE_XTAL_CTRL) | 1u << 23);
    put16(APS_FSMCO, get16(APS_FSMCO) & ~0x8000u);             /* no power down by a pin */
    put16(APS_FSMCO, get16(APS_FSMCO) & ~0x1800u);
    put32(APS_FSMCO, get32(APS_FSMCO) | 1u << 8);              /* the MAC on; the bit falls when it is */
    if (!until(APS_FSMCO, 1u << 8, 0, 500, 10)) {
        *why = "the chip did not power on";
        return -1;
    }
    put8(LPLDO_CTRL, get8(LPLDO_CTRL) & ~0x10u);
    /* the DMA, protocol, scheduler, security and calibration timer blocks; not yet transmit and receive */
    put16(CR, 0x063f);
    return 0;
}

/* one byte of the chip's one-time memory */
static int efuse8(uint32_t offset, uint8_t *out)
{
    put8(EFUSE_CTRL + 1, offset & 0xff);
    put8(EFUSE_CTRL + 2, (get8(EFUSE_CTRL + 2) & 0xfc) | ((offset >> 8) & 3));
    put8(EFUSE_CTRL + 3, get8(EFUSE_CTRL + 3) & 0x7f);
    if (!until(EFUSE_CTRL, 1u << 31, 1u << 31, 500, 1))
        return -1;
    bus->wait_us(bus->ctx, 50);
    *out = (uint8_t)get32(EFUSE_CTRL);
    return broken ? -1 : 0;
}

/* the settings Realtek put in the chip, unpacked: a header says which words of which 8 bytes follow it */
static int efuse_map(uint8_t *map)
{
    put8(EFUSE_ACCESS, 0x69);
    if (!(get16(SYS_ISO_CTRL) & 0x8000u))
        put16(SYS_ISO_CTRL, get16(SYS_ISO_CTRL) | 0x8000u);
    if (!(get16(SYS_FUNC) & 0x1000u))
        put16(SYS_FUNC, get16(SYS_FUNC) | 0x1000u);
    if ((get16(SYS_CLKR) & 0x0022u) != 0x0022u)
        put16(SYS_CLKR, get16(SYS_CLKR) | 0x0022u);

    for (uint32_t i = 0; i < EFUSE_BYTES; i++)
        map[i] = 0xff;
    uint32_t at = 0;
    while (at < EFUSE_BYTES) {
        uint8_t header, more, value;
        uint32_t offset, words;

        if (efuse8(at++, &header))
            return -1;
        if (header == 0xff)
            break;
        if ((header & 0x1f) == 0x0f) {
            if (efuse8(at++, &more))
                return -1;
            if ((more & 0x0f) == 0x0f)
                continue;
            offset = (uint32_t)(header & 0xe0) >> 5 | (uint32_t)(more & 0xf0) >> 1;
            words = more & 0x0f;
        } else {
            offset = header >> 4;
            words = header & 0x0f;
        }
        uint32_t to = offset * 8;
        for (int i = 0; i < 4; i++) {
            if (words & 1u << i) {          /* a set bit: that word is not there */
                to += 2;
                continue;
            }
            for (int k = 0; k < 2; k++) {
                if (efuse8(at++, &value))
                    return -1;
                if (to >= EFUSE_BYTES)
                    return -1;
                map[to++] = value;
            }
        }
    }
    return 0;
}

static void reset_8051(void)
{
    uint32_t f = get16(SYS_FUNC) & ~0x0400u;
    put16(SYS_FUNC, f);
    put16(SYS_FUNC, f | 0x0400u);
}

static int download(const uint8_t *code, uint32_t size, const char **why)
{
    put8(SYS_FUNC + 1, get8(SYS_FUNC + 1) | 4);
    put16(SYS_FUNC, get16(SYS_FUNC) | 0x0400u);                /* the chip's own processor on */
    if (get8(MCU_FW_DL) & FW_RAM_SEL) {                        /* it still runs from before */
        put8(MCU_FW_DL, 0);
        reset_8051();
    }
    put8(MCU_FW_DL, get8(MCU_FW_DL) | FW_DL_ENABLE);
    put32(MCU_FW_DL, get32(MCU_FW_DL) & ~(1u << 19));
    put8(MCU_FW_DL, get8(MCU_FW_DL) | FW_DL_CSUM);             /* writing it clears it */

    for (uint32_t page = 0; page * FW_PAGE < size && !broken; page++) {
        uint32_t n = size - page * FW_PAGE < FW_PAGE ? size - page * FW_PAGE : FW_PAGE;
        put8(MCU_FW_DL + 2, (get8(MCU_FW_DL + 2) & 0xf8) | page);
        for (uint32_t done = 0; done < n && !broken; ) {
            uint32_t k = n - done < FW_BLOCK ? n - done : FW_BLOCK;
            uint8_t block[FW_BLOCK];
            for (uint32_t i = 0; i < k; i++)
                block[i] = code[page * FW_PAGE + done + i];
            if (bus->reg(bus->ctx, 1, (uint16_t)(FW_START + done), block, (int)k) != (int)k)
                broken = 1;
            done += k;
        }
    }
    put16(MCU_FW_DL, get16(MCU_FW_DL) & ~FW_DL_ENABLE);

    if (!until(MCU_FW_DL, FW_DL_CSUM, FW_DL_CSUM, 1000, 0)) {
        *why = "the firmware arrived damaged";
        return -1;
    }
    put32(MCU_FW_DL, (get32(MCU_FW_DL) | FW_DL_READY) & ~WINT_INIT_READY);
    reset_8051();
    if (!until(MCU_FW_DL, WINT_INIT_READY, WINT_INIT_READY, 1000, 100)) {
        *why = "the firmware did not start";
        return -1;
    }
    return 0;
}

int h6_wifi_wake(const h6_wifi_bus_t *to, const uint8_t *firmware, uint32_t size, h6_wifi_info_t *info,
                 const char **why)
{
    static uint8_t map[EFUSE_BYTES];

    bus = to;
    broken = 0;
    *why = "the adapter stopped answering";
    if (size <= FW_HEADER || size > H6_WIFI_FIRMWARE_MOST || (firmware[1] != 0x88) ||
        (firmware[0] & 0xf0) != 0xe0) {
        *why = "that is not the firmware for this chip";
        return -1;
    }
    info->version = (uint16_t)(firmware[4] | firmware[5] << 8);
    info->revision = firmware[6];
    info->chip = get32(SYS_CFG);
    if (broken)
        return -1;
    if (efuse_map(map)) {
        *why = "the chip's settings could not be read";
        return -1;
    }
    if (map[0] != 0x29 || map[1] != 0x81) {
        *why = "the chip's settings do not look right";
        return -1;
    }
    for (int i = 0; i < 6; i++)
        info->mac[i] = map[0xd7 + i];
    if (power_on(why) || download(firmware + FW_HEADER, size - FW_HEADER, why))
        return -1;
    if (broken) {
        *why = "the adapter stopped answering";
        return -1;
    }
    return 0;
}
