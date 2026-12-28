/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef AUDIO_H6_H
#define AUDIO_H6_H

#include <stdint.h>
#include "aga/chipset.h"

/* left and right apart: 0 (mono) to 100 (as the Amiga has it) */
void h6_audio_stereo(int separation);
void h6_audio_sounds(int floppy, int hard);     /* the drive sounds wanted */
void h6_audio_step(void);                       /* a floppy drive's head moved */
void h6_audio_disk(void);                       /* the hard drive or Shared: was read or written */

void h6_audio_init(uintptr_t memory);
void h6_audio_poll(aga_t *aga);

#endif
