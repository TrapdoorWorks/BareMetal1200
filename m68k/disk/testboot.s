| The boot block of a test disk. Kickstart reads it and calls it; it then reads a sector from the middle of the disk
| with trackdisk.device, which moves the head, and shows stripes on green if that came back right, on red if not.
| In: a6 = exec, a1 = an open trackdisk request.

        .text
        .ascii  "DOS\0"
        .long   0                       | the checksum, put in by build.sh
        .long   880

        move.w  #2,28(%a1)              | CMD_READ
        move.l  #512,36(%a1)            | one sector
        move.l  #0x120000,40(%a1)
        move.l  #450560,44(%a1)         | from the middle of the disk
        jsr     -456(%a6)               | DoIO

        move.w  #0x0f00,%d7             | red
        cmpi.l  #0x54484541,0x120000    | "THEA"
        bne     show
        move.w  #0x00a0,%d7             | green

show:   move.w  #0x7fff,0xdff09a        | the machine is ours from here
        move.w  #0x7fff,0xdff096
        movea.l #0x110000,%a0           | one plane, in stripes
        move.w  #0x2800/4-1,%d0
fill:   move.l  #0x00ff00ff,(%a0)+
        dbra    %d0,fill
        lea     copper(%pc),%a0
        movea.l #0x100000,%a1
        move.w  #(copend-copper)/4-1,%d0
copy:   move.l  (%a0)+,(%a1)+
        dbra    %d0,copy
        move.w  %d7,0x100000+(colour-copper)+2
        move.l  #0x100000,0xdff080
        move.w  #0,0xdff088
        move.w  #0x8380,0xdff096
stay:   bra     stay

        .balign 4
copper: .word   0x008e,0x2c81, 0x0090,0x2cc1, 0x0092,0x0038, 0x0094,0x00d0
        .word   0x0100,0x1200, 0x0102,0, 0x0104,0, 0x0108,0, 0x010a,0, 0x01fc,0
        .word   0x00e0,0x0011, 0x00e2,0x0000
        .word   0x0182,0x0fff
colour: .word   0x0180,0x0000
        .word   0xffff,0xfffe
copend:
