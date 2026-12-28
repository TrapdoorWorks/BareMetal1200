/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Wi-Fi: wake a Realtek RTL8188EU, set up its radio, list the networks it hears and carry the frames of the one joined. The registers and the order they are written in are those of Linux's
 * rtl8xxxu driver (core.c and 8188e.c, GPL-2.0, Copyright (c) 2014 - 2017 Jes Sorensen and others). The firmware is
 * Realtek's own, read from the stick (baremetal/firmware/rtl8188eufw.bin, as linux-firmware distributes it).
 */
#include "wifi_h6.h"
#include "wifi_sta_h6.h"
#include "wifi_tables_h6.h"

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
static int broken;
static uint8_t own_address[6], cck_power[6], ofdm_power[5];
static h6_wifi_counts_t counts;
static uint8_t crystal_trim = 0x20;                  /* a transfer failed: all that follows is nonsense */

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

/* the chip's transmit memory divided between its queues, by how many pipes there are to fill them */
static void queues(int pipes)
{
    enum { LOW = 1, NORMAL = 2, HIGH = 3 };
    uint32_t hq = 0x29, nq = pipes > 1 ? 0x1c : 0, lq = pipes > 2 ? 0x1c : 0;

    put32(0x0214, nq);
    put32(0x0200, 1u << 31 | hq | lq << 8 | (0xa9 - hq - lq - nq - 1) << 16);

    int vo = HIGH, vi = HIGH, be = HIGH, bk = HIGH, mg = HIGH, hi = HIGH;
    if (pipes == 2)
        be = bk = NORMAL;
    else if (pipes > 2) {
        be = bk = LOW;
        vi = NORMAL;
    }
    put16(0x010c, (get16(0x010c) & 7) | vo << 4 | vi << 6 | be << 8 | bk << 10 | mg << 12 | hi << 14);
    put16(0x0116, 0x25ff);                                     /* where the receive memory ends */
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
        info->mac[i] = own_address[i] = map[0xd7 + i];
    for (int i = 0; i < 6; i++)
        cck_power[i] = map[0x10 + i];
    for (int i = 0; i < 5; i++)
        ofdm_power[i] = map[0x16 + i];
    crystal_trim = map[0xb9] == 0xff ? 0x20 : map[0xb9] & 0x3f;
    if (power_on(why))
        return -1;
    queues(to->out_pipes);
    if (download(firmware + FW_HEADER, size - FW_HEADER, why))
        return -1;
    if (broken) {
        *why = "the adapter stopped answering";
        return -1;
    }
    return 0;
}

/* ---- the radio --------------------------------------------------------------------------------------------------- */

#define COUNT(a)    (sizeof (a) / sizeof *(a))

static void modify8(uint16_t a, uint32_t clear, uint32_t set)  { put8(a, (get8(a) & ~clear) | set); }
static void modify32(uint16_t a, uint32_t clear, uint32_t set) { put32(a, (get32(a) & ~clear) | set); }

/* the radio chip behind the baseband: 8 bits of address, 20 of value */
static void rf_put(uint32_t reg, uint32_t value)
{
    put32(0x0840, reg << 20 | (value & 0xfffff));
    bus->wait_us(bus->ctx, 1);
}

static uint32_t rf_get(uint32_t reg)
{
    uint32_t a = get32(0x0824);
    uint32_t b = (a & ~0x7f800000u) | reg << 23 | 1u << 31;

    a &= ~(1u << 31);
    put32(0x0824, a);
    bus->wait_us(bus->ctx, 10);
    put32(0x0824, b);
    bus->wait_us(bus->ctx, 100);
    put32(0x0824, a | 1u << 31);
    bus->wait_us(bus->ctx, 10);
    return get32(get32(0x0820) & 0x100 ? 0x08b8 : 0x08a0) & 0xfffff;
}

