# Introduction

BareMetal1200 runs an Amiga on THE A1200 with no operating system underneath it. THE A1200 is built around an Allwinner
H6 (a quad-core ARM Cortex-A53 chip), and its own system emulates the Amiga on top of Linux. BareMetal1200 instead
starts the Amiga directly: one of the H6's cores runs [Emu68](https://github.com/michalsc/Emu68), which translates 68000
code into ARM code as it runs, and a second core runs a software implementation of the Amiga's AGA chipset (from
[EMU68AGA Bare Metal](https://github.com/futureretrofusion/EMU68AGA-Bare-Metal)). There is nothing else running alongside
the Amiga.

**Status.** This is early, hobbyist software, not a finished product. On a real THE A1200, confirmed working: Kickstart
3.1 and Workbench boot from a hard drive image on a USB stick, with changes kept between sessions; the keyboard and
mouse; sound over HDMI; floppy disk images in DF0/DF1 picked from an on-screen menu; a graphics card (WinUAE's `uaegfx`)
giving Workbench a bigger screen; and `bsdsocket.library`, so Amiga programs can use the network. Some things (gamepads,
some of the chip-level test programs) are tested on a PC or in an emulator but not yet tried on a real machine; this
guide says so where it matters.

**How it gets onto the machine.** BareMetal1200 is an app for [trapdoor](https://github.com/TrapdoorWorks/trapdoor), a
boot menu for THE A1200. trapdoor does the installing and the starting; BareMetal1200 is a folder on trapdoor's USB
stick. Nothing of BareMetal1200 is written to the machine's internal flash (NAND).

**You supply your own Kickstart ROM.** Kickstart ROM images are licensed software owned by Cloanto/Hyperion and are not
part of this project or its downloads. You need a legally obtained Kickstart 3.1 ROM image (from your own Amiga, or a
licensed source such as Cloanto's Amiga Forever) to get a working Amiga out of this.
