; SPDX-License-Identifier: GPL-2.0-only
;
; The diagnostic area of the directory drive's board (h6/dosdir_h6.c): the DOS devices SH0: (the shared folder), DH0:
; and DH1: (drives that are folders) and CD0: (a CD image), and their one handler. Kickstart
; copies the area to memory while it sets the boards up and calls the DiagPoint there, which makes the device node and
; adds it as a boot node that has its handler started and can be booted from if the board says so. So all of this runs from a copy,
; wherever that lands: everything is relative to the PC.
;
; The handler decides nothing. It puts each packet in a request block and writes the block's address to a register of
; the board; the host answers the packet, and says with flags what the handler has to do about memory.
;
; CD0:'s disc can change at any time. Its handler looks at a register once a second (timer.device answers to the packets'
; own port) and after a change exchanges the volume on DOS's list and tells input.device, by which Workbench knows.

REG_REQUEST     equ     $4000
REG_BOOT        equ     $4004           ; a byte a volume: the boot priority, -128 for none
REG_HERE        equ     $4008           ; a byte a volume: 1 if it is there
REG_CHANGED     equ     $400c           ; a byte: another after each change of CD0:'s disc
REG_DISC        equ     $4010           ; the request block's address, written: rq_Volume is new, what is in the drive?
VOLUMES         equ     4
CD              equ     3

; the request block, as in h6/dosdir_h6.c
RQ_PACKET       equ     0
RQ_SPARE        equ     4               ; memory for one struct FileLock
RQ_VOLUME       equ     8               ; memory for the volume's DosList entry and its name
RQ_PORT         equ     12
RQ_FLAGS        equ     16
RQ_FREE         equ     20
RQ_SIZE         equ     24
; and what the handler keeps behind it
FR_LAST         equ     24              ; a byte: REG_CHANGED when the volume was last exchanged
FR_LISTED       equ     25              ; a byte: rq_Volume is on DOS's list
FR_CD           equ     26              ; a byte: this is CD0:'s handler
FR_DOS          equ     28
FR_TIMER        equ     32              ; a struct timerequest
FR_IO           equ     72              ; a struct IOStdReq
FR_EVENT        equ     120             ; a struct InputEvent
FRAME           equ     144

SPARE_USED      equ     0               ; bit numbers
FREE_LOCK       equ     1
MORE            equ     2
VOLUME_FREE     equ     3
DISC_IN         equ     4

LOCK_SIZE       equ     20
VOLUME_SIZE     equ     76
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
OpenDevice      equ     -444
CloseDevice     equ     -450
DoIO            equ     -456
SendIO          equ     -462
; expansion
AddBootNode     equ     -36
MakeDosNode     equ     -144
; dos
AddDosEntry     equ     -678
UnLockDosList   equ     -660
AttemptLockDosList equ  -666
RemDosEntry     equ     -672
LIST            equ     $a              ; LDF_VOLUMES|LDF_WRITE

io_Command      equ     28
io_Length       equ     36
io_Data         equ     40
TR_ADDREQUEST   equ     9
IND_WRITEEVENT  equ     11
DISKREMOVED     equ     $0f             ; IECLASS_
DISKINSERTED    equ     $10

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
        lea     -FRAME(sp),sp
        move.l  sp,a5
        move.l  a5,a0
        moveq   #FRAME/4-1,d0
.clear:
        clr.l   (a0)+
        dbf     d0,.clear
        move.l  board(pc),a3
        move.l  a4,RQ_PORT(a5)
        moveq   #VOLUME_SIZE,d0
        move.l  #MEMF,d1
        jsr     AllocMem(a6)
        move.l  d0,RQ_VOLUME(a5)

        bsr     serve                   ; the startup packet
        move.l  12(a2),d7               ; dp_Res1
        moveq   #CD,d0
        cmp.l   24(a2),d0               ; dp_Arg2, which is dn_Startup
        seq     FR_CD(a5)
        bsr     reply
        tst.l   d7
        beq.s   .refused

        ; only now that whoever started us has its answer: the volume, on DOS's list
        lea     dosname(pc),a1
        moveq   #36,d0
        jsr     OpenLibrary(a6)
        tst.l   d0
        beq.s   .loop
        move.l  d0,FR_DOS(a5)
        tst.b   FR_CD(a5)
        beq.s   .plain
        bsr     watch
        bra.s   .loop
.plain:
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
        lea     FRAME(sp),sp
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
        lea     FR_TIMER(a5),a0
        cmp.l   a0,d0
        bne.s   .packet
        bsr     tick                    ; a second has gone by
        bra.s   serve
.packet:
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