/* the list of free transmit memory pages, linked by hand */
static int link_pages(void)
{
    for (uint32_t i = 0; i <= 175; i++) {
        uint32_t next = i < 0xa9 ? i + 1 : i == 0xa9 ? 0xff : i < 175 ? i + 1 : 0xaa;
        put32(0x01e0, 1u << 30 | i << 8 | next);
        if (!until(0x01e0, 3u << 30, 0, 20, 1))
            return -1;
    }
    return 0;
}

/* the radio's own trimming of its oscillator tank */
static void calibrate_lc(void)
{
    uint32_t lstf = get32(0x0d00), mode = 0;

    if (lstf & 0x70000000u) {
        put32(0x0d00, lstf & ~0x70000000u);
        mode = rf_get(0x00);
        rf_put(0x00, (mode & 0x8ffff) | 0x10000);
    } else {
        put8(0x0522, 0xff);
    }
    rf_put(0x18, rf_get(0x18) | 0x08000);
    bus->wait_us(bus->ctx, 100000);
    if (lstf & 0x70000000u) {
        put32(0x0d00, lstf);
        rf_put(0x00, mode);
    } else {
        put8(0x0522, 0);
    }
}

int h6_wifi_radio(const char **why)
{
    broken = 0;
    *why = "the adapter stopped answering";

    for (uint32_t i = 0; i < COUNT(mac_table) && !broken; i++)
        put8(mac_table[i].reg, mac_table[i].val);
    put16(0x04ca, 0x0707);

    put16(SYS_FUNC, get16(SYS_FUNC) | 0x2003);                 /* the baseband out of reset */
    put8(0x001f, 0x07);                                        /* the radio on */
    put8(SYS_FUNC, 0x17);
    for (uint32_t i = 0; i < COUNT(phy_table) && !broken; i++) {
        put32(phy_table[i].reg, phy_table[i].val);
        bus->wait_us(bus->ctx, 1);
    }
    for (uint32_t i = 0; i < COUNT(agc_table) && !broken; i++) {
        put32(agc_table[i].reg, agc_table[i].val);
        bus->wait_us(bus->ctx, 1);
    }

    uint32_t env = get16(0x0870) & 0x10;
    modify32(0x0860, 0, 1u << 20);
    bus->wait_us(bus->ctx, 1);
    modify32(0x0860, 0, 1u << 4);
    bus->wait_us(bus->ctx, 1);
    modify32(0x0824, 0x400, 0);
    bus->wait_us(bus->ctx, 1);
    modify32(0x0824, 0x800, 0);
    bus->wait_us(bus->ctx, 1);
    for (uint32_t i = 0; i < COUNT(radio_table) && !broken; i++) {
        static const uint32_t pause[] = { 1, 5, 50, 1000, 5000, 50000 };    /* registers 0xf9 to 0xfe */
        if (radio_table[i].reg >= 0xf9 && radio_table[i].reg <= 0xfe)
            bus->wait_us(bus->ctx, pause[radio_table[i].reg - 0xf9]);
        else
            rf_put(radio_table[i].reg, radio_table[i].val);
    }
    put16(0x0870, (get16(0x0870) & ~0x10u) | env);
    put32(0x0870, 0x07000760);                                 /* the aerial's switches */
    /* the factory's correction of this adapter's crystal: without it, what it sends is off frequency */
    modify32(AFE_XTAL_CTRL, 0x007ff800u, (uint32_t)(crystal_trim | crystal_trim << 6) << 11);

    put8(0x0424, 0xaa);                                        /* where transmit memory's queues start */
    put8(0x0425, 0xaa);
    put8(0x045d, 0xaa);
    put8(0x0114, 0xaa);
    put8(0x0209, 0xaa);
    put8(0x0104, 0x11);                                        /* pages of 128 bytes */
    if (link_pages()) {
        *why = "the chip's page list was not taken";
        return -1;
    }
    put16(CR, get16(CR) | 0x00c0);                             /* the MAC receives and transmits */
    modify32(0x020c, 0, 1u << 9);
    put8(0x04d3, 0x01);
    put8(0x060f, 4);                                           /* signal details come with each packet */

    /* what to pass on: management and broadcast, with the signal details; one packet to a transfer */
    put32(0x0608, 0xf000600eu);
    put32(0x0620, 0xffffffffu);
    put32(0x0624, 0xffffffffu);
    put16(0x0550, 0x1010);
    modify8(0xfe55, 1u << 3, 0);
    modify8(0x010c, 1u << 2, 0);

    modify32(0x0800, 0, 3u << 24);                             /* both kinds of modulation */
    modify8(0x004e, 0, 0x80);
    put8(0x0423, 0xff);
    modify8(0x0040, 1u << 5, 0);
    calibrate_lc();
    rf_put(0x42, 0x37cf8);
    put8(0xfe58, 0);

    put8(0x001f, 0x07);
    modify32(0x0c04, 0xff, 0x11);                              /* one aerial, each way */
    put8(0x0522, 0);
    put16(0x06a4, 0xffff);
    put16(0x06a0, 0xffff);
    modify32(0x0c50, 0x7f, 0x1e);
    return broken ? -1 : 0;
}

