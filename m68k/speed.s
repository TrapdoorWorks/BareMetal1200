| A speed test for Emu68 on THE A1200: three loops of plain 68000-style code, each run for a second, and the ARM clock.
| Emu68 starts it with the screen in a0 (1280x720, 4 bytes a pixel: blue, green, red, unused) and offers its own
| control registers to movec: 0x0e0 counter rate, 0x0e1 counter, 0x0e5 ARM cycle counter.
| No absolute addresses anywhere: the hunk file carries no relocations.

        .equ    WHITE,  0xffffff00
        .equ    YELLOW, 0x00ffff00
        .equ    GREEN,  0x00ff0000
        .equ    SIZE,   6                       | screen pixels per font pixel

        .macro  print text, x, y, colour
        lea     \text(%pc),%a3
        move.l  #\x,%d5
        move.l  #\y,%d6
        move.l  #\colour,%d4
        bsr     string
        .endm

start:
        movea.l %a0,%a1
        move.l  #1280*720-1,%d0
clear:  clr.l   (%a1)+
        subq.l  #1,%d0
        bpl     clear

        suba.l  #16000,%sp                      | room for the memory test
        movea.l %sp,%a5

        print   title, 80, 60, WHITE
        print   name1, 80, 180, WHITE
        print   name2, 80, 270, WHITE
        print   name3, 80, 360, WHITE
        print   name4, 80, 480, WHITE

        lea     maths(%pc),%a4
        bsr     measure                         | d0 = million instructions a second
        movea.l %d1,%a6                         | d1 = ARM clock, MHz
        move.l  #180,%d6
        bsr     result
        print   mips, 1030, 180, YELLOW

        lea     copy(%pc),%a4
        bsr     measure
        lsl.l   #4,%d0                          | 3.2 million bytes a batch, not 1
        divu.l  #5,%d0
        move.l  #270,%d6
        bsr     result
        print   mbs, 1030, 270, YELLOW

        lea     muldiv(%pc),%a4
        bsr     measure
        move.l  #360,%d6
        bsr     result
        print   mips, 1030, 360, YELLOW

        move.l  %a6,%d0
        move.l  #480,%d6
        bsr     result
        print   mhz, 1030, 480, YELLOW

        print   done, 80, 600, GREEN
stop:   bra     stop                            | stay: returning would let Emu68 print over the results

| Run the batch at a4 for one second. A batch is a million instructions.
| Returns d0 = batches a second (millions of instructions a second), d1 = ARM clock in MHz.
measure:
        movec   #0x0e0,%d3                      | counter ticks a second
        movec   #0x0e1,%d6
        movec   #0x0e5,%d5
        moveq   #0,%d4
again:  jsr     (%a4)
        addq.l  #1,%d4
        movec   #0x0e0,%d3
        movec   #0x0e1,%d0
        sub.l   %d6,%d0
        cmp.l   %d3,%d0
        bcs     again
        movec   #0x0e5,%d1
        sub.l   %d5,%d1                         | ARM cycles
        move.l  %d3,%d2
        divu.l  #1000000,%d2                    | ticks a microsecond
        move.l  %d0,%d7
        divu.l  %d2,%d7                         | microseconds
        divu.l  %d7,%d1                         | MHz
        divu.l  #1000,%d3
        mulu.l  %d3,%d4                         | batches * thousands of ticks a second
        divu.l  #1000,%d0
        divu.l  %d0,%d4
        move.l  %d4,%d0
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

| Draw the number d0 in yellow, ending before x = 1000, at line d6.
result: lea     -12(%sp),%sp
        lea     11(%sp),%a3
        clr.b   (%a3)
        move.l  #1000,%d5
digit:  divul.l #10,%d1:%d0                     | d0 = quotient, d1 = remainder
        add.b   #'0',%d1
        move.b  %d1,-(%a3)
        sub.l   #6*SIZE,%d5
        tst.l   %d0
        bne     digit
        move.l  #YELLOW,%d4
        bsr     string
        lea     12(%sp),%sp
        rts

| Draw the text at a3 (ends with 0) from x = d5, y = d6 in colour d4.
string: moveq   #0,%d0
        move.b  (%a3)+,%d0
        beq     s9
        lea     keys(%pc),%a2
        moveq   #-1,%d1
