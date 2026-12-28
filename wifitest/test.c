/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * h6/wifi_h6.c against a model of the chip: the firmware arrives whole, page by page, the address comes out of the
 * packed settings memory, and a chip that does not answer is said to.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wifi_h6.h"

static uint8_t regs[0x10000], efuse[512], pages[8][4096], firmware[32 + 15230];
static int transfers, die_after, never_starts, checks, failures;
static int most_block = 196;            /* bytes of firmware to a transfer */

#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static int reg(void *ctx, int write, uint16_t addr, void *buf, int len)
{
    (void)ctx;
    if (die_after && ++transfers > die_after)
        return -1;
    if (!write) {
        memcpy(buf, regs + addr, (size_t)len);
        return len;
    }
    if (addr >= 0x1000 && addr < 0x2000) {
        CHECK(len <= most_block && addr - 0x1000 + len <= 4096 && (regs[0x80] & 1));
        memcpy(pages[regs[0x82] & 7] + addr - 0x1000, buf, (size_t)len);
        return len;
    }
    memcpy(regs + addr, buf, (size_t)len);
    if (addr == 0x1e0)
        regs[0x1e3] &= 0x3f;                        /* a page link is taken at once */
    regs[0x05] &= (uint8_t)~1;                      /* MAC enable falls at once */
    regs[0x04] |= 0x02;                             /* the RTL8188CUS's settings are read */
    regs[0x601] = 0;
    regs[0x06] |= 0x02;                             /* power ready */
    if (addr == 0x33 && !(regs[0x33] & 0x80)) {     /* an efuse byte asked for */
        uint32_t at = regs[0x31] | (regs[0x32] & 3) << 8;
        regs[0x30] = efuse[at];
        regs[0x33] |= 0x80;
    }
    if (addr == 0x80 && len == 2 && !(regs[0x80] & 1))
        regs[0x80] |= 4;                            /* download over: the sum is right */
    if (addr == 0x02 && (regs[0x03] & 4) && (regs[0x80] & 2) && !never_starts)
        regs[0x80] |= 0x40;                         /* the processor reset with the code ready: it starts */
    return len;
}

static void wait_us(void *ctx, uint32_t us)
{
    (void)ctx;
    (void)us;
}

/* put n bytes (a multiple of 8) at map offset into the packed memory */
static uint32_t pack(uint32_t at, uint32_t offset, const uint8_t *bytes)
{
    uint32_t section = offset / 8;
    if (section < 15) {
        efuse[at++] = (uint8_t)(section << 4);
    } else {
        efuse[at++] = (uint8_t)(((section & 7) << 5) | 0x0f);
        efuse[at++] = (uint8_t)((section >> 3) << 4);
    }
    memcpy(efuse + at, bytes, 8);
    return at + 8;
}

static uint8_t air[512];
static int air_length;
static uint64_t clock_us;

static int receive(void *ctx, const uint8_t **data, uint32_t timeout_us)
{
    (void)ctx;
    clock_us += timeout_us;
    *data = air;
    return air_length;
}

static uint64_t now_us(void *ctx)
{
    (void)ctx;
    return clock_us;
}

/* a received beacon at air + at: its transfer length */
static int beacon(int at, const char *name, int bssid, int channel, int security, int packets)
{
    uint8_t *d = air + at, *f = d + 24 + 32;
    int n = 36, len = (int)strlen(name);

    memset(d, 0, 24 + 32 + 128);
    f[0] = 0x80;
    f[21] = (uint8_t)bssid;
    f[34] = security ? 0x10 : 0;
    f[n++] = 0;
    f[n++] = (uint8_t)len;
    memcpy(f + n, name, (size_t)len);
    n += len;
    f[n++] = 3;
    f[n++] = 1;
    f[n++] = (uint8_t)channel;
    if (security == H6_WIFI_WPA2 || security == H6_WIFI_WPA3) {
        static const uint8_t rsn[20] = { 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 2, 0, 0 };
        f[n++] = 48;
        f[n++] = 20;
        memcpy(f + n, rsn, 20);
        if (security == H6_WIFI_WPA3)
            f[n + 17] = 8;
        n += 20;
    }
    int size = n + 4;
    d[0] = (uint8_t)size;
    d[1] = (uint8_t)(size >> 8);
    d[2] = 4;                                       /* 32 bytes of signal report */
    d[3] = 1 << 2;                                  /* and it is there */
    d[10] = (uint8_t)packets;
    d[12] = 4;                                      /* an OFDM rate */
    d[28] = 100;                                    /* -60 dBm */
    return 24 + 32 + size;
}

