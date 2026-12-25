/* SPDX-License-Identifier: GPL-2.0-only */
    .section .text.start
    .global _start
_start:
    mrs x0, sctlr_el1
    orr x0, x0, #(1 << 25)      /* big-endian data */
    msr sctlr_el1, x0
    isb
    ldr x0, =0x43000000
    mov sp, x0
    bl main
1:  b 1b
