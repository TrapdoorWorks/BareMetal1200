; SPDX-License-Identifier: GPL-2.0-only
;
; bsdsocket.library, in the diagnostic area of a Zorro II board of our own (h6/bsd_h6.c). Kickstart copies the area to
; memory while it sets the boards up and calls the DiagPoint there, which makes the library. So all of this runs from a
; copy, wherever that lands: everything is relative to the PC.
;
; The library knows nothing about sockets. Every function puts d0-d3 and a0-a3 in a request block on the caller's stack
; and writes the block's address to a register of the board; the host does the work and says how it went: done, again
; (more to move), or wait. To wait is to Wait() for the signals the host names and one of our own, then ask again. When
; the host has a reason to wake a task, the board raises INT2 and the server here Signal()s what the host says.
;
; As in AmiTCP, every OpenLibrary gives a base of its own: a copy of the library's jump table with its own context.

REG_REQUEST     equ     $4000           ; as in h6/bsd_h6.c
REG_EVTASK      equ     $4010
REG_EVSIGS      equ     $4014
REG_EVACK       equ     $4018

; the request block, as in h6/bsd_h6.c
RQ_FUNC         equ     0
RQ_FLAGS        equ     2
RQ_CTX          equ     4
RQ_ARGS         equ     8               ; d0-d3, a0-a3
RQ_TASK         equ     40
RQ_GOT          equ     44
RQ_RESULT       equ     48
RQ_STATUS       equ     52
RQ_WAITMASK     equ     56
RQ_SETSIGS      equ     60
RQ_CLRSIGS      equ     64
RQ_SIZE         equ     68

ST_AGAIN        equ     2
F_OPEN          equ     100
F_CLOSE         equ     101

; our library base, after struct Library (34 bytes)
LB_EXEC         equ     34
LB_BOARD        equ     38
LB_CTX          equ     42              ; an opener's base, from here:
LB_WAKE         equ     46              ; the mask of our signal
LB_MASTER       equ     50
LB_TASK         equ     54              ; who opened it, and so owns the signal
LB_SIGBIT       equ     58
LB_BUFFERS      equ     60              ; hostent and the like, which the host writes
CHILD_SIZE      equ     LB_BUFFERS+640
LB_INT          equ     60              ; the base in the library list: a struct Interrupt
LIBSIZE         equ     LB_INT+22

lib_NegSize     equ     16
lib_Version     equ     20
lib_OpenCnt     equ     32
ThisTask        equ     276
INTB_PORTS      equ     3
MEMF            equ     $10001          ; MEMF_PUBLIC|MEMF_CLEAR

; exec
MakeLibrary     equ     -84
AddIntServer    equ     -168
AllocMem        equ     -198
FreeMem         equ     -210
SetSignal       equ     -306
Wait            equ     -318
Signal          equ     -324
AllocSignal     equ     -330
FreeSignal      equ     -336
AddLibrary      equ     -396
CacheClearU     equ     -636

FUNCTIONS       equ     56              ; socket to GetSocketEvents (46), and spares that only fail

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
        move.l  #LIBSIZE,d0
        moveq   #0,d1
        jsr     MakeLibrary(a6)
        tst.l   d0
        beq.s   .out
        move.l  d0,a3
        move.l  a6,LB_EXEC(a3)
        move.l  a4,LB_BOARD(a3)
        move.l  a3,a1
        jsr     AddLibrary(a6)
        lea     LB_INT(a3),a1
        move.b  #2,8(a1)                ; NT_INTERRUPT
        lea     name(pc),a0
        move.l  a0,10(a1)
        move.l  a3,14(a1)               ; is_Data
        lea     server(pc),a0
        move.l  a0,18(a1)
        moveq   #INTB_PORTS,d0
        jsr     AddIntServer(a6)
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
        move.w  #4,lib_Version(a1)
        move.w  #1,22(a1)               ; revision
        lea     idstring(pc),a0
        move.l  a0,24(a1)
        rts