static void listening(void)
{
    static h6_wifi_network_t found[4];
    const char *why = 0;
    int count = 0;

    int first = beacon(0, "Home", 1, 6, H6_WIFI_WPA2, 2);
    int next = (first + 127) & ~127;
    int total = next + beacon(next, "", 2, 11, H6_WIFI_OPEN, 0);
    h6_wifi_heard(air, total, 6, found, &count, 4);
    CHECK(count == 2 && !strcmp(found[0].ssid, "Home") && found[0].channel == 6 && found[0].security == H6_WIFI_WPA2);
    CHECK(found[0].signal == -60 && found[0].bssid[5] == 1);
    CHECK(!found[1].ssid[0] && found[1].channel == 11 && found[1].security == H6_WIFI_OPEN);

    for (int cut = 0; cut < total; cut++) {         /* short and damaged transfers are only ignored */
        uint8_t *copy = malloc((size_t)cut + 1);
        memcpy(copy, air, (size_t)cut);
        h6_wifi_heard(copy, cut, 1, found, &count, 4);
        free(copy);
    }
    for (int i = 0; i < 20000; i++) {
        uint8_t junk[200];
        for (int k = 0; k < 200; k++)
            junk[k] = (uint8_t)rand();
        junk[1] &= 0x01;
        junk[24 + (junk[2] & 15) * 8 < 200 ? 24 + (junk[2] & 15) * 8 : 0] = 0x80;
        h6_wifi_heard(junk, 200, 1, found, &count, 4);
    }
    CHECK(count <= 4);

    air_length = beacon(0, "Secure", 3, 1, H6_WIFI_WPA3, 0);
    CHECK(!h6_wifi_radio(&why));
    count = h6_wifi_scan(found, 4);
    CHECK(count == 1 && !strcmp(found[0].ssid, "Secure") && found[0].security == H6_WIFI_WPA3);
}

static int sent_pipe, sent_length;
static uint8_t sent[2048];

static int air_send(void *ctx, int pipe, const uint8_t *data, int length)
{
    (void)ctx;
    sent_pipe = pipe;
    sent_length = length;
    memcpy(sent, data, (size_t)length);
    return 0;
}

/* joining starts: the first frame has a descriptor whose words cancel out, and the chip has the addresses */
static void sending(const uint8_t *mac)
{
    h6_wifi_network_t network = { "Home", { 2, 0, 0, 0, 0, 10 }, 6, -50, H6_WIFI_WPA2 };
    uint8_t own[6], ether[64];

    h6_wifi_join(&network, "correct horse", 5);
    CHECK(h6_wifi_joining() && !h6_wifi_joined() && !h6_wifi_trouble());
    CHECK(sent_pipe == 0 && sent_length == 32 + 30 && sent[0] == 30 && sent[2] == 32 && sent[3] == 0x8c);
    CHECK(sent[5] == 0x12 && sent[32] == 0xb0);
    unsigned sum = 0;
    for (int i = 0; i < 32; i += 2)
        sum ^= sent[i] | sent[i + 1] << 8;
    CHECK(!sum);
    h6_wifi_address(own);
    CHECK(!memcmp(own, mac, 6) && !memcmp(regs + 0x610, mac, 6) && !memcmp(regs + 0x618, network.bssid, 6));
    CHECK((regs[0x102] & 3) == 2);
    air_length = 0;
    CHECK(h6_wifi_receive(ether, sizeof ether) == 0 && h6_wifi_send(ether, 60) == -1);
}

static int wake(h6_wifi_info_t *info, const char **why)
{
    static const h6_wifi_bus_t bus = { reg, wait_us, receive, now_us, 2, air_send, 0, 0 };
    memset(regs, 0, sizeof regs);
    memset(pages, 0, sizeof pages);
    regs[0x06] = 0x02;
    transfers = 0;
    return h6_wifi_wake(&bus, firmware, sizeof firmware, info, why);
}

