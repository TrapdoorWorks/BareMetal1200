| A stand-in for a Kickstart ROM, to test how one is started: 256 KB at 0xF80000 (seen twice up to 0xFFFFFF). It looks
| around the way Kickstart does, then shows a green screen if every place answered as an A1200 would, a red one if not.

        .text
start:
        .long   0x11114ef9              | the first stack pointer, by custom also this: a jump
        .long   0x00f80008              | the first program counter

entry:  lea     0x2000,%sp
        move.b  #3,0xbfe201             | CIA-A: LED and overlay are outputs
        move.b  #0,0xbfe001             | overlay off
        | each check has its own colour, shown if it fails; green if none does

        move.w  #0x0f00,%d7             | red: chip memory
        move.l  #0x12345678,0x1000      | chip memory
        cmpi.l  #0x12345678,0x1000
        bne     show

        move.w  #0x0ff0,%d7             | yellow: above chip memory
        move.l  #0,0x200000             | nothing above it: reads back all ones
        cmpi.l  #-1,0x200000
        bne     show
        move.w  #0x00ff,%d7             | cyan: high up
        move.l  #0,0x10000000           | nothing high up either
        cmpi.w  #-1,0x10000000
        bne     show
        move.w  #0x0f0f,%d7             | magenta: diagnostic ROM
        move.w  #0,0xf00000             | nor a diagnostic ROM
        cmpi.w  #-1,0xf00000
        bne     show

        move.w  #0x000f,%d7             | blue: registers at 0xC00000
        move.w  #0x7fff,0xc0009a        | no memory at 0xC00000: the chip registers show through
        move.w  #0x8008,0xc0009a        | set PORTS in INTENA
        move.w  0xc0001c,%d0            | INTENAR
        andi.w  #0x0008,%d0
        beq     show
        move.w  #0x7fff,0xdff09a

        move.w  #0x0fff,%d7             | white: floppy
        btst    #2,0xbfe001             | the floppy drive is empty
        bne     show

        move.w  #0x0f80,%d7             | orange: the ROM was written
        move.l  #0,0xf80000            | the ROM cannot be written
        cmpi.l  #0x11114ef9,0xf80000
        bne     show
        move.w  #0x0888,%d7             | grey: no second copy
        cmpi.l  #0x11114ef9,0xfc0000    | and is seen twice
        bne     show

        move.w  #0x00f0,%d7             | green
show:   movea.l #0x10000,%a0            | one empty plane
        move.w  #0x2800/4-1,%d0
clear:  clr.l   (%a0)+
        dbra    %d0,clear
        lea     copper(%pc),%a0
        movea.l #0x1000,%a1
        move.w  #(copend-copper)/4-1,%d0
copy:   move.l  (%a0)+,(%a1)+
        dbra    %d0,copy
        move.w  %d7,0x1000+(colour-copper)+2
        move.l  #0x1000,0xdff080
        move.w  #0,0xdff088
        move.w  #0x8380,0xdff096
wait:   move.w  0xdff006,%d0
        bra     wait

        .balign 4
copper: .word   0x008e,0x2c81, 0x0090,0x2cc1, 0x0092,0x0038, 0x0094,0x00d0
        .word   0x0100,0x1200, 0x0102,0, 0x0104,0, 0x0108,0, 0x010a,0, 0x01fc,0
        .word   0x00e0,1, 0x00e2,0x0000
colour: .word   0x0180,0x0000
        .word   0xffff,0xfffe
copend:
