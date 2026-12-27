| a "Kickstart" that only counts its starts on the first IDE drive, by the Amiga's own registers: it reads the number
| in sector 5000, adds one, writes the new number all over sector 6000+number and then all over sector 5000
    .text
    .globl _start
_start:
    .word 0x1114, 0x4ef9
    .long start

    .equ DATA, 0xda2000
    .equ COUNT, 0xda200a
    .equ LBA0, 0xda200e
    .equ LBA1, 0xda2012
    .equ LBA2, 0xda2016
    .equ SELECT, 0xda201a
    .equ CMD, 0xda201e

| address the sector in d0 and give command \c
    .macro command c
    move.b  #0xe0, SELECT
    move.b  #1, COUNT
    move.b  %d0, LBA0
    lsr.l   #8, %d0
    move.b  %d0, LBA1
    lsr.l   #8, %d0
    move.b  %d0, LBA2
    move.b  #\c, CMD
1:  move.b  CMD, %d1
    btst    #0, %d1             | error: stop here
    bne     halt
    btst    #3, %d1             | data request
    beq     1b
    .endm

start:
    move.w  #0x2700, %sr
    move.l  #5000, %d0
    command 0x20
    move.w  DATA, %d5
    swap    %d5
    move.w  DATA, %d5           | d5: the number
    move.w  #253, %d2
2:  move.w  DATA, %d3
    dbra    %d2, 2b
    addq.l  #1, %d5

    move.l  #6000, %d0
    add.l   %d5, %d0
    command 0x30
    move.w  #127, %d2
3:  move.l  %d5, %d3
    swap    %d3
    move.w  %d3, DATA
    move.w  %d5, DATA
    dbra    %d2, 3b

    move.l  #5000, %d0
    command 0x30
    move.w  #127, %d2
4:  move.l  %d5, %d3
    swap    %d3
    move.w  %d3, DATA
    move.w  %d5, DATA
    dbra    %d2, 4b
halt:
    stop    #0x2700
    bra     halt
