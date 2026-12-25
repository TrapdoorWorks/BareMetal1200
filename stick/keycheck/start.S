/* SPDX-License-Identifier: GPL-2.0-only
 * Entered from the boot loader's "go": clear the program's zeroed data, then main(). Its return goes back to the boot
 * loader. */
    .section .text.start
    .global _start
_start:
    ldr x2, =__bss_start
    ldr x3, =__bss_end
1:  cmp x2, x3
    b.hs 2f
    str xzr, [x2], #8
    b 1b
2:  b main
