/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef AUDIO_H6_H
#define AUDIO_H6_H

#include <stdint.h>
#include "aga/chipset.h"

/* left and right apart: 0 (mono) to 100 (as the Amiga has it) */
void h6_audio_stereo(int separation);
void h6_audio_sounds(int floppy, int hard);     /* the drive sounds wanted */
void h6_audio_step(void);                       /* a floppy drive's head moved */
void h6_audio_disk(void);                       /* the hard drive or Shared: was read or written */

/* to find where a click comes from: how long ago each happened, in seconds, or -1 for never */
enum { H6_HEARD_GAP, H6_HEARD_STEP, H6_HEARD_DISK, H6_HEARD };
int h6_audio_ago(int what);
void h6_audio_init(uintptr_t memory);
void h6_audio_poll(aga_t *aga);

#endif