/* the older RTL8188CUS: its own settings memory, firmware, transmit memory and descriptor */
static void older_chip(void)
{
    static const h6_wifi_bus_t bus = { reg, wait_us, receive, now_us, 2, air_send, 0, H6_WIFI_8188CUS };
    static const uint8_t id[8] = { 0x29, 0x81, 0, 0, 0, 0, 0, 0 };
    static const uint8_t a[8] = { 9, 9, 9, 9, 9, 9, 0x00, 0xe0 }, b[8] = { 0x4c, 0x81, 0x76, 0x01, 9, 9, 9, 9 };
    static const uint8_t mac[6] = { 0x00, 0xe0, 0x4c, 0x81, 0x76, 0x01 };
    static const uint8_t power[8] = { 9, 9, 0x2a, 0x2b, 0x2c, 9, 9, 9 };
    static const uint8_t ht40[8] = { 0x26, 0x27, 0x28, 9, 9, 9, 9, 9 };
    static const uint8_t diffs[8] = { 9, 0x22, 0x22, 0x22, 0x33, 0x33, 0x33, 9 };
    h6_wifi_info_t info;
    const char *why = 0;
    uint8_t own[6];

    memset(efuse, 0xff, sizeof efuse);
    uint32_t at = pack(0, 0, id);
    at = pack(at, 0x10, a);                         /* the address is at 0x16 */
    at = pack(at, 0x18, b);
    at = pack(at, 0x58, power);                     /* CCK power from 0x5a, the rest from 0x60 */
    at = pack(at, 0x60, ht40);
    pack(at, 0x68, diffs);
    firmware[0] = 0xc1;
    firmware[1] = 0x88;

    memset(regs, 0, sizeof regs);
    memset(pages, 0, sizeof pages);
    regs[0x06] = 0x02;
    regs[0x04] = 0x02;
    regs[0xfe66] = 0x10;                            /* a normal queue's pipe, */
    regs[0xfe67] = 0;
    most_block = 128;
    CHECK(!h6_wifi_wake(&bus, firmware, sizeof firmware, &info, &why));
    CHECK(!memcmp(info.mac, mac, 6) && !memcmp(pages, firmware + 32, sizeof firmware - 32));
    CHECK(regs[0x117] == 0x27 && regs[0x203] & 0x80 && regs[0x214] == 0x1c);
    CHECK(!h6_wifi_radio(&why));
    CHECK(regs[0x424] == 0xf9 && regs[0x114] == 0xf9 && regs[0x522] == 0);

    h6_wifi_network_t network = { "Home", { 2, 0, 0, 0, 0, 10 }, 6, -50, H6_WIFI_WPA2 };
    h6_wifi_join(&network, "correct horse", 5);
    CHECK(sent_length == 32 + 30 && sent[5] == 0x12 && sent[4] == 0x40 && sent[11] == 0 && sent[31] == 0);
    unsigned sum = 0;
    for (int i = 0; i < 32; i += 2)
        sum ^= sent[i] | sent[i + 1] << 8;
    CHECK(!sum);
    h6_wifi_address(own);
    CHECK(!memcmp(own, mac, 6));
    /* channel 6 is the second group: CCK 0x2b, and the faster rates from 0x27 with +2 for HT */
    CHECK(regs[0xe09] == 0x2b && regs[0xe10] == 0x27 + 2 + 0x0e && regs[0xe00] == 0x27 + 3 + 0x0c);
    h6_wifi_leave();

    never_starts = 1;
    CHECK(h6_wifi_wake(&bus, firmware, sizeof firmware, &info, &why) == -1 &&
          !strncmp(why, "the firmware did not start: dl ", 31) && strstr(why, " cfg 00000000 ok 0"));
    never_starts = 0;

    firmware[0] = 0xe1;
    CHECK(h6_wifi_wake(&bus, firmware, sizeof firmware, &info, &why) == -1 &&
          !strcmp(why, "that is not the firmware for this chip"));
    firmware[0] = 0xc1;
    regs[0xf3] = 0x08;                              /* two aerials */
    CHECK(h6_wifi_wake(&bus, firmware, sizeof firmware, &info, &why) == -1 &&
          !strcmp(why, "this kind of RTL8192CU is not supported"));
    regs[0xf3] = 0;
}

int main(void)
{
    static const uint8_t id[8] = { 0x29, 0x81, 0, 0, 0, 0, 0, 0 };
    static const uint8_t a[8] = { 9, 9, 9, 9, 9, 9, 9, 0x74 }, b[8] = { 0xda, 0x38, 0x11, 0x22, 0x33, 9, 9, 9 };
    static const uint8_t mac[6] = { 0x74, 0xda, 0x38, 0x11, 0x22, 0x33 };
    h6_wifi_info_t info;
    const char *why = 0;

    memset(efuse, 0xff, sizeof efuse);
    uint32_t at = pack(0, 0, id);
    at = pack(at, 0xd0, a);                         /* the address crosses two sections, both above 15 */
    pack(at, 0xd8, b);
    srand(1);
    for (unsigned i = 0; i < sizeof firmware; i++)
        firmware[i] = (uint8_t)rand();
    firmware[0] = 0xe1;
    firmware[1] = 0x88;
    firmware[4] = 0x1c;
    firmware[5] = 0;

    CHECK(!wake(&info, &why));
    CHECK(!memcmp(info.mac, mac, 6) && info.version == 0x1c);
    CHECK(!memcmp(pages, firmware + 32, sizeof firmware - 32));
    CHECK(regs[0x80] & 0x40);
    listening();
    sending(mac);

    never_starts = 1;
    CHECK(wake(&info, &why) == -1 && !strcmp(why, "the firmware did not start"));
    never_starts = 0;

    for (die_after = 1; die_after < 300; die_after += 7)
        CHECK(wake(&info, &why) == -1);
    die_after = 0;

    firmware[1] = 0x92;
    CHECK(wake(&info, &why) == -1 && !strcmp(why, "that is not the firmware for this chip"));
    firmware[1] = 0x88;
    efuse[0] = 0xff;
    CHECK(wake(&info, &why) == -1 && !strcmp(why, "the chip's settings do not look right"));

    older_chip();

    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
