/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The bare metal side of net_port.h. Not tried on the machine.
 */
#include <stdint.h>

#include "net_port.h"
/* Emu68's; support.h itself only compiles with the whole of Emu68's register reservations */
void kprintf(const char * restrict format, ...);

/* a ticket lock, as in chip_h6.c */
static uint32_t next, serving;

void net_port_lock(void)
{
    uint32_t mine = __atomic_fetch_add(&next, 1, __ATOMIC_RELAXED);

    while (__atomic_load_n(&serving, __ATOMIC_ACQUIRE) != mine)
        __asm__ volatile("yield");
}

void net_port_unlock(void)
{
    __atomic_store_n(&serving, serving + 1, __ATOMIC_RELEASE);
}

uint64_t net_port_entropy(void)
{
    uint64_t count;

    __asm__ volatile("mrs %0, CNTPCT_EL0" : "=r"(count));
    return count;
}

uint32_t net_port_ms(void)
{
    uint64_t hz, count = net_port_entropy();

    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(hz));
    return (uint32_t)(count / (hz / 1000));
}

void net_port_message(const char *msg)
{
    kprintf("[NET] %s\n", msg);
}

/* The stack's state cannot be trusted after this. The lock stays taken: a later socket call would hang its core. */
void net_port_panic(const char *msg, const char *file, int line)
{
    kprintf("[NET] stopped: %s (%s:%d)\n", msg, file, line);
    for (;;)
        __asm__ volatile("wfe");
}
