/* SPDX-License-Identifier: GPL-2.0-only
 * The Amiga keyboard: see keys_h6.c. Its input is usb_h6_keyboard() (usb_h6.h). */

/* from the timer interrupt: pass the next key code on, if the Amiga is ready */
void h6_keys_tick(void);
/* forget what is waiting to be sent */
void h6_keys_reset(void);