find:   addq.l  #1,%d1
        cmp.b   (%a2)+,%d0
        bne     find
        mulu.w  #7,%d1
        lea     font(%pc),%a2
        adda.l  %d1,%a2                         | the 7 rows of this letter
        movea.l %a0,%a1
        move.l  %d6,%d1
        mulu.l  #5120,%d1
        adda.l  %d1,%a1
        move.l  %d5,%d1
        lsl.l   #2,%d1
        adda.l  %d1,%a1                         | a1 = its top left pixel
        moveq   #6,%d7
row:    move.b  (%a2)+,%d2
        moveq   #4,%d3                          | bit 4 is the left column
column: btst    %d3,%d2
        beq     blank
        movea.l %a1,%a4
        moveq   #SIZE-1,%d0
block:  .set    n, 0
        .rept   SIZE
        move.l  %d4,n(%a4)
        .set    n, n+4
        .endr
        adda.l  #5120,%a4
        dbra    %d0,block
blank:  adda.l  #4*SIZE,%a1
        dbra    %d3,column
        adda.l  #5120*SIZE-5*4*SIZE,%a1
        dbra    %d7,row
        add.l   #6*SIZE,%d5
        bra     string
s9:     rts

title:  .asciz  "EMU68 SPEED TEST"
name1:  .asciz  "REGISTER MATHS"
name2:  .asciz  "MEMORY COPY"
name3:  .asciz  "MULTIPLY/DIVIDE"
name4:  .asciz  "ARM CLOCK"
mips:   .asciz  "MIPS"
mbs:    .asciz  "MB/S"
mhz:    .asciz  "MHZ"
done:   .asciz  "DONE"
keys:   .ascii  " /0123456789ABCDEGHIKLMOPRSTUVYNZ"
font:
        .byte   0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000   | space
        .byte   0b00001, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b10000   | /
        .byte   0b01110, 0b10001, 0b10011, 0b10101, 0b11001, 0b10001, 0b01110   | 0
        .byte   0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110   | 1
        .byte   0b01110, 0b10001, 0b00001, 0b00110, 0b01000, 0b10000, 0b11111   | 2
        .byte   0b11110, 0b00001, 0b00001, 0b01110, 0b00001, 0b00001, 0b11110   | 3
        .byte   0b00010, 0b00110, 0b01010, 0b10010, 0b11111, 0b00010, 0b00010   | 4
        .byte   0b11111, 0b10000, 0b11110, 0b00001, 0b00001, 0b10001, 0b01110   | 5
        .byte   0b00110, 0b01000, 0b10000, 0b11110, 0b10001, 0b10001, 0b01110   | 6
        .byte   0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01000   | 7
        .byte   0b01110, 0b10001, 0b10001, 0b01110, 0b10001, 0b10001, 0b01110   | 8
        .byte   0b01110, 0b10001, 0b10001, 0b01111, 0b00001, 0b00010, 0b01100   | 9
        .byte   0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001   | A
        .byte   0b11110, 0b10001, 0b10001, 0b11110, 0b10001, 0b10001, 0b11110   | B
        .byte   0b01110, 0b10001, 0b10000, 0b10000, 0b10000, 0b10001, 0b01110   | C
        .byte   0b11110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b11110   | D
        .byte   0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b11111   | E
        .byte   0b01110, 0b10001, 0b10000, 0b10111, 0b10001, 0b10001, 0b01111   | G
        .byte   0b10001, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001   | H
        .byte   0b01110, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110   | I
        .byte   0b10001, 0b10010, 0b10100, 0b11000, 0b10100, 0b10010, 0b10001   | K
        .byte   0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b11111   | L
        .byte   0b10001, 0b11011, 0b10101, 0b10101, 0b10001, 0b10001, 0b10001   | M
        .byte   0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110   | O
        .byte   0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000, 0b10000   | P
        .byte   0b11110, 0b10001, 0b10001, 0b11110, 0b10100, 0b10010, 0b10001   | R
        .byte   0b01111, 0b10000, 0b10000, 0b01110, 0b00001, 0b00001, 0b11110   | S
        .byte   0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100   | T
        .byte   0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110   | U
        .byte   0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01010, 0b00100   | V
        .byte   0b10001, 0b10001, 0b01010, 0b00100, 0b00100, 0b00100, 0b00100   | Y
        .byte   0b10001, 0b11001, 0b11001, 0b10101, 0b10011, 0b10011, 0b10001   | N
        .byte   0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b11111   | Z
        .balign 4
