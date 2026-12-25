/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The A1200's battery backed clock, an OKI MSM6242B, as Kickstart's battclock.resource sees it. The H6 board has no
 * clock of its own to stand behind it, so the time is what h6_rtc_set was given plus the time gone by since, both from
 * the caller. Nothing here touches the H6, so the file also builds on a PC (rtctest/).
 *
 * The addresses, 0xDC0000-0xDCFFFF: sixteen registers of four bits, one every four bytes, in the low half of the byte
 * at offset 3 (offset 1 answers too).
 *   0-5  seconds, minutes, hours, each ones then tens
 *   6-B  day, month, year, each ones then tens
 *   C    day of the week, 0 = Sunday
 *   D    bit 0 HOLD, bit 1 BUSY (never set here)
 *   E    interrupt control: kept, but no interrupt is made
 *   F    bit 0 reset, bit 1 STOP, bit 2 24 hour
 *
 * While HOLD or STOP is set the digits stand still and may be written; what was written becomes the time when the bit
 * is cleared. STOP also stops the clock, HOLD does not.
 */

#include <stdint.h>

#include "rtc_h6.h"

#define HOLD            0x01            /* register D */
#define BUSY            0x02
#define ADJUST          0x08            /* 30 second adjust: not done, reads clear */
#define STOP            0x02            /* register F */
#define H24             0x04
#define PM              0x04            /* hour tens, in 12 hour mode */

#define DAY             86400u

enum { S1, S10, MI1, MI10, H1, H10, D1, D10, MO1, MO10, Y1, Y10, WEEK, CD, CE, CF, DIGITS = WEEK };

static struct {
    uint32_t base;                      /* the time at "at"; under STOP, the time */
    uint64_t at;
    uint8_t d, e, f;
    uint8_t digit[DIGITS];              /* what shows under HOLD or STOP */
    uint8_t written, changed;
} rtc = { .f = H24 };

static int leap(uint32_t year)
{
    return !(year % 4) && (year % 100 || !(year % 400));
}

static uint32_t month_days(uint32_t year, uint32_t month)
{
    static const uint8_t days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

    return days[month - 1] + (month == 2 && leap(year));
}

static void hour_digits(uint32_t hour, uint8_t *digit)
{
    uint8_t pm = 0;

    if (!(rtc.f & H24)) {
        pm = hour >= 12 ? PM : 0;
        hour = hour % 12 ? hour % 12 : 12;
    }
    digit[H1] = hour % 10;
    digit[H10] = hour / 10 | pm;
}

static uint32_t hour_of(const uint8_t *digit)
{
    uint32_t hour = (digit[H10] & 3) * 10 + digit[H1];

    if (!(rtc.f & H24))
        hour = hour % 12 + (digit[H10] & PM ? 12 : 0);
    return hour;
}

static void two(uint8_t *digit, uint32_t value)
{
    digit[0] = value % 10;
    digit[1] = value / 10;
}

/* seconds since 1978 as the digits of registers 0-B */
static void split(uint32_t time, uint8_t *digit)
{
    uint32_t days = time / DAY, rest = time % DAY, year = 1978, month = 1;

    while (days >= 365u + leap(year))
        days -= 365u + leap(year++);
    while (days >= month_days(year, month))
        days -= month_days(year, month++);

    two(digit + S1, rest % 60);
    two(digit + MI1, rest / 60 % 60);
    hour_digits(rest / 3600, digit);
    two(digit + D1, days + 1);
    two(digit + MO1, month);
    two(digit + Y1, year % 100);
}

/* the year the digits mean: AROS counts on past 99, with a tens digit of 10 or more */
static uint32_t year_of(const uint8_t *digit)
{
    uint32_t year = digit[Y10] * 10 + digit[Y1];

    return year < 78 ? 2000 + year : 1900 + year;
}

static uint32_t days_of(const uint8_t *digit)
{
    uint32_t year = year_of(digit);
    uint32_t month = digit[MO10] * 10 + digit[MO1];
    uint32_t day = digit[D10] * 10 + digit[D1];
    uint32_t days = 0;

    /* a date that does not exist: keep the month in range, and let too many days run into the next one */
    month = month < 1 ? 1 : month > 12 ? 12 : month;
    day = day < 1 ? 1 : day;

    for (uint32_t y = 1978; y < year; y++)
        days += 365u + leap(y);
    for (uint32_t m = 1; m < month; m++)
        days += month_days(year, m);
    return days + day - 1;
}

static uint32_t join(const uint8_t *digit)
{
    return days_of(digit) * DAY + hour_of(digit) * 3600 + (digit[MI10] * 10 + digit[MI1]) * 60 +
           digit[S10] * 10 + digit[S1];
}

