# BareMetal1200

An Amiga on THE A1200 with no operating system underneath.

**Status: early. Emu68 starts on a machine, over FEL, and prints on the TV; it runs a first small 68000 program (`m68k/`). There is nothing to install.**

## The idea

[Emu68](https://github.com/michalsc/Emu68) translates 68k code into ARM code and runs on the bare processor. With the AGA
chips in software beside it, a machine can start straight into the Amiga, without booting Linux first. On the Raspberry Pi 3
this exists as [EMU68AGA Bare Metal](https://github.com/futureretrofusion/EMU68AGA-Bare-Metal). THE A1200's Allwinner H6 has
the same kind of processor cores (Cortex-A53).

## What has to be built

| Part | Where it stands |
|---|---|
| Starting our own code on the machine | done in [trapdoor-linux](https://github.com/TrapdoorWorks/trapdoor-linux): boot chain, FEL loading, backup and restore |
| Emu68 on the H6 | runs the 68000 on one core and the chips on a second (`h6/`); seen on a machine |
| Picture over HDMI | a fixed 720p picture, set up by the boot loader (`hdmi/`) |
| Sound over HDMI | written (`h6/audio_h6.c`): Paula at 48 kHz, two short notes at the start; not yet heard on a machine |
| Mouse and keyboard | our own USB driver (`h6/usb_h6.c`, tested in QEMU by `usbtest/run.sh`); mouse and keyboard work on a machine, 2026-12-24 |
| Mice, gamepads, USB sticks | not started |
| AGA chips | from [EMU68AGA Bare Metal](https://github.com/futureretrofusion/EMU68AGA-Bare-Metal) (`aga/`): its registers at 0xDFF000 are connected, with interrupts and CIA timers; a floppy drive that reads a disk image; a USB mouse and keyboard |

## Steps

1. Start Emu68 over FEL. Done. Nothing is written to the NAND.
2. Measure it. Done.
3. A picture. Done.
4. The AGA chips, up to the Kickstart boot screen. Done: seen on a machine, 2026-12-24.
5. The keyboard, sound and the rest.

Each step has to work before the next is worth starting.

## Building

The GitHub build makes `emu68-h6-fel`: Emu68 for the H6, the boot loader with HDMI, the device tree and `sunxi-fel` from a
trapdoor-linux release, and `start.cmd`. Emu68 writes its messages to the TV (and the serial port). `h6/` holds the port.
Seen on a machine: Emu68 starts, prints on the TV and runs its 68000 emulation.
The kit then runs `bars.hunk`, colour bars and a moving square (`m68k/`), also seen on a machine.

`start.cmd chips` runs a test that draws through the chip registers: colour bars in bitplanes, stripes from the copper and a
square moved by the blitter. `start.cmd irq` runs one where the 68000 sleeps and three squares move, each from its own
interrupt (vertical blank, CIA-A, CIA-B). Neither has been tried on a machine.

`start.cmd rom c:\path\to\kick.rom` boots a ROM image of your own (256 or 512 KB, not encrypted). Kickstart 3.1 (40.068,
A1200) reaches its insert-disk screen, in QEMU and on a machine. The stand-in ROM here (`testrom.rom`, from
`m68k/rom/`) checks, in QEMU, the places a Kickstart looks at. `start.cmd rom kick.rom disk.adf` also puts an 880 KB disk image in DF0, write protected. `testdisk.adf` (from
`m68k/disk/`) is a boot disk of our own for testing it. Workbench 3.1 booted from a disk image this way on a machine, 2026-12-24.
`start.cmd rom` runs the processor at 1.8 GHz. SysInfo on a machine, 2026-12-24: 205,832 Dhrystones (58,775 at 888 MHz).
The chips now run on a second core: 333,727 Dhrystones and 49 pictures a second on a machine.
The Amiga has 2 MB of chip memory and, as a Zorro II board, 8 MB of fast memory (seen on a machine; SysInfo's
processor score is the same with it, 207,315).
With the files in a `baremetal` folder on a USB stick, only the boot loader has to be sent over FEL (`fel/uEnv-stick.txt`,
`fel/stick-boot.txt`): Workbench came up this way on a machine, 2026-12-24.
Kickstart ROMs are licensed
software and are not part of this repository.

## HDMI

`hdmi/` adds a fixed 1280x720 HDMI picture to U-Boot, so the boot loader's text shows on a TV. The GitHub build makes
`hdmi-fel`; run its `hdmi.cmd` with the machine in FEL mode. It worked on the first try on a machine (2026-12-23). The register
sequences and PHY tables come from Linux (GPL-2.0).

## The hardware

| | |
|---|---|
| Processor | Allwinner H6, four Cortex-A53, run at up to 1.8 GHz under Linux |
| Memory | 512 MiB DDR3 |
| Storage | 4 Gbit SLC NAND; no SD card slot |
| Lights | power PL4, floppy PL7, hard drive PL6; lit when high |
| Rear power button | PL3, low while pressed |
| Side button | part of the keyboard: USB HID usage `0x4A` (Home) |
| Keyboard | USB, on the on-board hub of the xHCI controller |
| Internal USB socket (floppy) | EHCI3, always powered |
| Serial port | three pads on the board; TX PH0, RX PH1, 115200 8N1, 3.3 V |
| Recovery | FEL mode, with a button inside the case |

Getting at the FEL button or the serial pads means opening the case.

## What will not be in this repository

Kickstart ROMs, AmigaOS, games, stock firmware and NAND dumps. You supply your own.

## Licence

Not chosen yet. Emu68 is MPL-2.0. The chip core in `aga/` is GPL-2.0-only (AGA-Storm by Astair86, with code from UAE and
WinUAE), and it is now linked into the build, so anything released has to be GPL-2.0 and come with its source.

This is an independent project, not connected with Retro Games, Commodore or the projects named above.
