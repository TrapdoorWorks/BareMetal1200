/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Test h6/rtc_h6.c on a PC: drive the registers as the Amiga would, and check the dates against the module's count of
 * seconds since 1978.   usage: test
 */
#include <stdio.h>
#include <stdlib.h>

#include "rtc_h6.h"

#define REG(n)  (0xdc0003u + 4 * (n))
#define CD      13
#define CE      14
#define CF      15

static uint64_t now = 1000;

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("FAILED: %s\n", what);
        exit(1);
    }
}

static int rd(int reg)
{
    return h6_rtc_read(REG(reg), 1, now);
}

static void wr(int reg, int value)
{
    h6_rtc_write(REG(reg), value, 1, now);
}

/* seconds since 1978, counted here on its own */
static uint32_t when(int year, int month, int day, int hour, int min, int sec)
{
    static const int before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    int leaps = (year - 1) / 4 - (year - 1) / 100 + (year - 1) / 400 - (1977 / 4 - 1977 / 100 + 1977 / 400);
    int leap = !(year % 4) && (year % 100 || !(year % 400));
    uint32_t days = 365 * (year - 1978) + leaps + before[month - 1] + (month > 2 && leap) + day - 1;

    return days * 86400u + hour * 3600 + min * 60 + sec;
}

/* registers 0-B and C against "yy-mm-dd hh:mm:ss weekday" */
static void shows(const char *expect, const char *what)
{
    char got[32];

    snprintf(got, sizeof got, "%d%d-%d%d-%d%d %d%d:%d%d:%d%d %d", rd(11), rd(10), rd(9), rd(8), rd(7), rd(6),
             rd(5), rd(4), rd(3), rd(2), rd(1), rd(0), rd(12));
    for (int i = 0; got[i] || expect[i]; i++)
        if (got[i] != expect[i]) {
            printf("FAILED: %s: shows %s, not %s\n", what, got, expect);
            exit(1);
        }
}

/* set the clock the way SetClock does: hold, write every digit, release */
static void amiga_sets(int y10, int y1, int month, int day, int hour, int min, int sec)
{
    const int digit[12] = { sec % 10, sec / 10, min % 10, min / 10, hour % 10, hour / 10,
                            day % 10, day / 10, month % 10, month / 10, y1, y10 };

    wr(CD, 1);
    for (int i = 0; i < 12; i++)
        wr(i, digit[i]);
    wr(CD, 0);
}

