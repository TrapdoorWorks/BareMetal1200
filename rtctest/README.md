# rtctest

Tests `h6/rtc_h6.c`, the Amiga's real-time clock, built and run on a PC with gcc. Pure PC-native: no QEMU, no target
hardware. Not mentioned as tried on a machine in the root README.

## What it checks

`test.c` drives the clock's registers (`$DC0000`-`$DC003F`) exactly as the Amiga would — through `h6_rtc_read` and
`h6_rtc_write`, at byte, word and long widths, with register mirroring every 64 bytes — and checks the BCD digits
read back, and the module's internal count of seconds since 1 January 1978, against a reference date calculation
written independently in the test itself (`when()`).

Covered:

- address range detection (`h6_rtc_address`)
- control register reset values and behaviour (hold bit, busy bit, register E/F)
- reading the date/time and detecting change (`h6_rtc_changed`)
- hold-and-release semantics: writes under hold only take effect on release; the clock keeps running while held
- `SetClock`-style writes, one BCD digit per register
- bit 3 of the ten-seconds and ten-minutes digits always reading clear
- the clock-stopped bit (register F), including writes made while stopped
- long and word-width direct writes to the register block
- rollovers: hour, month, end-of-February with and without a leap year, including the year 2000 special case
- the 1999/2000 boundary and the two ends of the two-digit year range (1978 and 2077)
- AROS-style years from 2000 with a tens digit of 10 or more, read back as BCD
- 12-hour display mode
- `h6_rtc_reset`
- every calendar day from 1978 to the end of 2077, each checked against the independent day/weekday calculation

## Running it

    rtctest/run.sh

Builds `test.c` against `rtc_h6.c` with gcc and runs it. Exits non-zero (and prints what failed) on the first check
that fails; prints "all passed" if every check passes.
