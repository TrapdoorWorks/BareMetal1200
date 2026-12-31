# BareMetal1200

An Amiga on THE A1200 with no operating system underneath.

**Status: early. On a real THE A1200 it boots Kickstart 3.1 and Workbench from a hard drive image on a USB stick, and changes are kept. Keyboard and mouse work, sound comes out over HDMI and the Amiga's screens fill the TV's height at 4:3. Floppy images on the stick go into DF0 or DF1 from a list on the screen. A drive set up for WinUAE's `uaegfx` graphics card gets a 1280x720 Workbench on the card. It is an app for [trapdoor](https://github.com/TrapdoorWorks/trapdoor), which installs on the machine and starts it from a USB stick. You supply your own Kickstart and drive.**

## The idea

[Emu68](https://github.com/michalsc/Emu68) translates 68k code into ARM code and runs on the bare processor. With the AGA
chips in software beside it, a machine can start straight into the Amiga, without booting Linux first. On the Raspberry Pi 3
this exists as [EMU68AGA Bare Metal](https://github.com/futureretrofusion/EMU68AGA-Bare-Metal). THE A1200's Allwinner H6 has
the same kind of processor cores (Cortex-A53).

## What has to be built

| Part | Where it stands |
|---|---|
| Starting it on the machine | [trapdoor](https://github.com/TrapdoorWorks/trapdoor)'s job: its boot menu starts the app folder on the USB stick |
| Emu68 on the H6 | runs the 68000 on one core and the chips on a second (`h6/`); seen on a machine |
| Picture over HDMI | a fixed 720p picture, set up by the boot loader (`hdmi/`); the Amiga's display window fills its height at 4:3, with black bars at the sides |
| Sound over HDMI | works on the machine (`h6/audio_h6.c`): Paula at 48 kHz |
| Mouse and keyboard | our own USB driver (`h6/usb_h6.c`, tested in QEMU by `usbtest/run.sh`); mouse and keyboard work on a machine, 2026-12-24 |
| USB sticks | one stick, for the boot files and the hard drive |
| The other two USB sockets | the leftmost and the internal one by the floppy drive (`h6/ehci_h6.c`, and `h6/ohci_h6.c` for slower devices such as a mouse). On a machine, 2026-12-27: a mouse in the leftmost, the boot drive and a wired adapter in the internal one. A Wi-Fi adapter works in the internal one but slowly, and the leftmost dropped it once after start |
| Network | a wired USB adapter, or a Wi-Fi adapter with a Realtek RTL8188EU or RTL8188CUS; see [NETWORK.md](NETWORK.md) |
| Hard drive | a Gayle IDE drive, from an image file (below) |
| Gamepads and joysticks | USB HID and XInput pads as joysticks or CD32 pads, in the ports a configuration names; tested on a PC (`padtest/run.sh`), not yet on a machine |
| AGA chips | from [EMU68AGA Bare Metal](https://github.com/futureretrofusion/EMU68AGA-Bare-Metal) (`aga/`): its registers at 0xDFF000 are connected, with interrupts and CIA timers; floppy drives DF0 and DF1 that read disk images; a USB mouse and keyboard |

## Steps

1. Start Emu68 on the machine. Done.
2. Measure it. Done.
3. A picture. Done.
4. The AGA chips, up to the Kickstart boot screen. Done: seen on a machine, 2026-12-24.
5. The keyboard, sound and the rest. Keyboard, mouse, sound and the hard drive work on a machine.

Each step has to work before the next is worth starting.

## Using it

A [release](../../releases) is an app folder for trapdoor. Unzip it onto the top of the trapdoor USB stick, put your
Kickstart in `trapdoor/apps/baremetal1200/roms`, and pick **Bare Metal A1200** from trapdoor's menu. The user guide is
in `manual/` and comes with each release as a PDF.

trapdoor names the app's folder to the program (`/chosen/trapdoor,app-folder` in the device tree), and everything this
document calls `baremetal/` is then that folder. A configuration's path that starts with `/` is from the top of the
stick: the settings' lists also offer what is in `/Amiga/{roms,harddrives,floppies,shared,cdroms}`, `/THEA1200/Kickstarts` and
the stock system's `/thea1200_system` and `/thea1200_work` drives.

## Building

`build.sh` builds `Emu68.img`. `.github/workflows/build.yml` packs it as the app folder (`app/`, the program and the
licences) on every push that changes it, kept with the run for 14 days. `release.yml` is run by hand from the Actions tab:
it builds, tags and publishes the folder with the PDF user guide (`scripts/mkmanual.py`, pandoc and WeasyPrint).

`fel/`, `hdmi/` and `stick/` are from before trapdoor, for starting it from a PC; releases do not carry them. The test
programs in `m68k/` are built but not shipped.

## Measured

Kickstart 3.1 (40.068, A1200) and Workbench 3.1 boot on a machine, from a disk image and from a hard drive image on the
stick. SysInfo, 2026-12-24, with the chips on a second core: 333,727 Dhrystones and 49 pictures a second. The Amiga has
2 MB of chip memory and, as a Zorro II board, 8 MB of fast memory.

## Hard drive

The Amiga sees a Gayle IDE drive. Put its image on a FAT32 or exFAT USB stick as `baremetal/drive.hdf` (with a rigid disk
block) or `baremetal/drive.vhd` (a fixed VHD of such a drive). It is read and written in place, so keep a backup copy. A
growing (dynamic) VHD has to be converted first:

    python stick/make-drive.py system.vhd E:/baremetal/drive.vhd

A hard file that is one formatted partition with no partition table, as WinUAE makes them, works too, if it is an `.hdf`
with the Amiga's own file system (OFS or FFS, blocks of 512 bytes): the Amiga is shown a partition table that is not in
the file, with the partition as HF0 (HF1 on Device 1). HDToolBox cannot
change that table. "To VHD" makes a VHD beside such a file, with a table of its own; the `.hdf` stays.

The menu's New makes a drive with a partition table always, so that WinUAE too takes it for a whole drive: "Ready to use" with
one formatted partition (DH0, FFS, named after the file, boot priority -1), or "Set up in HDToolBox" with none.

The stick has to be in at power-on, as do the keyboard and mouse. Pull it out or switch off only after disk activity has
ended. Seen on a machine: Workbench boots from the stick, and a new drawer was still there after a power cycle.

A drive image of up to 64 MB can instead be appended to a 512 KB ROM file (after the disk image, if there is one). It is
held in memory, and changes to it are lost.

## Floppy disks and restarting

Put `.adf` files in `baremetal/floppies` on the stick. The side button (or F12) opens a dialog over the dimmed picture,
made to look like no Amiga window. Use the mouse, or the keys: up and down choose a disk, left and right the drive (DF0
or DF1), Return puts it in, Shift+Return also restarts the Amiga (to boot a game), Esc closes. Putting a disk in leaves
the dialog open. `baremetal/df0.adf` and `baremetal/df1.adf` are in their drives from power-on. The lettering is DejaVu Sans (its licence is in `h6/gui_font.h`).

What the Amiga writes to a disk goes into its `.adf` file on the stick, a track at a time, as the drive writes it. Only
the file's own sectors are written: its size, date and place, and the rest of the stick, are left as they are. To
write protect a disk, give its file the read-only attribute on a PC. Also protected: a file already in another drive,
and a disk appended to a ROM file. If the power goes while the Amiga is writing, the disk is left as a real floppy would
be. Without a read-only attribute, any game can write to its disk, so keep copies of the ones that matter. Custom disk
formats cannot be held in an `.adf` and are not saved. Should the stick not take a write, the disk stays in its drive
and is tried again; Eject twice to give up the changes.

Ctrl and both Amiga keys restart the Amiga. Memory, the hard drive and the disks stay.

## Graphics card

A `uaegfx.card` of our own (`h6/uaegfx/`, on a Zorro II board, `h6/rtg_h6.c`), for drives set up under WinUAE with RTG:
the drive needs no change. Screen modes up to 1280x720, a hardware pointer, and the copies the Amiga's software asks
for, done by the ARM core. Seen on a machine with a 256 colour Workbench. 16 and 32 bit screens are untested, and the
card draws no lines.

After changing `h6/uaegfx/uaegfx.s`, run `h6/uaegfx/build.sh` (it needs `vasmm68k_mot`): the assembled code is in the
repository as `h6/uaegfx_rom.h`.

## HDMI

`hdmi/` adds a fixed 1280x720 HDMI picture to U-Boot, so the boot loader's text shows on a TV. It worked on the first
try on a machine (2026-12-23). The register sequences and PHY tables come from Linux (GPL-2.0).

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
| Leftmost USB socket | EHCI0, shared with the OTG controller that FEL uses |
| Serial port | three pads on the board; TX PH0, RX PH1, 115200 8N1, 3.3 V |
| Recovery | FEL mode, with a button inside the case |

Getting at the FEL button or the serial pads means opening the case.

## What will not be in this repository

Kickstart ROMs, AmigaOS, games, stock firmware and NAND dumps. You supply your own.

## Licence

GNU General Public License, version 2 (`LICENSE`), so anything released has to come with its source. The chip core in
`aga/` is GPL-2.0-only (AGA-Storm by Astair86, with code from UAE and WinUAE) and is linked into the build. Emu68 is
MPL-2.0, which allows that. The TCP/IP stack in `h6/lwip/` is lwIP, under a BSD licence (`h6/lwip/COPYING`). A file's own
notice says which terms apply to it.

This is an independent project, not connected with Retro Games, Commodore or the projects named above.
