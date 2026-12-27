# What you need

- **THE A1200.** The physical machine this project targets, built around an Allwinner H6 chip.
- **A Windows PC**, connected to THE A1200 by USB. The downloaded kit includes `sunxi-fel.exe`, the tool that talks to
  the H6 chip's FEL mode over that cable; no driver install beyond what Windows offers automatically should be needed
  in most cases.
- **An HDMI display**, connected to THE A1200 before it is put into FEL mode. The picture is fixed at 720p; the Amiga's
  own display fills the screen's height at a 4:3 aspect ratio, with black bars at the sides.
- **A USB keyboard and mouse**, plugged into THE A1200 (not the PC).
- **A USB stick**, FAT32 or exFAT, holding a `baremetal` folder with your Kickstart ROM and whatever drive and disk
  images you want to use. The stick must be plugged in, along with the keyboard and mouse, before power is applied.
- **A Kickstart ROM image of your own** (3.1, 40.068, A1200, is the version this has been tested against), 256 or
  512 KB, not encrypted. Kickstart ROMs are licensed software; this project does not provide one. A 256 KB image is
  duplicated to fill 512 KB automatically when it is combined with a floppy disk image (see Reference).
- Optionally, a hard drive image (`.hdf` or `.vhd`) and floppy disk images (`.adf`) on the same stick, if you want a
  full Workbench installation rather than just a boot disk. See Storage.

## What is NOT required for this release

No SD card re-flash, no opening the case, and nothing written to THE A1200's internal NAND flash. FEL mode is a
recovery mode built into the H6 chip itself; it is independent of whatever is already installed, and unplugging the
machine's power always returns it to its normal boot (Trapdoor Linux, running Amiberry, if that is what is on the NAND).
