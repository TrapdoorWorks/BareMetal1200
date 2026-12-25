/* The A1200's battery backed clock, an OKI MSM6242B: see rtc_h6.c */
#include <stdint.h>

/*
 * Time is local time, in seconds since 1978-01-01 00:00:00, as the Amiga counts it. "now" is any count of seconds that
 * only goes up (time since power on, say); the module uses nothing but the difference between two of them.
 */

/* the control registers as they are after power on; the time stays */
void h6_rtc_reset(uint64_t now);
/* set the clock: it shows "seconds" at "now". What the Amiga had written but not released is dropped */
void h6_rtc_set(uint32_t seconds, uint64_t now);
/* what the clock shows at "now", for saving */
uint32_t h6_rtc_seconds(uint64_t now);
/* 1 once after the Amiga has changed the clock, then 0 again */
int h6_rtc_changed(void);
/* 1 if the address is the clock's */
int h6_rtc_address(uint64_t far);
/* an access by the 68000, size in bytes (1, 2, 4 or 8) */
uint64_t h6_rtc_read(uint32_t addr, int size, uint64_t now);
void h6_rtc_write(uint32_t addr, uint64_t value, int size, uint64_t now);
