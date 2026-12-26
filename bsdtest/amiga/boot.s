| SPDX-License-Identifier: GPL-2.0-only
| Boot block of the test disk: read the program from sector 2, relocate it and jump. a6: exec, a1: trackdisk request.
| The program on disk: the sectors to read, the bytes of bss, the relocations' count, their offsets, then the image.
        .text
        .ascii  "DOS\0"
        .long   0                       | the checksum, put in by mkdisk.py
        .long   880

        movea.l %a1,%a5
        move.l  #SECTORS*512+BSS,%d0
        move.l  #0x10002,%d1            | MEMF_CHIP|MEMF_CLEAR
        jsr     -198(%a6)               | AllocMem
        movea.l %d0,%a4
        movea.l %a5,%a1
        move.w  #2,28(%a1)              | CMD_READ
        move.l  #SECTORS*512,36(%a1)
        move.l  %a4,40(%a1)
        move.l  #1024,44(%a1)
        jsr     -456(%a6)               | DoIO

        move.l  8(%a4),%d0              | relocations
        lea     12(%a4),%a0
        movea.l %a0,%a2
        move.l  %d0,%d1
        lsl.l   #2,%d1
        adda.l  %d1,%a2                 | the image
        move.l  %a2,%d2
        bra     2f
1:      move.l  (%a0)+,%d1
        add.l   %d2,0(%a2,%d1.l)
2:      subq.l  #1,%d0
        bpl     1b
        jsr     -636(%a6)               | CacheClearU
        jmp     (%a2)
