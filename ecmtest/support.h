/* SPDX-License-Identifier: GPL-2.0-only
 * The three things usb_h6.c takes from Emu68's support.h, for the test program. */
#pragma once
#include <stdint.h>

static inline uint32_t swap_le(uint32_t v)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap32(v);
#else
    return v;
#endif
}
static inline uint32_t rd32le(uintptr_t a) { uint32_t v = *(volatile uint32_t *)a; __asm__ volatile("dsb ld"); return swap_le(v); }
static inline void wr32le(uintptr_t a, uint32_t v) { __asm__ volatile("dsb st"); *(volatile uint32_t *)a = swap_le(v); }

void kprintf(const char *format, ...);
