# Introduction

BareMetal1200 runs an Amiga on THE A1200 with no operating system underneath it. THE A1200 is built around an Allwinner
H6 (a quad-core ARM Cortex-A53 chip); normally it runs Trapdoor Linux and emulates the Amiga in Amiberry, on top of that
Linux system. BareMetal1200 instead starts the Amiga directly: one of the H6's cores runs [Emu68](https://github.com/michalsc/Emu68),
which translates 68000 code into ARM code as it runs, and a second core runs a software implementation of the Amiga's
AGA chipset (from [EMU68AGA Bare Metal](https://github.com/futureretrofusion/EMU68AGA-Bare-Metal)). There is no Linux,
no Amiberry, and nothing else running alongside the Amiga.

**Status.** This is early, hobbyist software, not a finished product. On a real THE A1200, confirmed working: Kickstart
3.1 and Workbench boot from a hard drive image on a USB stick, with changes kept between sessions; the keyboard and
mouse; sound over HDMI; floppy disk images in DF0/DF1 picked from an on-screen menu; a graphics card (WinUAE's `uaegfx`)
giving Workbench a bigger screen; and `bsdsocket.library`, so Amiga programs can use the network. Some things (gamepads,
some of the chip-level test programs) are tested on a PC or in an emulator but not yet tried on a real machine; this
guide says so where it matters.

**What this release covers.** There is no installer yet, and nothing here writes to THE A1200's internal flash (NAND).
Everything in this guide is started from a PC, over USB, with the machine held in FEL mode (a recovery mode built into
the H6 chip itself, independent of whatever is on the NAND). Unplugging the machine's power always gets it back to
whatever it normally boots. A later release may add a way to put BareMetal1200 on the NAND itself, as an alternative to
Trapdoor Linux; that is not part of this one.

**You supply your own Kickstart ROM.** Kickstart ROM images are licensed software owned by Cloanto/Hyperion and are not
part of this project or its downloads. You need a legally obtained Kickstart 3.1 ROM image (from your own Amiga, or a
licensed source such as Cloanto's Amiga Forever) to get a working Amiga out of this.
