| The speed test's three loops as an AmigaOS shell program, to compare Emu68 with any other Amiga, Amiberry included.
| Needs a 68020 or better and Kickstart 2 or later. It times with dos.library's DateStamp (50 ticks a second), each test
| for about two seconds. The loops are the ones in ../speed.s: keep them the same.

        .text
start:  movea.l 4.w,%a6                         | exec
        move.l  #16000,%d0
        moveq   #0,%d1
        jsr     -198(%a6)                       | AllocMem, for the memory test
        tst.l   %d0
        beq     nomem
        movea.l %d0,%a5
        lea     dosname(%pc),%a1
        moveq   #36,%d0
        jsr     -552(%a6)                       | OpenLibrary
        tst.l   %d0
        beq     nodos
        movea.l %d0,%a6                         | dos from here on

        lea     title(%pc),%a0
        move.l  %a0,%d1
        jsr     -948(%a6)                       | PutStr

        lea     maths(%pc),%a4
        bsr     measure                         | d4 = batches, d3 = ticks taken
        move.l  #500,%d0                        | tenths of a million instructions a second
        lea     name1(%pc),%a3
        bsr     report

        lea     copy(%pc),%a4
        bsr     measure
        move.l  #1600,%d0                       | a batch copies 3.2 million bytes
        lea     name2(%pc),%a3
        bsr     report

        lea     muldiv(%pc),%a4
        bsr     measure
        move.l  #500,%d0
        lea     name3(%pc),%a3
        bsr     report

        movea.l %a6,%a1
        movea.l 4.w,%a6
        jsr     -414(%a6)                       | CloseLibrary
        bsr     free
        moveq   #0,%d0
        rts
nodos:  bsr     free
nomem:  moveq   #20,%d0
        rts
free:   movea.l %a5,%a1
        move.l  #16000,%d0
        jmp     -210(%a6)                       | FreeMem

| d0 = ticks (1/50 s) since midnight
now:    lea     -12(%sp),%sp
        move.l  %sp,%d1
        jsr     -192(%a6)                       | DateStamp: days, minutes, ticks
        move.l  4(%sp),%d0
        mulu.l  #3000,%d0
        add.l   8(%sp),%d0
        lea     12(%sp),%sp
        rts

measure:
        moveq   #0,%d4
        bsr     now
        move.l  %d0,%d5
again:  jsr     (%a4)
        addq.l  #1,%d4
        bsr     now
        sub.l   %d5,%d0
        cmp.l   #100,%d0
        blt     again
        move.l  %d0,%d3
        rts

| Print the format at a3 with batches (d4) * d0 / ticks (d3), which is in tenths.
report: mulu.l  %d4,%d0
        divu.l  %d3,%d0
        divul.l #10,%d1:%d0
        move.l  %d1,-(%sp)                      | the tenth
        move.l  %d0,-(%sp)                      | the whole number
        move.l  %a3,%d1
        move.l  %sp,%d2
        jsr     -954(%a6)                       | VPrintf
        addq.l  #8,%sp
        rts

maths:  move.l  #200000,%d7                     | 5 instructions, 200000 times
m1:     add.l   %d1,%d0
        eor.l   %d0,%d1
        add.l   %d2,%d0
        subq.l  #1,%d7
        bne     m1
        rts

copy:   move.w  #399,%d7                        | 400 times: 8000 bytes in 2500 instructions
c1:     movea.l %a5,%a1
        lea     8000(%a5),%a2
        move.w  #499,%d1
c2:     move.l  (%a1)+,(%a2)+
        move.l  (%a1)+,(%a2)+
        move.l  (%a1)+,(%a2)+
        move.l  (%a1)+,(%a2)+
        dbra    %d1,c2
        dbra    %d7,c1
        rts

muldiv: move.l  #200000,%d7                     | 5 instructions, 200000 times
        moveq   #7,%d1
        moveq   #13,%d2
d1loop: move.l  %d7,%d0
        divu.w  %d2,%d0
        muls.w  %d1,%d0
        subq.l  #1,%d7
        bne     d1loop
        rts

dosname: .asciz "dos.library"
title:  .asciz  "Speed test (the loops of the Emu68 one)\n"
name1:  .asciz  "Register maths   %ld.%ld MIPS\n"
name2:  .asciz  "Memory copy      %ld.%ld MB/s\n"
name3:  .asciz  "Multiply/divide  %ld.%ld MIPS\n"
        .balign 4
