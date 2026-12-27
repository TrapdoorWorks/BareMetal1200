; SPDX-License-Identifier: GPL-2.0-only
;
; The diagnostic area of the directory drive's board (h6/dosdir_h6.c): the DOS devices SH0: (the shared folder), DH0:
; and DH1: (drives that are folders), and their one handler. Kickstart
; copies the area to memory while it sets the boards up and calls the DiagPoint there, which makes the device node and
; adds it as a boot node that has its handler started and can be booted from if the board says so. So all of this runs from a copy,
; wherever that lands: everything is relative to the PC.
;
; The handler decides nothing. It puts each packet in a request block and writes the block's address to a register of
; the board; the host answers the packet, and says with flags what the handler has to do about memory.

REG_REQUEST     equ     $4000
REG_BOOT        equ     $4004           ; a byte a volume: the boot priority, -128 for none
REG_HERE        equ     $4008           ; a byte a volume: 1 if it is there
VOLUMES         equ     3

; the request block, as in h6/dosdir_h6.c
RQ_PACKET       equ     0
RQ_SPARE        equ     4               ; memory for one struct FileLock
RQ_VOLUME       equ     8               ; memory for the volume's DosList entry and its name
RQ_PORT         equ     12
RQ_FLAGS        equ     16
RQ_FREE         equ     20
RQ_SIZE         equ     24

SPARE_USED      equ     0               ; bit numbers
FREE_LOCK       equ     1
MORE            equ     2

LOCK_SIZE       equ     20
VOLUME_SIZE     equ     52
MEMF            equ     $10001          ; MEMF_PUBLIC|MEMF_CLEAR

; exec
FindResident    equ     -96
FindTask        equ     -294
AllocMem        equ     -198
FreeMem         equ     -210
PutMsg          equ     -366
GetMsg          equ     -372
WaitPort        equ     -384
OpenLibrary     equ     -552
; expansion
AddBootNode     equ     -36
MakeDosNode     equ     -144
; dos
AddDosEntry     equ     -678

lib_Version     equ     20
pr_MsgPort      equ     92

diag:
        dc.b    $90,0                   ; DAC_WORDWIDE | DAC_CONFIGTIME
        dc.w    end-diag
        dc.w    diagpoint-diag
        dc.w    bootpoint-diag          ; strap calls it to boot; without one the area is not copied
        dc.w    name-diag
        dc.w    0,0

; a0: the board, a3: its ConfigDev, a5: ExpansionBase, a6: ExecBase. d0 not 0: keep the copy
diagpoint:
        movem.l d2-d7/a2-a6,-(sp)
        cmp.w   #36,lib_Version(a5)     ; AddBootNode is new in Kickstart 2.0
        blo     .no
        lea     board(pc),a1
        move.l  a0,(a1)
        move.l  a0,a2                   ; a2: the board
        moveq   #0,d3                   ; d3: the volume
        moveq   #0,d4                   ; d4: how many boot nodes were added
.volume:
        lea     REG_HERE(a2),a0
        tst.b   (a0,d3.w)
        beq     .next
        lea     REG_BOOT(a2),a0
        move.b  (a0,d3.w),d2            ; d2: the boot priority
        ext.w   d2
        ext.l   d2
        lea     bootpri(pc),a1
        move.l  d2,(a1)
        lea     parameters(pc),a0
        move.w  d3,d0
        lsl.w   #2,d0
        lea     devicenames(pc),a1
        adda.w  d0,a1                   ; four bytes a name
        move.l  a1,(a0)
        lea     execname(pc),a1
        move.l  a1,4(a0)
        move.l  d3,8(a0)                ; the unit
        move.l  a5,a6
        jsr     MakeDosNode(a6)
        tst.l   d0
        beq.s   .next
        move.l  d0,a0                   ; the DeviceNode
        move.l  #8192,20(a0)            ; dn_StackSize
        moveq   #5,d1
        move.l  d1,24(a0)               ; dn_Priority
        move.l  d3,28(a0)               ; dn_Startup: the volume, which the handler's first packet brings
        lea     segment(pc),a1
        move.l  a1,d1
        lsr.l   #2,d1
        move.l  d1,32(a0)               ; dn_SegList
        moveq   #-1,d1
        move.l  d1,36(a0)               ; dn_GlobalVec: no BCPL
        move.l  d2,d0
        moveq   #1,d1                   ; ADNF_STARTPROC
        move.l  a3,a1
        jsr     AddBootNode(a6)
        tst.l   d0
        beq.s   .next
        addq.w  #1,d4
.next:
        addq.w  #1,d3
        cmp.w   #VOLUMES,d3
        blo     .volume
        tst.w   d4
        beq.s   .no
        moveq   #1,d0
        bra.s   .out
