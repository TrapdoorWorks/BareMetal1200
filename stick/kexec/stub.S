/* SPDX-License-Identifier: GPL-2.0-only
 * Starts a boot loader from a running Linux: kexec takes this for a kernel. It copies the U-Boot behind it to where
 * that was built to run, and jumps there. MMU and data cache are off, as kexec leaves them. */
    .section .text
    .global _start
_start:
    b entry
    .long 0
    .quad 0x80000                   /* where in 2 MB to load this */
    .quad end - _start              /* size */
    .quad 0xa                       /* little-endian, 4 KB pages, anywhere in memory */
    .quad 0, 0, 0
    .ascii "ARM\x64"
    .long 0
entry:
    msr daifset, #0xf
    adr x1, payload
    ldr x2, =0x4a001000             /* U-Boot's TEXT_BASE */
    adr x3, end
    mov x4, x2
1:  dc civac, x4                    /* nothing of Linux's may be written back over the copy later */
    add x4, x4, #64
    sub x5, x4, x2
    add x6, x1, x5
    cmp x6, x3
    b.lo 1b
    dsb sy
    mov x4, x2
2:  ldp x5, x6, [x1], #16
    stp x5, x6, [x4], #16
    cmp x1, x3
    b.lo 2b
    dsb sy
    ic iallu
    dsb sy
    isb
    br x2
    .ltorg
    .balign 16
payload:
    .incbin "u-boot.bin"
    .balign 16
end:
