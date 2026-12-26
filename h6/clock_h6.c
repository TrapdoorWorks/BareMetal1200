/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The A1200's clock chip (rtc_h6.c) with a time behind it. The H6 board has no battery, so the time comes from the
 * network (NTP, net/) and the time zone from baremetal/time.txt, one line such as utc=-05:00. There is no summer time:
 * the zone is changed by hand. The chips' lock is held around all of this.
 */

#include <stdint.h>

#include "clock_h6.h"
#include "net/net_lwip.h"
#include "rtc_h6.h"

#define ZONE_MIN    (-12 * 60)
#define ZONE_MAX    (14 * 60)
#define DAY         86400u

static int zone, known;

/* seconds since power on */
static uint64_t now(void)
{
    uint64_t count, hz;
    __asm__ volatile("mrs %0, cntpct_el0; mrs %1, cntfrq_el0" : "=r"(count), "=r"(hz));
    return count / hz;
}

int h6_clock_zone(void)
{
    return zone;
}

void h6_clock_zone_set(int minutes)
{
    if (minutes < ZONE_MIN || minutes > ZONE_MAX)
        return;
    if (known)
        h6_rtc_set(h6_rtc_seconds(now()) + (uint32_t)((minutes - zone) * 60), now());
    zone = minutes;
}

static int digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : -1;
}

void h6_clock_load(const char *t, uint32_t size)
{
    /* utc=+HH:MM */
    if (size < 10 || t[0] != 'u' || t[1] != 't' || t[2] != 'c' || t[3] != '=' || (t[4] != '+' && t[4] != '-') ||
        t[7] != ':' || digit(t[5]) < 0 || digit(t[6]) < 0 || digit(t[8]) < 0 || digit(t[9]) < 0)
        return;
    int minutes = (digit(t[5]) * 10 + digit(t[6])) * 60 + digit(t[8]) * 10 + digit(t[9]);
    h6_clock_zone_set(t[4] == '-' ? -minutes : minutes);
}

/* "+05:30" at out: 6 characters */
static void offset_text(char *out)
{
    int m = zone < 0 ? -zone : zone;

    out[0] = zone < 0 ? '-' : '+';
    out[1] = (char)('0' + m / 600);
    out[2] = (char)('0' + m / 60 % 10);
    out[3] = ':';
    out[4] = (char)('0' + m % 60 / 10);
    out[5] = (char)('0' + m % 10);
}

int h6_clock_file(char out[H6_CLOCK_FILE])
{
    out[0] = 'u', out[1] = 't', out[2] = 'c', out[3] = '=';
    offset_text(out + 4);
    out[10] = '\n';
    return 11;
}

void h6_clock_zone_text(char out[12])
{
    out[0] = 'U', out[1] = 'T', out[2] = 'C';
    offset_text(out + 3);
    out[9] = 0;
}

static char *two(char *out, uint32_t v)
{
    *out++ = (char)('0' + v / 10 % 10);
    *out++ = (char)('0' + v % 10);
    return out;
}

void h6_clock_text(char out[20])
{
    if (!known) {
        const char *t = "not set";
        while ((*out++ = *t++))
            ;
        return;
    }
    uint32_t seconds = h6_rtc_seconds(now());
    uint32_t days = seconds / DAY, rest = seconds % DAY, year = 1978, month = 0;

    for (;;) {
        uint32_t length = year % 4 ? 365 : 366;        /* right from 1978 to 2099 */
        if (days < length)
            break;
        days -= length;
        year++;
    }
    for (;;) {
        static const uint8_t lengths[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        uint32_t length = lengths[month] + (month == 1 && !(year % 4));
        if (days < length)
            break;
        days -= length;
        month++;
    }
    out = two(two(out, year / 100), year);
    *out++ = '-';
    out = two(out, month + 1);
    *out++ = '-';
    out = two(out, days + 1);
    *out++ = ' ';
    out = two(out, rest / 3600);
    *out++ = ':';
    out = two(out, rest / 60 % 60);
    *out = 0;
}

void h6_clock_poll(void)
{
    uint32_t seconds;

    if (h6_net_time(zone, &seconds)) {
        h6_rtc_set(seconds, now());
        known = 1;
    }
}

int h6_clock_known(void)
{
    return known;
}

uint32_t h6_clock_seconds(void)
{
    return known ? h6_rtc_seconds(now()) : 0;
}

void h6_clock_reset(void)
{
    h6_rtc_reset(now());
}

int h6_clock_address(uint64_t far)
{
    return known && h6_rtc_address(far);
}

uint64_t h6_clock_read(uint32_t addr, int size)
{
    return h6_rtc_read(addr, size, now());
}

void h6_clock_write(uint32_t addr, uint64_t value, int size)
{
    h6_rtc_write(addr, value, size, now());
}
