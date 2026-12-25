/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef AUDIO_H6_H
#define AUDIO_H6_H

#include <stdint.h>
#include "aga/chipset.h"

void h6_audio_init(uintptr_t memory);
void h6_audio_poll(aga_t *aga);

#endif
