| Draws through the Amiga's own chip registers: eight colour bars in three bitplanes, stripes made by the copper below
| them, and a square the blitter moves along. It only watches the beam, so no interrupts are needed.

        .text
start:
        lea     0xdff000,%a5
        move.w  #0x7fff,0x096(%a5)      | DMA off
        move.w  #0x7fff,0x09a(%a5)      | interrupts off

        movea.l #0x10000,%a0            | three planes of 320x256 at 0x10000, 0x12800 and 0x15000: clear them
        move.w  #0x7800/4-1,%d0
clear:  clr.l   (%a0)+
        dbra    %d0,clear

        movea.l #0x10000,%a0            | colour bars 40 pixels wide on the top 200 lines
        moveq   #0,%d2                  | plane
plane:  movea.l %a0,%a1
        move.w  #199,%d0
row:    moveq   #0,%d1                  | bar
bar:    moveq   #0,%d3
        btst    %d2,%d1
        beq     0f
        moveq   #-1,%d3
0:      moveq   #4,%d4
byte:   move.b  %d3,(%a1)+
        dbra    %d4,byte
        addq.w  #1,%d1
        cmpi.w  #8,%d1
        bne     bar
        dbra    %d0,row
        adda.l  #0x2800,%a0
        addq.w  #1,%d2
        cmpi.w  #3,%d2
        bne     plane

        lea     copper(%pc),%a0         | the copper list, to 0x1000
        movea.l #0x1000,%a1
        move.w  #(copend-copper)/4-1,%d0
copy:   move.l  (%a0)+,(%a1)+
        dbra    %d0,copy

        move.l  #0x1000,0x080(%a5)      | COP1LC
        move.w  #0,0x088(%a5)           | COPJMP1
        move.w  #0x83c0,0x096(%a5)      | DMA on: bitplanes, copper, blitter

        moveq   #0,%d7                  | where the square is, in bytes from the left
        moveq   #0,%d6                  | frames
frame:  bsr     vblank
        addq.w  #1,%d6
        move.w  %d6,%d0
        andi.w  #3,%d0                  | every fourth frame
        bne     frame
        move.w  #0x0100,%d5             | rub the square out
        bsr     square
        addq.w  #2,%d7
        cmpi.w  #36,%d7
        bcs     0f
        moveq   #0,%d7
0:      move.w  #0x01ff,%d5             | and draw it again
        bsr     square
        bra     frame

vblank: move.l  0x004(%a5),%d0          | wait for line 300 or later, after waiting to be above it
        andi.l  #0x1ff00,%d0
        cmpi.l  #300<<8,%d0
        bcc     vblank
1:      move.l  0x004(%a5),%d0
        andi.l  #0x1ff00,%d0
        cmpi.l  #300<<8,%d0
        bcs     1b
        rts

square: movea.l #0x10000+216*40,%a1     | 48x24 at line 216, in all three planes; d5 = blitter control
        adda.w  %d7,%a1
        moveq   #2,%d4
2:      btst    #6,0x002(%a5)           | blitter busy
        bne     2b
        move.w  %d5,0x040(%a5)          | BLTCON0: D only, ones or zeros
        move.w  #0,0x042(%a5)
        move.w  #34,0x066(%a5)          | BLTDMOD
        move.l  %a1,0x054(%a5)          | BLTDPT
        move.w  #(24<<6)|3,0x058(%a5)   | BLTSIZE: starts it
        adda.l  #0x2800,%a1
        dbra    %d4,2b
        rts

        .balign 4
copper: .word   0x008e,0x2c81, 0x0090,0x2cc1, 0x0092,0x0038, 0x0094,0x00d0     | window and fetch: 320x256
        .word   0x0100,0x3200, 0x0102,0, 0x0104,0, 0x0108,0, 0x010a,0, 0x01fc,0
        .word   0x00e0,1, 0x00e2,0x0000, 0x00e4,1, 0x00e6,0x2800, 0x00e8,1, 0x00ea,0x5000
        .word   0x0180,0x0005, 0x0182,0x0ff0, 0x0184,0x00ff, 0x0186,0x00f0
        .word   0x0188,0x0f0f, 0x018a,0x0f00, 0x018c,0x000f, 0x018e,0x0fff
        .word   0xf407,0xfffe, 0x0180,0x0f00, 0xf607,0xfffe, 0x0180,0x0f80    | wait for a line, change the background
        .word   0xf807,0xfffe, 0x0180,0x0ff0, 0xfa07,0xfffe, 0x0180,0x00f0
        .word   0xfc07,0xfffe, 0x0180,0x000f, 0xfe07,0xfffe, 0x0180,0x0005
        .word   0xffff,0xfffe
copend:
