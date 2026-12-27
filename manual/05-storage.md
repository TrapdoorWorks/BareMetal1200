# Storage

## The stick layout

Everything lives under a `baremetal` folder at the root of the USB stick (FAT32 or exFAT):

    baremetal/
      roms/            Kickstart ROM images
      harddrives/       hard drive images (.hdf, fixed .vhd)
      floppies/         floppy disk images (.adf)
      configs/          named configurations (NAME.cfg) and default.txt
      shared/           the folder exposed to the Amiga as Shared:
      time.txt          the time zone (utc=±HH:MM)

A configuration's paths (`kickstart=`, `harddrive=`, `df0=`, `shared=`, and so on) are all relative to `baremetal/`,
so `kickstart=roms/kick31.rom` means `baremetal/roms/kick31.rom` on the stick.

## Hard drive

The Amiga sees a Gayle IDE drive (two, if you set both `harddrive` and `harddrive1` in a configuration — Device 0 and
Device 1). The image is read and written in place on the stick, so keep a backup. It can be:

- a plain `.hdf` (a raw drive image with a rigid disk block), or
- a **fixed** `.vhd`.

A growing (dynamic) VHD, as WinUAE or Amiga Forever create by default, has to be converted to a fixed VHD first,
since the drive emulation writes into the image file in place and cannot grow it:

    python stick/make-drive.py system.vhd E:/baremetal/harddrives/drive.vhd

The stick has to be in at power-on, as do the keyboard and mouse. **Pull the stick out, or switch the machine off,
only after disk activity has stopped** — writes go straight to the image file's sectors on the stick, so removing it
mid-write can damage the image. (If the stick is pulled out while an Amiga is running, the machine stops itself and
opens the Settings menu immediately, rather than letting writes continue against a drive that is no longer there —
see Configuration.)

## Floppy disks

Floppy disk images (`.adf`, 880 KB) go in `baremetal/floppies/`. A configuration's `df0`-`df3` keys name which image
is in which drive at startup, and `floppydrives` says how many drives the machine has (1 to 4; 2 by default). From
the running Amiga, keys 0 to 3 at THE A1200's own keyboard open the floppy-swap part of the on-screen menu for that
drive, to change or eject the disk.

Floppy images are read once when the stick is scanned, then written to directly as the Amiga writes to the disk —
each track is saved as soon as it's finished, in the order the Amiga wrote it, so a power cut mid-write leaves the
image in a state a real floppy drive could also have left it in, never a mix of old and new data for one track.

## The Shared: volume

A folder on the stick, named by a configuration's `shared=` key (by default `baremetal/shared`), is exposed to the
Amiga as the read-only AmigaDOS volume `Shared:`. It behaves as an ordinary Amiga volume — folders, file names,
protection bits — read from the real files on the stick. `sharedboot` sets its priority as a bootable device, the
same role `DEVS:` boot priorities play on a real Amiga; by default it cannot be booted from.
