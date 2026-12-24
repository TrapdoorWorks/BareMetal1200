| A first 68000 program for Emu68 on THE A1200: colour bars, and a square that keeps moving along the bottom.
| Emu68 starts it with the screen in a0: 1280x720, 4 bytes a pixel, stored blue, green, red, unused.

        .text
start:
        movea.l %a0,%a1
        move.w  #599,%d3                | 600 lines of bars
row:    lea     colours(%pc),%a2
        moveq   #7,%d6                  | 8 bars
bar:    move.l  (%a2)+,%d4
        move.w  #159,%d5                | 160 pixels each
px:     move.l  %d4,(%a1)+
        dbra    %d5,px
        dbra    %d6,bar
        dbra    %d3,row

        move.l  #120*1280-1,%d3         | black below them
black:  clr.l   (%a1)+
        subq.l  #1,%d3
        bpl     black

        moveq   #0,%d7                  | where the square is, in pixels from the left
move:   move.l  #0xffffff00,%d4         | draw it white
        bsr     square
        move.l  #2000000,%d3
wait:   subq.l  #1,%d3
        bne     wait
        moveq   #0,%d4                  | and rub it out
        bsr     square
        addq.l  #4,%d7
        cmpi.l  #1216,%d7
        bcs     move
        moveq   #0,%d7
        bra     move

square: movea.l %a0,%a1                 | 64x64 in colour d4 at line 628
        adda.l  #628*5120,%a1
        move.l  %d7,%d3
        lsl.l   #2,%d3
        adda.l  %d3,%a1
        moveq   #63,%d6
line:   moveq   #63,%d5
dot:    move.l  %d4,(%a1)+
        dbra    %d5,dot
        adda.l  #5120-256,%a1
        dbra    %d6,line
        rts

colours:
        .long   0xffffff00, 0x00ffff00, 0xffff0000, 0x00ff0000  | white, yellow, cyan, green
        .long   0xff00ff00, 0x0000ff00, 0xff000000, 0           | magenta, red, blue, black
        .balign 4
