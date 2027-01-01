# Storage

## The app folder

Everything is in the app folder, `trapdoor\apps\baremetal1200\` on the USB stick (FAT32 or exFAT):

    roms/            Kickstart ROM images
    harddrives/      hard drive images (.hdf, fixed .vhd), or folders used as drives
    floppies/        floppy disk images (.adf)
    configs/         named configurations (NAME.cfg) and default.txt
    shared/          files for the Amiga: can be Device 0 or 1
    cdroms/          CD images, .iso

Make the folders you need. A configuration's paths (`kickstart=`, `harddrive=`, `df0=`, and so on) are
relative to the app folder. A path that starts with `/` is from the top of the stick instead.

## Files shared with Linux and the stock system

These places at the top of the stick are offered in the settings' lists too:

    Amiga/roms/, Amiga/harddrives/, Amiga/floppies/, Amiga/shared/, Amiga/cdroms/     yours, for Linux and BareMetal1200 alike
    THEA1200/Kickstarts/                                               the stock system's: only read
    thea1200_system.vhd, thea1200_work.vhd (or .hdf)                   the stock system's drives

The four `Amiga` folders are made when the settings screen opens, if they are not there. The Storage and Floppies tabs and
the web page list what is in `Amiga/harddrives` and `Amiga/floppies` (shown with the whole path) and what is in the app
folder's `harddrives` and `floppies`. A new drive or disk goes beside the marked one, or into the `Amiga` folder when the
list is empty; from the web page always into the `Amiga` folder.

## Hard drive

The Amiga sees a Gayle IDE drive (two, if you set both `harddrive` and `harddrive1` in a configuration — Device 0 and
Device 1). The image is read and written in place on the stick, so keep a backup. It can be:

- a plain `.hdf` (a raw drive image with a rigid disk block), or
- a **fixed** `.vhd`.

**New...** on the Storage tab makes a drive in either of two ways:

- **Ready to use**: formatted and empty, named after the file. It is there the next time the Amiga starts. To start from
  it, install Workbench onto it.
- **Set up in HDToolBox**: for partitions of your own. Partition it in HDToolBox, restart, then format them.

An `.hdf` from WinUAE that is one formatted partition, with no partition table, works as it is. **To VHD...** makes a
`.vhd` of it, which can have checkpoints; the `.hdf` stays, so the stick needs room for both.

A growing (dynamic) VHD, as WinUAE or Amiga Forever create by default, has to be converted to a fixed VHD first,
since the drive emulation writes into the image file in place and cannot grow it:

    python stick/make-drive.py system.vhd E:/trapdoor/apps/baremetal1200/harddrives/drive.vhd

The stick has to be in at power-on, as do the keyboard and mouse. **Pull the stick out, or switch the machine off,
only after disk activity has stopped** — writes go straight to the image file's sectors on the stick, so removing it
mid-write can damage the image. (If the stick is pulled out while an Amiga is running, the machine stops itself and
opens the Settings menu immediately, rather than letting writes continue against a drive that is no longer there —
see Configuration.)

## Floppy disks

Floppy disk images (`.adf`, 880 KB) go in `floppies/`. A configuration's `df0`-`df3` keys name which image
is in which drive at startup, and `floppydrives` says how many drives the machine has (1 to 4; 2 by default). From
the running Amiga, keys 0 to 3 at THE A1200's own keyboard open the floppy-swap part of the on-screen menu for that
drive, to change or eject the disk.

Floppy images are read once when the stick is scanned, then written to directly as the Amiga writes to the disk —
each track is saved as soon as it's finished, in the order the Amiga wrote it, so a power cut mid-write leaves the
image in a state a real floppy drive could also have left it in, never a mix of old and new data for one track.

**Floppy speed** (`floppyspeed`, on the Drives tab of Settings) reads disks at 2, 4 or 8 times a real drive's speed. The
motor's start and the steps from track to track take as long as ever, so loading gets faster by less than that, and
writing is not changed. Some games with their own disk loaders or copy protection want a real drive's speed: if one does
not load, set it back to 1x. It takes effect at the next start.

## A folder as a drive

Device 0 or Device 1 on the Drives tab of Settings can be a folder instead of a file. In its list, open the folder and choose
**use this folder as the drive**. Offered are the folders in `harddrives` and `shared`, those of the same names in
`Amiga`, and, at the list's top, `/ (the whole stick)`.

The Amiga sees it as `DH0:` or `DH1:`, named after the folder, and boots from it if it has `S/Startup-Sequence`. It reads
and writes the real files on the stick, so keep copies of what matters. The protection flags and comments the stick cannot
hold are kept in `NAME.uaem` files beside the files, as FS-UAE writes them. A drive image that the Amiga is using cannot be
changed through a folder it lies in, and the folders that hold the network's passwords are not shown.

## Checkpoints

For a `.vhd` drive, with the Amiga off, the Storage tab can take a checkpoint, go back to it (Revert) or keep the
changes (Merge). Changes go into `NAME.avhd` beside the drive. While a drive has a checkpoint, do not let anything else
write its `.vhd`.

To let the Amiga read a folder but not change it, set the box beside the device to **read only** (`harddrivereadonly=on`, and
`harddrive1readonly=on` for Device 1). AmigaDOS then says the volume is write protected. It is for that device alone: what the
other one can reach, it can still change. It takes effect at the next start, and hard drive images are always written.

## CD images

A configuration's `cd=` key (**CD0** on the Drives tab of Settings) names a CD image, an `.iso` file in `cdroms/` or
`/Amiga/cdroms/`. The Amiga has it as the drive `CD0:`, under the disc's own name on Workbench. Nothing needs installing,
but it needs Kickstart 2.0 or later. Long names (Rock Ridge, Joliet) and Amiga protection bits are kept. It is read-only.

The disc can be changed or ejected while the Amiga runs: in the list below the floppy drives, in Settings, or from the
web page. Workbench notices within about a second. Programs that still have a file of the old disc open get an error for
it. The drive itself is there only if the configuration named a CD when the Amiga started; if it did not, choose one and
start again.

It is a drive for files, not a whole CD drive: no CD32 or CDTV games, no audio tracks, no starting from a CD, and no access
for programs that want a SCSI device. A `.bin`/`.cue` image has to be converted to `.iso` first.

## The Shared: volume

There is none any more: to give the Amiga a folder of the stick, choose it as Device 0 or Device 1 (above). `shared=`,
`sharedreadonly=` and `sharedboot=` in an older configuration file are passed over, and go when it is next saved.
