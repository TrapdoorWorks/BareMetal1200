; SPDX-License-Identifier: GPL-2.0-only
;
; uaegfx.card, the graphics card library a WinUAE drive asks for by name, in the diagnostic area of a Zorro II board of
; our own (h6/rtg_h6.c). Kickstart copies the area to memory while it sets the boards up and calls the DiagPoint there,
; which makes the library. So all of this runs from a copy, wherever that lands: everything is relative to the PC.
;
; The card's work is done by the host. Every function the BoardInfo offers hands its arguments to the board's registers
; and reads its result back from one.

BOARD           equ     34              ; in our library base: where the board is, after struct Library
LIBSIZE         equ     38

; the board's registers: below $8000, as a 16 bit offset has a sign
REG_ARGS        equ     $4000           ; d0-d7, a0-a3
REG_CALL        equ     $4030           ; a word: which function; the host does it
REG_RESULT      equ     $4034
REG_MEMORY      equ     $4038           ; how much memory the card has, in bytes

VRAM            equ     $20000000       ; the card's memory, as h6/rtg_h6.c maps it

; struct BoardInfo, the parts set here (Picasso96's, as WinUAE's picasso96.h gives it)
bi_RegisterBase         equ     0
bi_MemoryBase           equ     4
bi_MemorySize           equ     12
bi_BoardName            equ     16
bi_BoardType            equ     170
bi_PaletteChipType      equ     174
bi_GraphicsControllerType equ   178
bi_BitsPerCannon        equ     184
bi_Flags                equ     186
bi_RGBFormats           equ     200
bi_MaxHorValue          equ     202     ; then MaxVerValue, MaxHorResolution, MaxVerResolution: five words each
bi_MemoryClock          equ     250
bi_PixelClockCount      equ     254     ; five longs
bi_Functions            equ     282     ; SetSwitch, the first

BT_UAEGFX       equ     14
RGBFORMATS      equ     $212            ; CLUT, R5G6B5 little endian, B8G8R8A8
MAX_WIDTH       equ     1280
MAX_HEIGHT      equ     720
BIF_GRANTDIRECTACCESS equ $04000000
BIF_HARDWARESPRITE equ 1

bi_ResolutionsList      equ     158     ; an exec list of struct LibResolution
RESOLUTION      equ     224             ; one of ours: a LibResolution and its three ModeInfos

FUNCTIONS       equ     63              ; SetSwitch to SetSpriteColor, by place in the BoardInfo
STUB            equ     8               ; the size of one stub

diag:
        dc.b    $90,0                   ; DAC_WORDWIDE | DAC_CONFIGTIME
        dc.w    end-diag
        dc.w    diagpoint-diag
        dc.w    bootpoint-diag          ; nothing to boot from, but without one the area is not copied
        dc.w    name-diag
        dc.w    0,0

; a0: the board, a6: ExecBase. d0 not 0: keep the copy
diagpoint:
        movem.l d2-d7/a2-a6,-(sp)
        move.l  a0,a4
        lea     vectors(pc),a0
        sub.l   a1,a1                   ; no InitStruct table
        lea     init(pc),a2
        moveq   #LIBSIZE,d0
        moveq   #0,d1
        jsr     -84(a6)                 ; MakeLibrary
        tst.l   d0
        beq.s   .out
        move.l  d0,a1
        move.l  a4,BOARD(a1)
        jsr     -396(a6)                ; AddLibrary
        moveq   #1,d0
.out:
        movem.l (sp)+,d2-d7/a2-a6
        rts

bootpoint:
        moveq   #0,d0
        rts

; d0: the new library base
init:
        move.l  d0,a1
        move.b  #9,8(a1)                ; NT_LIBRARY
        lea     name(pc),a0
        move.l  a0,10(a1)
        move.b  #6,14(a1)               ; LIBF_CHANGED | LIBF_SUMUSED
        move.w  #1,20(a1)               ; version
        lea     idstring(pc),a0
        move.l  a0,24(a1)
        rts

vectors:
        dc.w    -1                      ; offsets from here
        dc.w    open-vectors
        dc.w    close-vectors
        dc.w    nothing-vectors         ; Expunge
        dc.w    nothing-vectors         ; reserved
        dc.w    findcard-vectors        ; -30
        dc.w    initcard-vectors        ; -36
        dc.w    -1

open:
        addq.w  #1,32(a6)
        move.l  a6,d0
        rts
close:
        subq.w  #1,32(a6)
nothing:
        moveq   #0,d0
        rts

; a0: BoardInfo. d0: there is a card
findcard:
        move.l  BOARD(a6),a1
        move.l  a1,bi_RegisterBase(a0)
        move.l  #VRAM,bi_MemoryBase(a0)
        move.l  REG_MEMORY(a1),bi_MemorySize(a0)
        moveq   #-1,d0
        rts

; a0: BoardInfo, a1: the monitor's tool types. d0: it is set up
initcard:
        lea     cardname(pc),a1
        move.l  a1,bi_BoardName(a0)
        moveq   #BT_UAEGFX,d0
        move.l  d0,bi_BoardType(a0)
        clr.l   bi_PaletteChipType(a0)
        clr.l   bi_GraphicsControllerType(a0)
        move.w  #8,bi_BitsPerCannon(a0)
        move.w  #RGBFORMATS,bi_RGBFormats(a0)
        or.l    #BIF_GRANTDIRECTACCESS|BIF_HARDWARESPRITE,bi_Flags(a0)
        move.l  #200000000,bi_MemoryClock(a0)

        lea     bi_MaxHorValue(a0),a1
        moveq   #10-1,d1                ; MaxHorValue and MaxVerValue
.value:
        move.w  #$4000,(a1)+
        dbra    d1,.value
        moveq   #5-1,d1