/* 20 MHz wide, on channel 1 to 13 */
static void tune(int channel)
{
    put8(0x0603, get8(0x0603) | 0x04);
    modify32(0x0800, 1, 0);
    modify32(0x0900, 1, 0);
    rf_put(0x18, (rf_get(0x18) & ~0x3ffu) | (uint32_t)channel);
    rf_put(0x18, rf_get(0x18) | 0xc00);
}

/* ---- what is heard ------------------------------------------------------------------------------------------------ */

static uint32_t word(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* the received power from the baseband's report: CCK (the four slowest rates) reports gains, OFDM the power */
static int signal_of(const uint8_t *report, int rate)
{
    static const int8_t lna[8] = { 29, 20, 12, 3, -6, -15, -24, -33 };

    if (rate < 4)
        return lna[report[5] >> 5] - 2 * (report[5] & 0x1f);
    return (report[4] >> 1 & 0x7f) - 110;
}

/* a beacon or an answer to a probe: who it is, and how to join */
static void announce(const uint8_t *f, int length, int channel, int signal, h6_wifi_network_t *found, int *count,
                     int most)
{
    h6_wifi_network_t n;
    int i, rsn = 0, wpa = 0, sae = 0, psk = 0;

    if (length < 36 || (f[0] != 0x80 && f[0] != 0x50))
        return;
    for (i = 0; i < 33; i++)
        n.ssid[i] = 0;
    for (i = 0; i < 6; i++)
        n.bssid[i] = f[16 + i];
    n.channel = (uint8_t)channel;
    n.signal = (int8_t)(signal < -127 ? -127 : signal > 0 ? 0 : signal);

    for (int at = 36; at + 2 <= length && at + 2 + f[at + 1] <= length; at += 2 + f[at + 1]) {
        int id = f[at], len = f[at + 1];
        const uint8_t *v = f + at + 2;

        if (id == 0 && len <= 32)
            for (i = 0; i < len; i++)
                n.ssid[i] = (char)(v[i] >= 0x20 && v[i] != 0x7f ? v[i] : v[i] ? '?' : 0);
        else if (id == 3 && len == 1)
            n.channel = v[0];           /* heard from a neighbouring channel: this is its own */
        else if (id == 48 && len >= 8) {
            rsn = 1;
            int pairs = v[6] | v[7] << 8, p = 8 + 4 * pairs;
            if (p + 2 <= len)
                for (int k = v[p] | v[p + 1] << 8, q = p + 2; k-- && q + 4 <= len; q += 4) {
                    sae |= v[q + 3] == 8;
                    psk |= v[q + 3] == 2 || v[q + 3] == 6;
                }
        } else if (id == 221 && len >= 4 && v[0] == 0x00 && v[1] == 0x50 && v[2] == 0xf2 && v[3] == 0x01)
            wpa = 1;
    }
    n.security = rsn ? sae && !psk ? H6_WIFI_WPA3 : H6_WIFI_WPA2 : wpa ? H6_WIFI_WPA :
                 f[34] & 0x10 ? H6_WIFI_WEP : H6_WIFI_OPEN;

    for (i = 0; i < *count; i++) {
        int same = 0;
        while (same < 6 && found[i].bssid[same] == n.bssid[same])
            same++;
        if (same == 6)
            break;
    }
    if (i == *count) {
        if (*count >= most)
            return;
        (*count)++;
    } else if (found[i].signal > n.signal) {
        return;                         /* keep what was heard best */
    }
    found[i] = n;
}

typedef struct {
    const uint8_t *frame;               /* the 802.11 frame, without its check */
    int length, signal;
} packet_t;

/* the next good packet of a transfer, which data and length then pass: 1, or 0 when there are no more */
static int next_packet(const uint8_t **data, int *length, packet_t *packet)
{
    while (*length >= 24) {
        const uint8_t *d = *data;
        uint32_t d0 = word(d), packets = d[10], size = d0 & 0x3fff;
        uint32_t info = (d0 >> 16 & 0xf) * 8, shift = d0 >> 24 & 3;
        uint32_t end = 24 + info + shift + size;

        if (end > (uint32_t)*length)
            break;
        int bad = d0 >> 14 & 3, report = (word(d + 12) >> 14 & 3) != 0;
        uint32_t step = (end + 127) & ~127u;    /* the next of several in one transfer */
        if (packets < 2 || step >= (uint32_t)*length) {
            *length = 0;
        } else {
            *data += step;
            *length -= (int)step;
        }
        if (!bad && report) {
            counts.reports++;
            for (uint32_t i = 0; i < sizeof counts.report; i++)
                counts.report[i] = i < size ? d[24 + info + shift + i] : 0;
        }
        if (!bad && !report && size >= 4) {
            packet->signal = d0 >> 26 & 1 && info >= 8 ? signal_of(d + 24, d[12] & 0x3f) : -127;
            packet->frame = d + 24 + info + shift;
            packet->length = (int)size - 4;
            return 1;
        }
    }
    *length = 0;
    return 0;
}

void h6_wifi_heard(const uint8_t *data, int length, int channel, h6_wifi_network_t *found, int *count, int most)
{
    packet_t p;

    while (next_packet(&data, &length, &p))
        announce(p.frame, p.length, channel, p.signal, found, count, most);
}

int h6_wifi_scan(h6_wifi_network_t *found, int most)
{
    int count = 0;

    broken = 0;
    for (int channel = 1; channel <= 13 && !broken; channel++) {
        tune(channel);
        uint64_t until_us = bus->now_us(bus->ctx) + 250000;    /* beacons are about 100 ms apart */
        while (bus->now_us(bus->ctx) < until_us) {
            const uint8_t *data;
            int got = bus->receive(bus->ctx, &data, 20000);
            if (got > 0)
                h6_wifi_heard(data, got, channel, found, &count, most);
        }
    }
    for (int i = 1; i < count; i++)
        for (int k = i; k > 0 && found[k].signal > found[k - 1].signal; k--) {
            h6_wifi_network_t t = found[k];
            found[k] = found[k - 1];
            found[k - 1] = t;
        }
    return count;
}

/* ---- joined to a network ------------------------------------------------------------------------------------------ */

#define DESCRIPTOR      32

static h6_sta_t sta;
static int joining, data_rate, management_rate;
static const uint8_t *waiting;          /* packets of the last transfer not yet looked at */
static int waiting_length;

/* the factory's transmit power for the channel, at every rate: it is what the adapter was approved with */
static void transmit_power(int channel)
{
    int group = channel < 3 ? 0 : channel < 6 ? 1 : channel < 9 ? 2 : channel < 12 ? 3 : 4;
    uint32_t cck = cck_power[group], ofdm = ofdm_power[group];

    if (cck > 0x3f)
        cck = 0x24;                     /* none written at the factory: a middling one */
    if (ofdm > 0x3f)
        ofdm = 0x24;
    modify32(0x0e08, 0x0000ff00u, cck << 8);
    modify32(0x086c, 0xffffff00u, cck * 0x01010100u);
    put32(0x0e00, ofdm * 0x01010101u);
    put32(0x0e04, ofdm * 0x01010101u);
    put32(0x0e10, ofdm * 0x01010101u);
    put32(0x0e14, ofdm * 0x01010101u);
    counts.trim = crystal_trim;
    counts.cck = (uint8_t)cck;
    counts.ofdm = (uint8_t)ofdm;
}

/* what sending needs, which listening did not */
static void set_up_to_send(void)
{
    put32(0x0440, (get32(0x0440) & ~0xfffffu) | 0x15f);        /* rates answered with: 1 to 11, 6, 12, 24 */
    put8(0x0480, 8);
    put16(0x0428, 0x100a);                                     /* the pauses between frames */
    put16(0x063a, 0x100a);
    put16(0x0514, 0x100a);
    put16(0x0516, 0x100a);
    put16(0x042a, 0x3030);                                     /* tries */
    put32(0x0508, 0x005ea42b);                                 /* how each queue takes its turn */
    put32(0x050c, 0x0000a44f);
    put32(0x0504, 0x005ea324);
    put32(0x0500, 0x002fa226);
    put32(0x0430, 0x00000000);                                 /* the rates fallen back to */
    put32(0x0434, 0x10080404);
    put32(0x0438, 0x04030201);
    put32(0x043c, 0x08070605);
    put8(0x0640, 0x40);
    put8(0x051b, 9);
    put8(0x0423, 0xff);
    put8(0x055d, 0xff);
    put8(0x04ec, get8(0x04ec) | 0x03);                         /* reports on what was sent */
    put8(0x04ed, 0x02);
    put16(0x04f0, 0xcdf0);
    modify8(0x00a3, 0x07, 0);                                  /* no dozing */
    modify32(0x0420, 0, 1u << 12);                             /* management frames are acknowledged */
}

static void transmit(void *ctx, const uint8_t *frame, int length, int kind)
{
    static uint8_t out[DESCRIPTOR + H6_STA_FRAME_MOST] __attribute__((aligned(64)));
    int data = kind == H6_STA_DATA, everyone = frame[4] & 1;
    uint32_t dw[8] = { 0 };

    (void)ctx;
    if (length > H6_STA_FRAME_MOST)
        return;
    dw[0] = (uint32_t)length | (uint32_t)DESCRIPTOR << 16 | (uint32_t)(0x8c | everyone) << 24;
    dw[1] = (data ? 0x00u : 0x12u) << 8;                       /* best effort, or management's queue */
    dw[2] = 1u << 16 | (data ? 0 : 1u << 19);                  /* on its own; report on the joining ones */
    dw[3] = (uint32_t)(frame[22] >> 4 | frame[23] << 4) << 16; /* the sequence number */
    dw[4] = 1u << 8;                                           /* at the rate given here */
    dw[5] = (data ? (uint32_t)data_rate | 0x0001ff00u : (uint32_t)management_rate) | 1u << 17 | 12u << 18;
    uint16_t sum = 0;
    for (int i = 0; i < 8; i++) {
        for (int k = 0; k < 4; k++)
            out[4 * i + k] = (uint8_t)(dw[i] >> (8 * k));
        sum ^= (uint16_t)(dw[i] ^ dw[i] >> 16);
    }
    out[28] = (uint8_t)sum;
    out[29] = (uint8_t)(sum >> 8);
    for (int i = 0; i < length; i++)
        out[DESCRIPTOR + i] = frame[i];
    if (bus->send(bus->ctx, data && bus->out_pipes > 1 ? 1 : 0, out, DESCRIPTOR + length))
        counts.refused++;
    else
        counts.sent++;
}

static uint32_t now_ms(void)
{
    return (uint32_t)(bus->now_us(bus->ctx) / 1000);
}

void h6_wifi_join(const h6_wifi_network_t *network, const char *passphrase, uint64_t seed)
{
    uint8_t psk[32];
    int n = 0;

    while (n < 32 && network->ssid[n])
        n++;
    broken = 0;
    tune(network->channel);
    transmit_power(network->channel);
    set_up_to_send();
    for (int i = 0; i < 6; i++) {
        put8((uint16_t)(0x0610 + i), own_address[i]);
        put8((uint16_t)(0x0618 + i), network->bssid[i]);
    }
    put8(0x0102, (get8(0x0102) & 0x0c) | 2);                   /* a station */
    data_rate = network->signal > -60 ? 0x0b : network->signal > -70 ? 0x08 : 0x04;    /* 54, 24 or 6 Mbps */
    h6_wpa_psk(passphrase, (const uint8_t *)network->ssid, (uint32_t)n, psk);
    waiting_length = 0;
    joining = 1;
    sta.send = transmit;
    h6_sta_start(&sta, own_address, network->bssid, (const uint8_t *)network->ssid, n, psk, seed, now_ms());
}

int h6_wifi_joining(void)
{
    return joining;
}

int h6_wifi_joined(void)
{
    return joining && sta.state == H6_STA_UP;
}

const char *h6_wifi_trouble(void)
{
    return joining ? sta.trouble : 0;
}

void h6_wifi_address(uint8_t mac[6])
{
    for (int i = 0; i < 6; i++)
        mac[i] = own_address[i];
}

int h6_wifi_receive(uint8_t *ether, int most)
{
    packet_t p;

    if (!joining)
        return 0;
    h6_sta_tick(&sta, now_ms());
    for (int n = 0; n < 8; n++) {                              /* beacons must not hold the caller for ever */
        if (!waiting_length) {
            waiting_length = bus->receive(bus->ctx, &waiting, 0);
            if (waiting_length <= 0) {
                waiting_length = 0;
                return 0;
            }
        }
        while (next_packet(&waiting, &waiting_length, &p)) {
            if (p.length >= 24) {
                int from = 0, to = 0;
                while (from < 6 && p.frame[10 + from] == sta.bssid[from])
                    from++;
                while (to < 6 && p.frame[4 + to] == own_address[to])
                    to++;
                counts.heard += from == 6;
                counts.to_us += from == 6 && to == 6;
            }
            int got = h6_sta_receive(&sta, p.frame, p.length, ether, most);
            if (got)
                return got;
        }
    }
    return 0;
}

void h6_wifi_counts(h6_wifi_counts_t *out)
{
    *out = counts;
}

void h6_wifi_probe(int rate, uint32_t *to_us, uint32_t *others)
{
    static const uint8_t rates[] = { 0, 0, 1, 8, 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24 };
    static uint8_t ask[24 + sizeof rates];
    uint32_t filter = get32(0x0608);

    *to_us = *others = 0;
    ask[0] = 0x40;                                             /* a probe request, to everyone, for any name */
    for (int i = 0; i < 6; i++) {
        ask[4 + i] = ask[16 + i] = 0xff;
        ask[10 + i] = own_address[i];
    }
    for (uint32_t i = 0; i < sizeof rates; i++)
        ask[24 + i] = rates[i];
    put32(0x0608, filter | 1);                                 /* take in what is addressed to others too */
    management_rate = rate;
    for (int round = 0; round < 5 && !broken; round++) {
        transmit(0, ask, sizeof ask, H6_STA_MANAGEMENT);
        uint64_t until_us = bus->now_us(bus->ctx) + 100000;
        while (bus->now_us(bus->ctx) < until_us) {
            const uint8_t *data;
            packet_t p;
            int got = bus->receive(bus->ctx, &data, 10000);
            while (got > 0 && next_packet(&data, &got, &p)) {
                if (p.length < 24 || p.frame[0] != 0x50)
                    continue;
                int same = 0;
                while (same < 6 && p.frame[4 + same] == own_address[same])
                    same++;
                if (same == 6)
                    (*to_us)++;
                else
                    (*others)++;
            }
        }
    }
    management_rate = 0;
    waiting_length = 0;
    put32(0x0608, filter);
}

int h6_wifi_send(const uint8_t *ether, int length)
{
    return joining ? h6_sta_send(&sta, ether, length) : -1;
}
