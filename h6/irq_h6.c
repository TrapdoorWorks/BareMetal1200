/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A timer interrupt every millisecond, so the chips and CIA timers run while the 68000 does not touch them. It comes
 * from the CPU's virtual timer through the GIC (version 2). Emu68 runs the translated 68000 code with interrupts off;
 * h6_irq_start() turns them on, and vectors.c sends them to h6_irq_entry, which saves everything C code may change.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "chip_h6.h"
#include "M68k.h"
#include "support.h"

#define GICD_CTLR       0x000
#define GICD_ISENABLER0 0x100
#define GICD_IPRIORITY  0x400
#define GICC_CTLR       0x000
#define GICC_PMR        0x004
#define GICC_IAR        0x00c
#define GICC_EOIR       0x010

#define TIMER_IRQ       27          /* the virtual timer */

static uintptr_t gicd, gicc;

static void timer_arm(void)
{
    uint64_t hz;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(hz));
    __asm__ volatile("msr CNTV_TVAL_EL0, %0" : : "r"(hz / 1000));
    __asm__ volatile("msr CNTV_CTL_EL0, %0; isb" : : "r"((uint64_t)1));
}

/* the two register blocks must be mapped */
void h6_irq_init(uintptr_t distributor, uintptr_t cpu_interface)
{
    gicd = distributor;
    gicc = cpu_interface;

    wr32le(gicd + GICD_IPRIORITY + (TIMER_IRQ & ~3), 0xa0a0a0a0);
    wr32le(gicd + GICD_ISENABLER0, 1u << TIMER_IRQ);
    wr32le(gicd + GICD_CTLR, 1);
    wr32le(gicc + GICC_PMR, 0xf0);
    wr32le(gicc + GICC_CTLR, 1);
}

/* called once, when the 68000 is about to start */
void h6_irq_start(void)
{
    struct M68KState *ctx;
    __asm__ volatile("mov %0, " CTX_POINTER_ASM : "=r"(ctx));

    /* with a second core for the chips, this one needs no timer */
    if (h6_chip_start(ctx))
        return;
    if (!gicd)
        return;
    timer_arm();
    __asm__ volatile("msr DAIFClr, #2; isb");
}

void __attribute__((used)) h6_irq(void)
{
    uint32_t id = rd32le(gicc + GICC_IAR);

    if ((id & 0x3ff) >= 1020)       /* nothing there */
        return;
    if ((id & 0x3ff) == TIMER_IRQ) {
        h6_chip_tick();
        timer_arm();                /* counted from now, so the 68000 always gets its millisecond */
    }
    wr32le(gicc + GICC_EOIR, id);
}

void __attribute__((used)) __stub_h6_irq(void)
{
    __asm__ volatile(
"       .globl h6_irq_entry             \n"
"h6_irq_entry:                          \n"
"       sub sp, sp, #784                \n"
"       stp x0, x1, [sp, #0]            \n"
"       stp x2, x3, [sp, #16]           \n"
"       stp x4, x5, [sp, #32]           \n"
"       stp x6, x7, [sp, #48]           \n"
"       stp x8, x9, [sp, #64]           \n"
"       stp x10, x11, [sp, #80]         \n"
"       stp x12, x13, [sp, #96]         \n"
"       stp x14, x15, [sp, #112]        \n"
"       stp x16, x17, [sp, #128]        \n"
"       stp x18, x30, [sp, #144]        \n"
"       mrs x0, FPSR                    \n"
"       mrs x1, FPCR                    \n"
"       stp x0, x1, [sp, #160]          \n"
"       add x0, sp, #176                \n"
/* the vector registers, but for v19 to v26, which hold Emu68's state and which C code leaves alone */
"       stp q0, q1, [x0, #0]            \n"
"       stp q2, q3, [x0, #32]           \n"
"       stp q4, q5, [x0, #64]           \n"
"       stp q6, q7, [x0, #96]           \n"
"       stp q8, q9, [x0, #128]          \n"
"       stp q10, q11, [x0, #160]        \n"
"       stp q12, q13, [x0, #192]        \n"
"       stp q14, q15, [x0, #224]        \n"
"       stp q16, q17, [x0, #256]        \n"
"       stp q18, q27, [x0, #288]        \n"
"       stp q28, q29, [x0, #320]        \n"
"       stp q30, q31, [x0, #352]        \n"
"       bl h6_irq                       \n"
"       add x0, sp, #176                \n"
"       ldp q0, q1, [x0, #0]            \n"
"       ldp q2, q3, [x0, #32]           \n"
"       ldp q4, q5, [x0, #64]           \n"
"       ldp q6, q7, [x0, #96]           \n"
"       ldp q8, q9, [x0, #128]          \n"
"       ldp q10, q11, [x0, #160]        \n"
"       ldp q12, q13, [x0, #192]        \n"
"       ldp q14, q15, [x0, #224]        \n"
"       ldp q16, q17, [x0, #256]        \n"
"       ldp q18, q27, [x0, #288]        \n"
"       ldp q28, q29, [x0, #320]        \n"
"       ldp q30, q31, [x0, #352]        \n"
"       ldp x0, x1, [sp, #160]          \n"
"       msr FPSR, x0                    \n"
"       msr FPCR, x1                    \n"
"       ldp x2, x3, [sp, #16]           \n"
"       ldp x4, x5, [sp, #32]           \n"
"       ldp x6, x7, [sp, #48]           \n"
"       ldp x8, x9, [sp, #64]           \n"
"       ldp x10, x11, [sp, #80]         \n"
"       ldp x12, x13, [sp, #96]         \n"
"       ldp x14, x15, [sp, #112]        \n"
"       ldp x16, x17, [sp, #128]        \n"
"       ldp x18, x30, [sp, #144]        \n"
"       ldp x0, x1, [sp, #0]            \n"
"       add sp, sp, #784                \n"
"       eret                            \n"
    );
}
