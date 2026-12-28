# Getting started

## Downloading the kit

Download a release's zip (or a build's zip from the GitHub Actions tab, during development) and unzip it anywhere on
your PC. It contains:

| File | What it is |
|---|---|
| `start.cmd` | the loader: puts Emu68 on the machine over FEL |
| `sunxi-fel.exe` | the USB tool `start.cmd` uses to talk to the H6 chip's FEL mode |
| `Emu68.img` | Emu68 itself, with the H6-specific code that drives THE A1200's hardware |
| `u-boot-fel.bin` | the boot loader, built with HDMI support, that sets up the picture before handing off to Emu68 |
| `thea1200.dtb` | the device tree describing THE A1200's hardware to the boot loader |
| `uEnv-*.txt` | boot loader settings `start.cmd` selects depending on what you ask it to run |
| `VERSION.txt` | the version of this kit |
| `firmware` | Realtek firmware for the supported Wi-Fi adapters: copy this folder into `baremetal` on your USB stick |
| `LICENSE.txt`, `licenses` | the licences of the programs in this kit |
| `SOURCES.txt` | where the source of each of them is |

## Putting THE A1200 into FEL mode

FEL mode is built into the H6 chip. Exactly how to reach it depends on THE A1200's case and board design; consult the
project's how-to material for the exact button or jumper. Once in FEL mode, the machine shows up to the PC as a USB
device that `sunxi-fel.exe` can talk to — it does not boot normally, and nothing on the HDMI display yet.

Connect the HDMI cable, the keyboard, the mouse and the USB stick (see Storage for what the stick needs) **before**
entering FEL mode, since USB devices are only recognised once Emu68 itself starts.

## Running it

Open a command prompt in the folder you unzipped, with THE A1200 in FEL mode, and run:

    start.cmd

This sends the boot loader, Emu68 and the device tree to the machine over USB. The boot loader then reads your USB
stick and starts the Amiga with the Kickstart that the default configuration names, or `baremetal/roms/kick31.rom`.
Nothing is written to THE A1200's NAND flash; unplugging the machine's power returns it to its normal boot.

To take the Kickstart from the PC instead:

    start.cmd rom c:\path\to\kick.rom

See Reference for every `start.cmd` option, including booting a Kickstart together with a floppy disk image.

## The drive lights, as status

Watch THE A1200's floppy and hard drive activity lights while a `start.cmd` command is running:

- **Both lit** — the boot loader has set up the picture and is handing off to Emu68.
- **One goes off** — Emu68 has started.
- **Both off** — Emu68 found what it needed (a Kickstart ROM, if one was sent) and is proceeding.

If nothing happens on the HDMI display and `start.cmd` reports "It did not start. Is the machine in FEL mode?", the
machine was not correctly in FEL mode when the command ran, or the USB cable is not a data cable.

## Configurations

If your stick's `baremetal` folder has one or more named configurations (see Configuration), the on-screen setup menu
appears automatically once Emu68 starts and the stick is read, since the Kickstart and drives come from the chosen configuration instead. The rest of this guide, from Storage
onward, assumes you are working this way.