.no:
        moveq   #0,d0
.out:
        movem.l (sp)+,d2-d7/a2-a6
        rts

; strap has chosen to boot from the node: start DOS, which makes it SYS:
bootpoint:
        lea     dosname(pc),a1
        jsr     FindResident(a6)
        tst.l   d0
        beq.s   .none
        move.l  d0,a0
        move.l  22(a0),a0               ; rt_Init
        jsr     (a0)
.none:
        moveq   #0,d0
        rts

board:
        dc.l    0

; for MakeDosNode: the names, unit, flags and the environment, which nothing reads
parameters:
        dc.l    0,0,0,0
        dc.l    16                      ; de_TableSize
        dc.l    128,0,1,1,1,2,0,0,0,0,1,0,$7fffffff,$fffffffe
bootpri:
        dc.l    -128,$444f5300          ; de_BootPri (patched), de_DosType

; a segment list of one: the size, the next one, the code
        cnop    0,4
        dc.l    segend-segment+4
segment:
        dc.l    0

; a4: our message port, a5: the request block, a3: the board, a2: the packet, a6: ExecBase
handler:
        move.l  4.w,a6
        sub.l   a1,a1
        jsr     FindTask(a6)
        move.l  d0,a4
        lea     pr_MsgPort(a4),a4
        lea     -RQ_SIZE(sp),sp
        move.l  sp,a5
        move.l  board(pc),a3
        move.l  a4,RQ_PORT(a5)
        clr.l   RQ_SPARE(a5)
        moveq   #VOLUME_SIZE,d0
        move.l  #MEMF,d1
        jsr     AllocMem(a6)
        move.l  d0,RQ_VOLUME(a5)

        bsr     serve                   ; the startup packet
        move.l  12(a2),d7               ; dp_Res1
        bsr     reply
        tst.l   d7
        beq.s   .refused

        ; only now that whoever started us has its answer: the volume, on DOS's list
        lea     dosname(pc),a1
        moveq   #36,d0
        jsr     OpenLibrary(a6)
        tst.l   d0
        beq.s   .loop
        move.l  a6,-(sp)
        move.l  d0,a6
        move.l  RQ_VOLUME(a5),d1
        jsr     AddDosEntry(a6)
        move.l  (sp)+,a6
.loop:
        bsr     serve
        bsr     reply
        bra.s   .loop

.refused:
        move.l  RQ_SPARE(a5),d0
        beq.s   .nospare
        move.l  d0,a1
        moveq   #LOCK_SIZE,d0
        jsr     FreeMem(a6)
.nospare:
        move.l  RQ_VOLUME(a5),d0
        beq.s   .gone
        move.l  d0,a1
        moveq   #VOLUME_SIZE,d0
        jsr     FreeMem(a6)
.gone:
        lea     RQ_SIZE(sp),sp
        moveq   #0,d0
        rts

; wait for a packet and have the host answer it
serve:
        move.l  a4,a0
        jsr     WaitPort(a6)
        move.l  a4,a0
        jsr     GetMsg(a6)
        tst.l   d0
        beq.s   serve
        move.l  d0,a0
        move.l  10(a0),a2               ; ln_Name is the packet
        move.l  a2,RQ_PACKET(a5)
        tst.l   RQ_SPARE(a5)
        bne.s   .ask
        bsr.s   spare
.ask:
        move.l  a5,REG_REQUEST(a3)      ; done by the time the next instruction runs
        move.l  RQ_FLAGS(a5),d2
        btst    #SPARE_USED,d2
        beq.s   .kept
        bsr.s   spare
.kept:
        btst    #FREE_LOCK,d2
        beq.s   .nofree
        move.l  RQ_FREE(a5),a1
        moveq   #LOCK_SIZE,d0
        jsr     FreeMem(a6)
.nofree:
        btst    #MORE,d2
        bne.s   .ask
        rts

; a new spare FileLock; 0 if there is no memory, and then the host says so to whoever wants a lock
spare:
        moveq   #LOCK_SIZE,d0
        move.l  #MEMF,d1
        jsr     AllocMem(a6)
        move.l  d0,RQ_SPARE(a5)
        rts

reply:
        move.l  (a2),a1                 ; dp_Link: the message
        move.l  4(a2),a0                ; dp_Port: whose
        move.l  a4,4(a2)
        jsr     PutMsg(a6)
        rts

        cnop    0,4
segend:

name:
        dc.b    "BareMetal1200 directory drive",0
devicenames:
        dc.b    "SH0",0,"DH0",0,"DH1",0
execname:
        dc.b    "share.device",0
dosname:
        dc.b    "dos.library",0
        even
end:
