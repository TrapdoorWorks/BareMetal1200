/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RTG_H6_H
#define RTG_H6_H

#include <stdint.h>

extern const uint8_t h6_rtg_nibbles[0x30];     /* what the board says at autoconfig */
#define H6_VRAM_ADDR    0x20000000u             /* the card's memory, as uaegfx.s says it is */
#define H6_VRAM_MOST    0x1000000u              /* room for the most it can have; rtgmem= says how much it has */

/* back to before autoconfig: nothing shown */
void h6_rtg_reset(void);
/* the end of the Amiga's chip memory and the fast memory above it */
void h6_rtg_amiga(uint32_t top);
void h6_rtg_fast32(uintptr_t memory, uint32_t address, uint32_t length);    /* the Zorro III memory, 0 for none */
void h6_rtg_memory(const void *memory, uint32_t size);  /* the card's memory, as this processor sees it */
void h6_rtg_placed(uint32_t address);
int h6_rtg_active(void);                        /* the Amiga shows the card, not the chips */
void h6_rtg_show(volatile uint32_t *tv);       /* the whole picture */
int h6_rtg_address(uint64_t far);
uint64_t h6_rtg_read(uint64_t far, int size);
void h6_rtg_write(uint64_t far, uint64_t value, int size);

/* is there an extended ROM, at 0xE00000 and 0xF00000? */
void h6_rtg_extrom(int there);

#endif
