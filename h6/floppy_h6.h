/* Floppy disk images from the USB stick, chosen from a list on the TV: see floppy_h6.c */
#include <stdint.h>

#include "share_h6.h"

struct aga;

/* at power on: baremetal/df0.adf and df1.adf on the stick, if there, go into those drives */
void h6_floppy_boot(void);
void h6_menu_open(void);
int h6_menu_showing(void);

/* a configuration's disk into DF0 or DF1, or with file 0 none */
void h6_floppy_drives(int count);      /* 1 to 4; the ones above are emptied */
void h6_floppy_set(int drive, const share_entry_t *file);

/* a keyboard report: 1 if it is the list's and not the Amiga's. Does no disk access */
int h6_menu_keyboard(const uint8_t report[8]);
/* a mouse report, likewise */
int h6_menu_mouse(int buttons, int dx, int dy);
/* the popup away, as when the Amiga restarts */
void h6_menu_close(void);

/* from the machine's loop, with the chips held: what the list was asked to do. 1 while the list is on the screen */
int h6_menu_poll(volatile uint32_t *tv);
