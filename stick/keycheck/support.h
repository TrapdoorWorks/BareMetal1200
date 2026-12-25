/* SPDX-License-Identifier: GPL-2.0-only
 * The three things usb_h6.c takes from Emu68's support.h, for a program run by the boot loader. */
#include <stdint.h>

static inline uint32_t rd32le(uintptr_t a) { uint32_t v = *(volatile uint32_t *)a; __asm__ volatile("dsb ld"); return v; }
static inline void wr32le(uintptr_t a, uint32_t v) { __asm__ volatile("dsb st"); *(volatile uint32_t *)a = v; }

void kprintf(const char *format, ...);
