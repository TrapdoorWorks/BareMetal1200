| Interrupts and CIA timers: the 68000 sleeps in STOP, and three squares move, each from its own interrupt: the top one
| from the vertical blank, the middle one from a timer in CIA-A, the bottom one from a timer in CIA-B.

        .text
start:
        lea     0xdff000,%a5
        move.w  #0x7fff,0x096(%a5)      | DMA off
        move.w  #0x7fff,0x09a(%a5)      | interrupts off
        move.w  #0x7fff,0x09c(%a5)

        movea.l #0x10000,%a0            | one plane of 320x256, cleared
        move.w  #0x2800/4-1,%d0
clear:  clr.l   (%a0)+
        dbra    %d0,clear
        clr.l   0x2000                  | where the three squares are
        clr.l   0x2004
        clr.l   0x2008
        clr.l   0x200c                  | vertical blanks

        lea     copper(%pc),%a0
        movea.l #0x1000,%a1
        move.w  #(copend-copper)/4-1,%d0
copy:   move.l  (%a0)+,(%a1)+
        dbra    %d0,copy
        move.l  #0x1000,0x080(%a5)
        move.w  #0,0x088(%a5)

        lea     ports(%pc),%a0          | level 2: CIA-A
        move.l  %a0,0x68.w
        lea     vblank(%pc),%a0         | level 3: vertical blank
        move.l  %a0,0x6c.w
        lea     exter(%pc),%a0          | level 6: CIA-B
        move.l  %a0,0x78.w

        move.b  #0x00,0xbfe601          | CIA-A timer B: 32768 E clocks, 22 times a second
        move.b  #0x80,0xbfe701
        move.b  #0x82,0xbfed01
        move.b  #0x11,0xbfef01          | load and start
        move.b  #0xff,0xbfd400          | CIA-B timer A: 65535 E clocks, 11 times a second
        move.b  #0xff,0xbfd500
        move.b  #0x81,0xbfdd00
        move.b  #0x11,0xbfde00

        move.w  #0x8380,0x096(%a5)      | DMA on: bitplanes, copper
        move.w  #0xe028,0x09a(%a5)      | interrupts on: ports, vertical blank, external
sleep:  stop    #0x2000
        bra     sleep

vblank: movem.l %d0-%d1/%a0,-(%sp)
        move.w  #0x0020,0xdff09c
        addq.l  #1,0x200c
        move.l  0x200c,%d0
        andi.w  #3,%d0                  | every fourth one
        bne     0f
        movea.l #0x10000+40*40,%a0
        move.l  #0x2000,%d0
        bsr     step
0:      movem.l (%sp)+,%d0-%d1/%a0
        rte

ports:  movem.l %d0-%d1/%a0,-(%sp)
        tst.b   0xbfed01                | reading the ICR lets the CIA's line go
        move.w  #0x0008,0xdff09c
        movea.l #0x10000+116*40,%a0
        move.l  #0x2004,%d0
        bsr     step
        movem.l (%sp)+,%d0-%d1/%a0
        rte

exter:  movem.l %d0-%d1/%a0,-(%sp)
        tst.b   0xbfdd00
        move.w  #0x2000,0xdff09c
        movea.l #0x10000+192*40,%a0
        move.l  #0x2008,%d0
        bsr     step
        movem.l (%sp)+,%d0-%d1/%a0
        rte

| move a 16x24 square one place right: a0 = its line in the plane, d0 = where its position is kept
step:   movem.l %a1-%a2,-(%sp)
        movea.l %d0,%a1
        move.l  (%a1),%d1               | bytes from the left
        movea.l %a0,%a2
        adda.l  %d1,%a2
        moveq   #23,%d0
1:      clr.w   (%a2)
        adda.w  #40,%a2
        dbra    %d0,1b
        addq.l  #2,%d1
        cmpi.l  #40,%d1
        bcs     2f
        moveq   #0,%d1
2:      move.l  %d1,(%a1)
        adda.l  %d1,%a0
        moveq   #23,%d0
3:      move.w  #0xffff,(%a0)
        adda.w  #40,%a0
        dbra    %d0,3b
        movem.l (%sp)+,%a1-%a2
        rts

        .balign 4
copper: .word   0x008e,0x2c81, 0x0090,0x2cc1, 0x0092,0x0038, 0x0094,0x00d0
        .word   0x0100,0x1200, 0x0102,0, 0x0104,0, 0x0108,0, 0x010a,0, 0x01fc,0
        .word   0x00e0,1, 0x00e2,0x0000
        .word   0x0180,0x0005, 0x0182,0x0fff
        .word   0xffff,0xfffe
copend:
