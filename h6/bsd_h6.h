/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * bsdsocket.library for the Amiga, on a board of our own: see bsd_h6.c. The TCP/IP stack behind it is net_host.h.
 * As with the other boards, the callers keep these calls (and net_poll) from running at the same time.
 */
#ifndef BSD_H6_H
#define BSD_H6_H

#include <stdint.h>

extern const uint8_t h6_bsd_nibbles[0x30];      /* what the board says at autoconfig */

/* the Amiga was reset (or is being switched on): everything is closed, the board is not placed */
void h6_bsd_reset(void);
/* whether the configuration about to take hold offers the board at all; on (the default) until told otherwise */
void h6_bsd_allow_network(int allow);
int h6_bsd_present(void);
void h6_bsd_placed(uint32_t address);
int h6_bsd_address(uint64_t far);
uint64_t h6_bsd_read(uint64_t far, int size);
void h6_bsd_write(uint64_t far, uint64_t value, int size);

/* from the machine's loop: lets the stack work, and ends waits that are over */
void h6_bsd_poll(void);
/* 1 while the board holds its interrupt (INT2, as CIA-A's) */
int h6_bsd_irq(void);

/*
 * Where the Amiga's address 0 is for this processor, the end of its chip and fast memory, and the graphics card's memory
 * (0, 0 without one). Buffers anywhere else are refused; the ROM may be read from.
 */
void h6_bsd_memory(uintptr_t zero, uint32_t top, uint32_t vram, uint32_t vram_size);
/* and the Zorro III memory: length bytes from address on, which this processor sees at memory; 0 for none */
void h6_bsd_fast32(uintptr_t memory, uint32_t address, uint32_t length);
/* is there an extended ROM, at 0xE00000 and 0xF00000? */
void h6_bsd_extrom(int there);

#endif
