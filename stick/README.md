# stick

From before [trapdoor](https://github.com/TrapdoorWorks/trapdoor), which now installs on the machine and starts
BareMetal1200. Releases carry nothing from here.

Tools around the USB stick that holds bare metal's boot files and hard drive image,
and the NAND boot loader build that reads them. This repository's first release uses
only the PC-side FEL loader (`../fel/start.cmd`); the NAND boot loader `build.sh`
produces here is not part of that release yet — it is forward-looking infrastructure
for a later, on-machine install path.

## build.sh — the NAND boot loader

    stick/build.sh [output folder]      # default: ../out/stick

Writes nothing to any machine. Needs whatever trapdoor-linux's own `boot/build.sh`
needs. Builds trapdoor-linux's boot chain (pinned commit `TRAPDOOR_COMMIT`, repo
overridable with `TRAPDOOR_REPO`) with its stock behaviour kept — wait for the power
button, then boot Linux from the NAND — but extended so that, on two taps of the
button, it instead looks at an inserted USB stick for `baremetal/bin/Emu68.img` and
starts that, with the Kickstart its default configuration names
(`baremetal/configs/`) or `baremetal/roms/kick31.rom` otherwise.

It does this by patching trapdoor-linux's generated `BOOTCMD` with a Python script
(embedded in `build.sh`) that inserts, ahead of the existing NAND-boot command:

- turning on the USB sockets' 5 V line before the button wait, so a stick plugged in
  while the machine waits is already powered by the time the button is pressed;
- after the button, on two taps, searching USB devices 0–3 for `baremetal/bin/Emu68.img`;
- reading `baremetal/configs/default.txt` for which named configuration to use, then
  that configuration's `.cfg` file for which Kickstart file to load, falling back to
  `baremetal/roms/kick31.rom` if none is named or found — importing only the one
  variable asked for from each file, so no other key in a configuration can shadow a
  variable this script relies on;
- the same AXI/PLL clock-switch dance as `fel/uEnv-emu68-rom.txt` before handing off
  to Emu68 with `booti`;
- loading Linux from the NAND again afterwards, since the stick load has overwritten it.

It also turns on exFAT, the HDMI video driver, and the `cache` command in the U-Boot
config, and patches three more things into the checked-out tree before building:

- `thea_stick.h`/`thea_splash.h` (copied in as new `cmd/` files) — watches the USB
  sockets for something being plugged in or removed while the button wait runs, so a
  stick inserted mid-wait is seen once the button is pressed, and drives a fading
  splash picture (packed data in `thea_splash.h`, dive logic described there) while
  that happens. Hooked into trapdoor-linux's existing `thea_leds.h` button-wait loop
  by the embedded Python edits in `build.sh` (adds the stick watch/tap-count calls at
  specific points in that file).
- `thea_h6_video.c` (edited by another embedded Python block) — keeps the screen dark
  until a `thea_screen` environment variable is set, so the HDMI picture only comes up
  once code here asks for it, and removes a hard-drive-LED line so that LED stays under
  this script's own control instead of the driver's.

Results, written to the output folder:

| File | What it is |
|---|---|
| `uboot-nand.raw` | The boot loader as a NAND page image, for writing to NAND blocks 480 and 496. |
| `u-boot-fel-test.bin` | The same boot loader, built for FEL instead, so the stick-boot behaviour can be tried over FEL before committing it to the NAND. |
| `bootcommand.txt` (intermediate) | The exact `BOOTCMD` string this script computed, cross-checked against what the actual build produced before either output file is copied out. |

## make-drive.py

    python stick/make-drive.py system.vhd E:/baremetal/drive.vhd

Converts a dynamic (sparse) VHD into a fixed VHD of the same size, written out whole.
Bare metal's Gayle IDE emulation writes into the hard drive image file in place and
cannot grow it, so it needs a fixed-size file; Amiga Forever and WinUAE, which this is
meant to interoperate with, read fixed VHDs as before. Reads the dynamic VHD's block
allocation table and footer directly (checks the `"conectix"`/`"cxsparse"` signatures
and version first) and writes each block of the virtual disk — zeroed where the dynamic
file never allocated it — followed by a footer rewritten to mark the copy as a fixed disk.

This script is the one piece of `stick/` already used by this release: the hard drive
image on the USB stick (see the root README's Hard drive section) must be a fixed VHD
or a plain HDF, and this converts a growing VHD into that form.

## splash.py / thea_splash.h / thea_stick.h / splash.raw.xz

    python stick/splash.py splash.raw.xz out/thea_splash_data.h

Builds the splash-screen data table `build.sh` copies into trapdoor-linux's tree.
Downscales the source 1920x1080 picture (`splash.raw.xz`, stored pre-compressed with
LZMA) to the boot loader's 1280x720 by averaging with 2:1 weighted taps, gzip-compresses
the result, and also emits a 65-step table of how much of the picture should still be
visible as the "dive" animation proceeds (a geometric fade from fully visible down to
1.5%). The generated header is consumed by `thea_splash.h` (the dive/draw logic, plain
C so it can also be tried on a PC) and `thea_stick.h` (the USB-socket watch and button
logic that decides when to show it), both of which `build.sh` copies into trapdoor-linux's
`boot/u-boot/new/cmd/` directory as part of the NAND boot loader build.

## keycheck/

A separate, tiny bare-metal ARM program — not part of the boot loader build above, and
not assembled by `build.sh` — meant to be run by the boot loader from the stick itself
(as `baremetal/keycheck.bin`, started with U-Boot's `go` command, data cache off and USB
otherwise stopped) to check whether either Amiga key on a USB keyboard is held down at
power-on. Polls the H6's xHCI controller directly (reusing `h6/usb_h6.c`/`pad_h6.c`)
for up to a quarter of a second and returns 0 (success, to the boot loader) if an Amiga
key was seen, 1 otherwise, leaving the controller stopped afterwards so it writes nothing
more into memory. Exists to support a future "hold an Amiga key at power-on to choose
Linux or bare metal" boot option; not currently wired into `build.sh`'s boot loader.

    stick/keycheck/build.sh [output folder]      # default: ../../out/keycheck

Cross-compiles `main.c`, `start.S`, and the shared `h6/usb_h6.c`/`h6/pad_h6.c` into a
freestanding, statically linked `keycheck.elf` (AArch64, general registers only, no PIC,
no standard library) and extracts it to a raw `keycheck.bin` with `objcopy`. `main.c`
also has a `QEMU` build path, for trying the USB key-detection logic against QEMU's
`virt` machine's emulated xHCI controller before running it on real hardware.