.width:
        move.w  #MAX_WIDTH,(a1)+
        dbra    d1,.width
        moveq   #5-1,d1
.height:
        move.w  #MAX_HEIGHT,(a1)+
        dbra    d1,.height
        moveq   #1,d0
        lea     bi_PixelClockCount(a0),a1
        moveq   #5-1,d1
.clock:
        move.l  d0,(a1)+
        dbra    d1,.clock

        move.l  a0,-(sp)                ; the BoardInfo, for the functions below
        ; the screen modes: each on the card's list of them, pointing at its ModeInfo for each depth
        move.l  a2,-(sp)
        lea     bi_ResolutionsList(a0),a2
        tst.l   8(a2)                   ; a list nobody has set up yet?
        bne.s   .listed
        move.l  a2,8(a2)                ; lh_TailPred
        clr.l   4(a2)                   ; lh_Tail
        lea     4(a2),a1
        move.l  a1,(a2)                 ; lh_Head
.listed:
        lea     resolutions(pc),a1
        moveq   #RESOLUTIONS-1,d1
.resolution:
        lea     14(a1),a2
        move.l  a2,10(a1)               ; ln_Name: the P96ID
        move.l  a0,72(a1)               ; BoardInfo
        lea     80(a1),a2
        move.l  a2,56(a1)               ; Modes[CHUNKY]
        lea     128(a1),a2
        move.l  a2,60(a1)               ; Modes[HICOLOR]
        lea     176(a1),a2
        move.l  a2,68(a1)               ; Modes[TRUEALPHA]
        lea     bi_ResolutionsList+4(a0),a2     ; AddTail
        move.l  a2,(a1)
        move.l  bi_ResolutionsList+8(a0),a2
        move.l  a2,4(a1)
        move.l  a1,(a2)
        move.l  a1,bi_ResolutionsList+8(a0)
        lea     RESOLUTION(a1),a1
        dbra    d1,.resolution
        move.l  (sp)+,a2

        lea     offered(pc),a1          ; the functions the card has, by their places
.function:
        moveq   #0,d1
        move.b  (a1)+,d1
        bmi.s   .done
        lsl.w   #2,d1
        lea     stubs(pc),a0
        adda.w  d1,a0
        adda.w  d1,a0                   ; eight bytes a stub
        move.l  a0,d0
        move.l  (sp),a0                 ; the BoardInfo
        lea     bi_Functions(a0),a0
        adda.w  d1,a0
        move.l  d0,(a0)
        bra.s   .function
.done:
        addq.l  #4,sp
        moveq   #-1,d0
        rts

; a stub per function, in the order of the BoardInfo: each pushes its number
stubs:
number  set     0
        rept    FUNCTIONS
        move.w  #number,-(sp)
        bra.w   call
number  set     number+1
        endr

; a0: BoardInfo, whose RegisterBase is the board; the other arguments as the function takes them
call:
        move.l  a2,-(sp)
        move.l  bi_RegisterBase(a0),a2
        move.l  d0,REG_ARGS(a2)
        move.l  d1,REG_ARGS+4(a2)
        move.l  d2,REG_ARGS+8(a2)
        move.l  d3,REG_ARGS+12(a2)
        move.l  d4,REG_ARGS+16(a2)
        move.l  d5,REG_ARGS+20(a2)
        move.l  d6,REG_ARGS+24(a2)
        move.l  d7,REG_ARGS+28(a2)
        move.l  a0,REG_ARGS+32(a2)
        move.l  a1,REG_ARGS+36(a2)
        move.l  (sp),REG_ARGS+40(a2)    ; a2 as it came
        move.l  a3,REG_ARGS+44(a2)
        move.w  4(sp),REG_CALL(a2)
        move.l  REG_RESULT(a2),d0
        move.l  (sp)+,a2
        addq.l  #2,sp
        rts

offered:                                ; SetSwitch to SetReadPlane and WaitVerticalSync, WaitBlitter; the blits
        dc.b    0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,18
        dc.b    23,25,27,29,31,33,37,39
        dc.b    59,60,61,62,-1          ; the pointer
        even

; struct ModeInfo. width, height, depth
MODE    macro
        dcb.b   14,0                    ; an exec node, not on a list
        dc.w    0                       ; OpenCount
        dc.w    1                       ; Active
        dc.w    \1,\2
        dc.b    \3,0                    ; Depth, Flags
        dc.w    \1+8,8,2,2              ; HorTotal, HorBlankSize, HorSyncStart, HorSyncSize
        dc.b    0,0                     ; skews
        dc.w    \2+8,8,2,2              ; the same down
        dc.b    98,14                   ; numerator, denominator of the clock
        dc.l    (\1+8)*(\2+8)*50        ; PixelClock
        endm

; struct LibResolution and its ModeInfos. width, height, WinUAE's number for the size: DisplayID 0x50nn1000
RES     macro
        dcb.b   14,0                    ; the node
        dc.b    "P96-0:"
        dcb.b   22,0                    ; Name
        dc.l    $50001000+(\3<<16)       ; DisplayID
        dc.w    \1,\2
        dc.w    2                       ; Flags: P96F_PUBLIC
        dcb.l   5,0                     ; Modes
        dc.l    0                       ; BoardInfo
        dcb.b   4,0
        MODE    \1,\2,8
        MODE    \1,\2,16
        MODE    \1,\2,32
        endm

        even
resolutions:                            ; what the 1280x720 picture can show
        RES     320,240,1
        RES     640,480,3
        RES     800,600,4
        RES     1280,720,142
RESOLUTIONS     equ     4

name:
        dc.b    "uaegfx.card",0
idstring:
        dc.b    "uaegfx.card 1.0 (BareMetal1200)",13,10,0
cardname:
        dc.b    "UAE",0
        even
end:
