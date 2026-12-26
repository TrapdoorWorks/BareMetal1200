/* The Amiga's clock, set from the network: see clock_h6.c */
#include <stdint.h>

/* minutes east of UTC, within -12:00 to +14:00; a change moves a clock that has been set */
void h6_clock_zone_set(int minutes);
int h6_clock_zone(void);

/* baremetal/time.txt off the stick, share_open() done: what it says becomes the time zone; anything else leaves it */
void h6_clock_load(const char *text, uint32_t size);
/* the text of that file: its length. out holds H6_CLOCK_FILE bytes */
#define H6_CLOCK_FILE 16
int h6_clock_file(char out[H6_CLOCK_FILE]);

/* each turn of the machine: takes the time the network brings */
void h6_clock_poll(void);
/* 1 once the network has brought the time; before that the A1200 has no clock, as it left the factory */
int h6_clock_known(void);
/* the Amiga is reset: the clock's control registers go back, the time stays */
void h6_clock_reset(void);

/* the local time in seconds since 1978, or 0 while it is not known */
uint32_t h6_clock_seconds(void);

/* "UTC-05:00" */
void h6_clock_zone_text(char out[12]);
/* "2026-12-26 09:41", or "not set" */
void h6_clock_text(char out[20]);

/* the 68000's accesses to 0xDC0000 */
int h6_clock_address(uint64_t far);
uint64_t h6_clock_read(uint32_t addr, int size);
void h6_clock_write(uint32_t addr, uint64_t value, int size);
