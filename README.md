# BareMetal1200

An Amiga on THE A1200 with no operating system underneath.

**Status: early. Emu68 starts on a machine, over FEL, and prints on the TV; its first 68000 program (`m68k/`) has only run in QEMU. There is nothing to install.**

## The idea

[Emu68](https://github.com/michalsc/Emu68) translates 68k code into ARM code and runs on the bare processor. With the AGA
chips in software beside it, a machine can start straight into the Amiga, without booting Linux first. On the Raspberry Pi 3
this exists as [EMU68AGA Bare Metal](https://github.com/futureretrofusion/EMU68AGA-Bare-Metal). THE A1200's Allwinner H6 has
the same kind of processor cores (Cortex-A53).

## What has to be built

| Part | Where it stands |
|---|---|
| Starting our own code on the machine | done in [trapdoor-linux](https://github.com/TrapdoorWorks/trapdoor-linux): boot chain, FEL loading, backup and restore |
| Emu68 on the H6 | not started; Emu68 has no H6 target upstream |
| Picture over HDMI | not started; mainline U-Boot has no video for the H6, so it needs a display driver |
| Sound over HDMI | not started |
| The built-in keyboard | not started; it is a USB device behind the xHCI controller |
| Mice, gamepads, USB sticks | not started |
| AGA chips | to come from existing GPL work |

## Steps

1. Start Emu68 over FEL and have it report on the serial port. Nothing is written to the NAND.
2. Measure it.
3. A picture.
4. The keyboard.
5. The AGA chips, sound and the rest.

Each step has to work before the next is worth starting.

## Building

The GitHub build makes `emu68-h6-fel`: Emu68 for the H6, the boot loader with HDMI, the device tree and `sunxi-fel` from a
trapdoor-linux release, and `start.cmd`. Emu68 writes its messages to the TV (and the serial port). `h6/` holds the port.
Seen on a machine: Emu68 starts, prints on the TV and runs its 68000 emulation.
The kit then runs `bars.hunk`, colour bars and a moving square (`m68k/`), so far only seen in QEMU.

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

Not chosen yet. Emu68 is MPL-2.0, and the AGA work built on it is GPL-2.0, so anything released with the chips included has
to come with its source.

This is an independent project, not connected with Retro Games, Commodore or the projects named above.