int main(void)
{
    check(h6_rtc_address(0xdc0000) && h6_rtc_address(0xdcffff), "address");
    check(!h6_rtc_address(0xdbffff) && !h6_rtc_address(0xdd0000), "address outside");

    /* detection: the control registers as they are after power on, and they hold what is written */
    check(rd(CD) == 0 && rd(CE) == 0 && rd(CF) == 4, "reset values");
    wr(CF, 7);
    check(rd(CF) == 7, "register F");
    wr(CF, 4);
    wr(CE, 5);
    check(rd(CE) == 5, "register E");
    wr(CE, 0);
    wr(CD, 1);
    check(rd(CD) == 1, "hold, and never busy");
    wr(CD, 3);
    check(rd(CD) == 1, "busy cannot be set");
    wr(CD, 0);
    check(!h6_rtc_changed(), "nothing changed yet");

    /* read */
    h6_rtc_set(when(2026, 12, 25, 13, 45, 56), now);
    shows("26-12-25 13:45:56 5", "read");
    check(h6_rtc_read(0xdc0001, 1, now) == 6, "offset 1");
    check(h6_rtc_read(0xdc0000, 1, now) == 0 && h6_rtc_read(0xdc0002, 1, now) == 0, "other offsets");
    check(h6_rtc_read(0xdc0000, 4, now) == 0x00060006, "long read");
    check(h6_rtc_read(0xdc0002, 2, now) == 0x0006, "word read");
    check(h6_rtc_read(0xdc0000, 8, now) == 0x0006000600050005u, "eight byte read");
    check(h6_rtc_read(0xdc0043, 1, now) == 6, "the registers repeat");
    check(!h6_rtc_changed(), "reading changes nothing");

    /* write under hold: nothing happens until it is released */
    wr(CD, 1);
    now += 3;
    shows("26-12-25 13:45:56 5", "hold latches");
    check(h6_rtc_seconds(now) == when(2026, 12, 25, 13, 45, 59), "hold does not stop the clock");
    wr(CD, 0);
    shows("26-12-25 13:45:59 5", "released with nothing written");
    check(!h6_rtc_changed(), "hold alone changes nothing");
    wr(CD, 1);
    wr(2, 0);
    wr(3, 0);
    check(h6_rtc_seconds(now) == when(2026, 12, 25, 13, 45, 59) && !h6_rtc_changed(), "not yet applied");
    wr(CD, 0);
    check(h6_rtc_changed() && !h6_rtc_changed(), "changed, once");
    check(h6_rtc_seconds(now) == when(2026, 12, 25, 13, 0, 59), "applied on release");
    amiga_sets(9, 3, 6, 15, 8, 30, 0);
    shows("93-06-15 08:30:00 2", "set");
    check(h6_rtc_seconds(now) == when(1993, 6, 15, 8, 30, 0), "set, seconds");

    /* bit 3 of the ten seconds and ten minutes */
    wr(CD, 1);
    wr(1, 8 | 2);
    wr(3, 8 | 1);
    check(rd(1) == 2 && rd(3) == 1, "bit 3 reads clear");
    wr(CD, 0);
    check(rd(1) == 2 && rd(3) == 1, "bit 3 after release");

    /* stop: the clock stands, and what is written is applied when it goes on */
    h6_rtc_set(when(2000, 1, 1, 12, 0, 0), now);
    wr(CF, 6);
    now += 100;
    shows("00-01-01 12:00:00 6", "stopped");
    check(h6_rtc_seconds(now) == when(2000, 1, 1, 12, 0, 0), "stopped, seconds");
    wr(4, 5);
    wr(CF, 4);
    now += 2;
    shows("00-01-01 15:00:02 6", "written under stop");
    check(h6_rtc_changed(), "changed under stop");

    /* a long write without hold: offset 3 counts */
    h6_rtc_write(0xdc0000, 0x00000005, 4, now);
    shows("00-01-01 15:00:05 6", "long write");
    h6_rtc_write(0xdc0000, 0x0004, 2, now);
    shows("00-01-01 15:00:04 6", "word write to offset 1");
    check(h6_rtc_changed(), "changed by a direct write");

    /* rollovers */
    h6_rtc_set(when(2001, 3, 9, 9, 59, 59), now);
    now++;
    shows("01-03-09 10:00:00 5", "hour");
    h6_rtc_set(when(2001, 4, 30, 23, 59, 59), now);
    now++;
    shows("01-05-01 00:00:00 2", "month");
    h6_rtc_set(when(2001, 2, 28, 23, 59, 59), now);
    now++;
    shows("01-03-01 00:00:00 4", "no leap day");

    /* leap days */
    h6_rtc_set(when(2024, 2, 28, 23, 59, 59), now);
    now++;
    shows("24-02-29 00:00:00 4", "leap day");
    now += 86400;
    shows("24-03-01 00:00:00 5", "after the leap day");
    h6_rtc_set(when(2000, 2, 28, 23, 59, 59), now);
    now++;
    shows("00-02-29 00:00:00 2", "leap day of 2000");

    /* 1999 to 2000, and the ends of the two digit years */
    h6_rtc_set(when(1999, 12, 31, 23, 59, 59), now);
    shows("99-12-31 23:59:59 5", "1999");
    now++;
    shows("00-01-01 00:00:00 6", "2000");
    amiga_sets(7, 8, 1, 1, 0, 0, 0);
    check(h6_rtc_seconds(now) == 0, "78 is 1978");
    shows("78-01-01 00:00:00 0", "1978");
    amiga_sets(7, 7, 12, 31, 0, 0, 0);
    check(h6_rtc_seconds(now) == when(2077, 12, 31, 0, 0, 0), "77 is 2077");

    /* AROS: years from 2000 with a tens digit of 10 or more */
    amiga_sets(12, 6, 12, 25, 10, 20, 30);
    check(h6_rtc_seconds(now) == when(2026, 12, 25, 10, 20, 30), "year 126");
    shows("26-12-25 10:20:30 5", "year 126 reads as BCD");
    wr(CD, 1);
    wr(10, 0);
    wr(11, 10);
    shows("00-12-25 10:20:30 1", "year 100 under hold");
    wr(CD, 0);
    check(h6_rtc_seconds(now) == when(2000, 12, 25, 10, 20, 30), "year 100");

    /* 12 hour mode */
    h6_rtc_set(when(2001, 1, 1, 0, 5, 0), now);
    wr(CF, 0);
    check(rd(5) == 1 && rd(4) == 2, "12 am");
    h6_rtc_set(when(2001, 1, 1, 13, 5, 0), now);
    check(rd(5) == 4 && rd(4) == 1, "1 pm");
    wr(CD, 1);
    wr(CF, 4);
    check(rd(5) == 1 && rd(4) == 3, "13, changed under hold");
    wr(CD, 0);
    check(h6_rtc_seconds(now) == when(2001, 1, 1, 13, 5, 0), "12 hour mode keeps the time");

    /* reset */
    wr(CF, 6);
    now += 50;
    h6_rtc_reset(now);
    now++;
    check(rd(CD) == 0 && rd(CE) == 0 && rd(CF) == 4, "reset");
    check(h6_rtc_seconds(now) == when(2001, 1, 1, 13, 5, 1), "a stopped clock goes on after reset");

    /* every day up to the end of the range, against the count here */
    for (uint32_t t = 43210; t < when(2078, 1, 1, 0, 0, 0); t += 86400) {
        h6_rtc_set(t, now);
        wr(CD, 1);
        wr(0, 0);                       /* writing what is there makes release read the digits back */
        wr(CD, 0);
        check(h6_rtc_seconds(now) == t && rd(12) == (int)(t / 86400 % 7), "every day");
    }

    printf("all passed\n");
    return 0;
}