vectors:
        dc.w    -1                      ; offsets from here
        dc.w    open-vectors
        dc.w    close-vectors
        dc.w    nothing-vectors         ; Expunge
        dc.w    nothing-vectors         ; reserved
number  set     0
        rept    FUNCTIONS
        dc.w    stubs+number*8-vectors
number  set     number+1
        endr
        dc.w    -1

nothing:
        moveq   #0,d0
        rts

; a6: the base in the library list. d0: a base for this opener, or 0
open:
        movem.l d2-d4/a2-a4/a6,-(sp)
        move.l  a6,a2
        move.l  LB_EXEC(a2),a6
        moveq   #-1,d0
        jsr     AllocSignal(a6)
        moveq   #0,d3
        move.b  d0,d3
        cmp.b   #-1,d0
        beq     .fail
        moveq   #0,d4
        move.w  lib_NegSize(a2),d4
        move.l  d4,d0
        add.l   #CHILD_SIZE,d0
        move.l  #MEMF,d1
        jsr     AllocMem(a6)
        tst.l   d0
        beq     .nomemory
        move.l  d0,a3                   ; the block: jump table, then base
        move.l  d0,a4
        add.l   d4,a4                   ; the base
        move.l  a2,a0                   ; copy the jump table and struct Library
        sub.l   d4,a0
        move.l  a3,a1
        move.l  d4,d0
        add.l   #34,d0
        lsr.l   #1,d0
.copy:
        move.w  (a0)+,(a1)+
        subq.l  #1,d0
        bne.s   .copy
        move.w  #CHILD_SIZE,18(a4)      ; lib_PosSize
        move.w  #1,lib_OpenCnt(a4)
        cmp.w   #37,lib_Version(a6)     ; the copied table is code
        blo.s   .noclear
        jsr     CacheClearU(a6)
.noclear:
        move.l  a6,LB_EXEC(a4)
        move.l  LB_BOARD(a2),LB_BOARD(a4)
        move.l  a2,LB_MASTER(a4)
        move.l  ThisTask(a6),LB_TASK(a4)
        move.b  d3,LB_SIGBIT(a4)
        moveq   #0,d0
        bset    d3,d0
        move.l  d0,LB_WAKE(a4)

        lea     -RQ_SIZE(sp),sp
        move.l  sp,a0
        moveq   #RQ_SIZE/2-1,d1
.clear:
        clr.w   (a0)+
        dbra    d1,.clear
        move.w  #F_OPEN,RQ_FUNC(sp)
        move.l  ThisTask(a6),RQ_TASK(sp)
        move.l  d0,RQ_ARGS(sp)          ; d0: our signal
        lea     LB_BUFFERS(a4),a0
        move.l  a0,RQ_ARGS+16(sp)       ; a0: the buffers
        move.l  LB_BOARD(a4),a0
        move.l  sp,d0
        move.l  d0,REG_REQUEST(a0)
        move.l  RQ_RESULT(sp),d0
        lea     RQ_SIZE(sp),sp
        move.l  d0,LB_CTX(a4)
        bne.s   .opened

        move.l  a3,a1                   ; no context left
        move.l  d4,d0
        add.l   #CHILD_SIZE,d0
        jsr     FreeMem(a6)
.nomemory:
        move.l  d3,d0
        jsr     FreeSignal(a6)
.fail:
        moveq   #0,d0
        bra.s   .out
.opened:
        addq.w  #1,lib_OpenCnt(a2)
        move.l  a4,d0
.out:
        movem.l (sp)+,d2-d4/a2-a4/a6
        rts