; CD0: from here on. The disc that is in at the start, and the first of the seconds
watch:
        move.b  REG_CHANGED(a3),d0
        not.b   d0
        move.b  d0,FR_LAST(a5)          ; not the same as now, whatever that is
        lea     FR_TIMER(a5),a1
        move.l  a4,14(a1)               ; mn_ReplyPort
        move.w  #40,18(a1)
        lea     timername(pc),a0
        moveq   #1,d0                   ; UNIT_VBLANK
        moveq   #0,d1
        jsr     OpenDevice(a6)
        tst.l   d0
        beq.s   tick
        bra.s   exchange                ; without a clock only this disc is ever seen
tick:
        move.b  REG_CHANGED(a3),d0
        cmp.b   FR_LAST(a5),d0
        beq.s   .again
        bsr.s   exchange
.again:
        lea     FR_TIMER(a5),a1
        move.w  #TR_ADDREQUEST,io_Command(a1)
        moveq   #1,d0
        move.l  d0,32(a1)               ; tv_secs
        clr.l   36(a1)
        jmp     SendIO(a6)

; the old volume off DOS's list, the new one on it. Where something is in the way FR_LAST stays, and it is tried again
exchange:
        movem.l d2-d4/a2,-(sp)
        moveq   #0,d4                   ; d4: a volume went
        move.b  REG_CHANGED(a3),d3      ; before anything is asked: a change from now on is another one
        moveq   #VOLUME_SIZE,d0
        move.l  #MEMF,d1
        jsr     AllocMem(a6)
        move.l  d0,d2                   ; d2: the new volume's memory
        beq     .out
        tst.b   FR_LISTED(a5)
        beq.s   .off
        move.l  FR_DOS(a5),a6
        moveq   #LIST,d1                ; not LockDosList: who has the list may be waiting for us
        jsr     AttemptLockDosList(a6)
        moveq   #1,d1                   ; Kickstart 2 and 3.0 may say 1 for no
        cmp.l   d1,d0
        bhi.s   .locked
        move.l  4.w,a6
        move.l  d2,a1
        moveq   #VOLUME_SIZE,d0
        jsr     FreeMem(a6)
        bra     .out
.locked:
        move.l  RQ_VOLUME(a5),d1
        jsr     RemDosEntry(a6)
        moveq   #LIST,d1
        jsr     UnLockDosList(a6)
        move.l  4.w,a6
        clr.b   FR_LISTED(a5)
        moveq   #1,d4
.off:
        move.l  RQ_VOLUME(a5),a2
        move.l  d2,RQ_VOLUME(a5)
        move.l  a5,REG_DISC(a3)
        move.l  RQ_FLAGS(a5),d2
        move.b  d3,FR_LAST(a5)
        btst    #VOLUME_FREE,d2
        beq.s   .held                   ; a lock still points to it: 76 bytes stay behind
        move.l  a2,a1
        moveq   #VOLUME_SIZE,d0
        jsr     FreeMem(a6)
.held:
        btst    #DISC_IN,d2
        beq.s   .empty
        move.l  FR_DOS(a5),a6
        move.l  RQ_VOLUME(a5),d1
        jsr     AddDosEntry(a6)
        move.l  4.w,a6
        tst.l   d0
        sne     FR_LISTED(a5)
.empty:
        tst.b   d4
        beq.s   .new
        moveq   #DISKREMOVED,d0
        bsr.s   event
.new:
        btst    #DISC_IN,d2
        beq.s   .out
        moveq   #DISKINSERTED,d0
        bsr.s   event
.out:
        movem.l (sp)+,d2-d4/a2
        rts

; an input event of class d0, as other file systems send for their disks
event:
        lea     FR_EVENT(a5),a0
        clr.l   (a0)
        clr.l   4(a0)
        clr.l   8(a0)
        move.b  d0,4(a0)                ; ie_Class
        lea     FR_IO(a5),a1
        move.l  a4,14(a1)
        move.w  #48,18(a1)
        lea     inputname(pc),a0
        moveq   #0,d0
        moveq   #0,d1
        jsr     OpenDevice(a6)
        tst.l   d0
        bne.s   .none
        lea     FR_IO(a5),a1
        move.w  #IND_WRITEEVENT,io_Command(a1)
        moveq   #22,d0
        move.l  d0,io_Length(a1)
        lea     FR_EVENT(a5),a0
        move.l  a0,io_Data(a1)
        jsr     DoIO(a6)
        lea     FR_IO(a5),a1
        jsr     CloseDevice(a6)
.none:
        rts

        cnop    0,4
segend:

name:
        dc.b    "BareMetal1200 directory drive",0
devicenames:
        dc.b    "SH0",0,"DH0",0,"DH1",0,"CD0",0
execname:
        dc.b    "share.device",0
dosname:
        dc.b    "dos.library",0
timername:
        dc.b    "timer.device",0
inputname:
        dc.b    "input.device",0
        even
end:
