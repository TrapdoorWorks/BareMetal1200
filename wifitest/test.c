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
        CHECK(len <= 196 && addr - 0x1000 + len <= 4096 && (regs[0x80] & 1));
        memcpy(pages[regs[0x82] & 7] + addr - 0x1000, buf, (size_t)len);
        return len;
    }
    memcpy(regs + addr, buf, (size_t)len);
    regs[0x05] &= (uint8_t)~1;                      /* MAC enable falls at once */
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

static int wake(h6_wifi_info_t *info, const char **why)
{
    const h6_wifi_bus_t bus = { reg, wait_us, 0 };
    memset(regs, 0, sizeof regs);
    memset(pages, 0, sizeof pages);
    regs[0x06] = 0x02;
    transfers = 0;
    return h6_wifi_wake(&bus, firmware, sizeof firmware, info, why);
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

    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