static int latched(void)
{
    return rtc.d & HOLD || rtc.f & STOP;
}

uint32_t h6_rtc_seconds(uint64_t now)
{
    return rtc.f & STOP ? rtc.base : rtc.base + (uint32_t)(now - rtc.at);
}

static void put(uint32_t time, uint64_t now)
{
    rtc.base = time;
    rtc.at = now;
}

void h6_rtc_set(uint32_t seconds, uint64_t now)
{
    put(seconds, now);
    rtc.written = rtc.changed = 0;
    if (latched())
        split(seconds, rtc.digit);
}

void h6_rtc_reset(uint64_t now)
{
    if (rtc.f & STOP)
        rtc.at = now;                   /* a stopped clock goes on from here */
    rtc.d = rtc.e = 0;
    rtc.f = H24;
    rtc.written = 0;
}

int h6_rtc_changed(void)
{
    int changed = rtc.changed;

    rtc.changed = 0;
    return changed;
}

int h6_rtc_address(uint64_t far)
{
    return far >= 0xdc0000 && far <= 0xdcffff;
}

static uint8_t get(int reg, uint64_t now)
{
    uint8_t live[DIGITS];
    const uint8_t *digit = rtc.digit;

    if (reg == CD)
        return rtc.d;
    if (reg == CE)
        return rtc.e;
    if (reg == CF)
        return rtc.f;

    if (!latched()) {
        split(h6_rtc_seconds(now), live);
        digit = live;
    }
    if (reg == WEEK)
        return days_of(digit) % 7;      /* 1978-01-01 was a Sunday */
    if (reg == Y1 || reg == Y10) {      /* always two decimal digits, whatever was written */
        uint32_t year = (digit[Y10] * 10 + digit[Y1]) % 100;
        return reg == Y1 ? year % 10 : year / 10;
    }
    return digit[reg];
}

static void set_control(int reg, uint8_t value, uint64_t now)
{
    int was_hold = rtc.d & HOLD, was_stop = rtc.f & STOP, was_latched = latched();
    uint32_t time = h6_rtc_seconds(now);
    uint32_t hour = was_latched ? hour_of(rtc.digit) : 0;

    if (reg == CD)
        rtc.d = value & ~(BUSY | ADJUST);
    else
        rtc.f = value;

    if (was_latched)
        hour_digits(hour, rtc.digit);   /* the 24 hour bit may have changed */

    if (!was_stop && rtc.f & STOP)
        put(time, now);                 /* the clock stands */
    if (was_stop && !(rtc.f & STOP)) {
        if (now != rtc.at)
            rtc.changed = 1;            /* it is behind by the time it stood */
        rtc.at = now;                   /* and goes on from where it was */
    }

    int released = (was_hold && !(rtc.d & HOLD)) || (was_stop && !(rtc.f & STOP));

    if (released && rtc.written) {
        put(join(rtc.digit), now);
        rtc.written = 0;
        rtc.changed = 1;
    }
    if (latched() && (!was_latched || released))
        split(h6_rtc_seconds(now), rtc.digit);
}

static void set(int reg, uint8_t value, uint64_t now)
{
    static const uint8_t mask[DIGITS] = { 15, 7, 15, 7, 15, 7, 15, 3, 15, 1, 15, 15 };
    uint8_t live[DIGITS];

    if (reg == CD || reg == CF) {
        set_control(reg, value, now);
    } else if (reg == CE) {
        rtc.e = value;
    } else if (reg == WEEK) {
        return;                         /* follows from the date */
    } else if (latched()) {
        rtc.digit[reg] = value & mask[reg];
        rtc.written = 1;
    } else {
        split(h6_rtc_seconds(now), live);
        live[reg] = value & mask[reg];
        put(join(live), now);
        rtc.changed = 1;
    }
}

uint64_t h6_rtc_read(uint32_t addr, int size, uint64_t now)
{
    uint64_t value = 0;

    for (int i = 0; i < size; i++) {
        uint32_t a = addr + i;
        value = value << 8 | (a & 1 ? get((a & 0x3f) >> 2, now) : 0);
    }
    return value;
}

void h6_rtc_write(uint32_t addr, uint64_t value, int size, uint64_t now)
{
    for (int i = 0; i < size; i++) {
        uint32_t a = addr + i;
        if (!(a & 1))
            continue;
        if ((a & 3) == 1 && i + 2 < size)
            continue;                   /* offset 3 of the same register follows, and it is the one that counts */
        set((a & 0x3f) >> 2, (value >> (8 * (size - 1 - i))) & 15, now);
    }
}