; a6: an opener's base
close:
        movem.l d2/a2-a3/a5-a6,-(sp)
        move.l  a6,a2
        tst.l   LB_MASTER(a2)           ; the base in the list itself: nothing of ours
        beq.s   .out
        move.l  LB_EXEC(a2),a6
        lea     -RQ_SIZE(sp),sp
        move.w  #F_CLOSE,RQ_FUNC(sp)
        clr.w   RQ_FLAGS(sp)
        move.l  LB_CTX(a2),RQ_CTX(sp)
        move.l  LB_BOARD(a2),a0
        move.l  sp,d0
        move.l  d0,REG_REQUEST(a0)
        lea     RQ_SIZE(sp),sp
        move.l  ThisTask(a6),d0
        cmp.l   LB_TASK(a2),d0          ; a signal can only be freed by its owner
        bne.s   .kept
        moveq   #0,d0
        move.b  LB_SIGBIT(a2),d0
        jsr     FreeSignal(a6)
.kept:
        move.l  LB_MASTER(a2),a0
        subq.w  #1,lib_OpenCnt(a0)
        moveq   #0,d0
        move.w  lib_NegSize(a2),d0
        move.l  a2,a1
        sub.l   d0,a1
        add.l   #CHILD_SIZE,d0
        jsr     FreeMem(a6)
.out:
        moveq   #0,d0
        movem.l (sp)+,d2/a2-a3/a5-a6
        rts

; a stub per function, in the order of the jump table: each pushes its number
stubs:
number  set     0
        rept    FUNCTIONS
        move.w  #number,-(sp)
        bra.w   call
number  set     number+1
        endr

; a6: the opener's base; d0-d3/a0-a3: the function's arguments. All but d0, d1, a0 and a1 are kept.
call:
        movem.l d2/a2-a3/a5-a6,-(sp)    ; 20 bytes; the function's number is above them
        lea     -RQ_SIZE(sp),sp
        move.l  sp,a5
        movem.l d0-d3/a0-a3,RQ_ARGS(a5)
        move.w  RQ_SIZE+20(sp),RQ_FUNC(a5)
        clr.w   RQ_FLAGS(a5)
        move.l  LB_CTX(a6),RQ_CTX(a5)
        move.l  LB_BOARD(a6),a3
        move.l  LB_WAKE(a6),d2
        move.l  LB_EXEC(a6),a6
        move.l  ThisTask(a6),RQ_TASK(a5)
        moveq   #0,d0                   ; the signals that are pending
        moveq   #0,d1
        jsr     SetSignal(a6)
        move.l  d0,RQ_GOT(a5)
.ask:
        move.l  a5,REG_REQUEST(a3)      ; done by the time the next instruction runs
        move.l  RQ_STATUS(a5),d0
        beq.s   .done
        clr.l   RQ_GOT(a5)
        subq.l  #ST_AGAIN,d0
        beq.s   .again
        move.l  RQ_WAITMASK(a5),d0
        or.l    d2,d0
        jsr     Wait(a6)
        and.l   RQ_WAITMASK(a5),d0
        move.l  d0,RQ_GOT(a5)
.again:
        move.w  #1,RQ_FLAGS(a5)
        bra.s   .ask
.done:
        move.l  RQ_SETSIGS(a5),d0
        move.l  d0,d1
        or.l    RQ_CLRSIGS(a5),d1
        beq.s   .signals
        jsr     SetSignal(a6)
.signals:
        move.l  RQ_RESULT(a5),d0
        lea     RQ_SIZE(sp),sp
        movem.l (sp)+,d2/a2-a3/a5-a6
        addq.l  #2,sp
        rts

; the INT2 server. a1: the base in the list. Z set: let the other servers look too
server:
        movem.l a2-a3/a6,-(sp)
        move.l  LB_BOARD(a1),a2
        move.l  LB_EXEC(a1),a6
.next:
        move.l  REG_EVTASK(a2),d0
        beq.s   .done
        move.l  d0,a3
        move.l  REG_EVSIGS(a2),d0
        move.l  d0,REG_EVACK(a2)
        move.l  a3,a1
        jsr     Signal(a6)
        bra.s   .next
.done:
        movem.l (sp)+,a2-a3/a6
        moveq   #0,d0
        rts

name:
        dc.b    "bsdsocket.library",0
idstring:
        dc.b    "bsdsocket.library 4.1 (BareMetal1200)",13,10,0
        even
end:
