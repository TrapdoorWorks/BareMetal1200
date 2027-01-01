# idetest

Tests for `h6/ide_h6.c` (the Gayle IDE register and DMA emulation) and `h6/stick_h6.c` (the stick-held hard drive
image lookup and read/write passthrough), all PC-only.

## test.c / run.sh

Drives one Gayle drive's registers and data port the way the Amiga would, comparing the whole image sector by sector
against a plain copy of the same drive, then writing patterned data at several offsets and reading it back. Also
checks that a second, unattached drive does not answer, and that a read past the end of the drive sets the error bit.
Needs two image files of your own: a drive image and a matching plain raw copy of the same drive.

    idetest/run.sh drive.vhd the-same-drive.raw

## two.c

Two Gayle drives (unit 0 and unit 1) attached at once, held entirely in memory — no image files needed. Checks
IDENTIFY, independent reads and writes, that one drive's error does not show up on the other, that a pending
interrupt belongs to the drive that raised it, that "set multiple" and the head/sector translation are each drive's
own, that a command leaves the address of its last sector in the registers (where Kickstart goes on from when it splits
a large transfer), that a soft reset and diagnostic reach both drives and leave device 0 selected, and that each drive works alone
with the other left silent. Has no shell script of its own; build and run it directly, for example:

    gcc -O2 -Wall -Wextra -I../h6 two.c ../h6/ide_h6.c -o two && ./two

## stick.c / stick.sh

Tests `h6/stick_h6.c` against an image of a whole USB stick carrying `baremetal/drive.vhd`, built in exFAT (once with
the file in one piece, once fragmented) and in FAT32. Reads the drive through the stick code and compares it with a
known-good copy, writes patterned data at several offsets, then checks the resulting stick image passes the file
system's own checker (`fsck.exfat` / `fsck.vfat`) and that an unrelated file on the stick is untouched. Needs
exfatprogs, exfat-fuse, dosfstools, mtools and python3; `stick/make-drive.py` can produce the fixed `drive.vhd` it
needs as input.

    idetest/stick.sh drive.vhd [work folder]

## bare.c / bare.sh

`h6/stick_h6.c` and `h6/config_h6.c` with hard files that are one formatted partition with no partition table, as WinUAE
makes them: the partition and a file in it are read back by amitools from what the Amiga would be shown, writes reach the
file and only there, and files laid out otherwise are refused. Needs dosfstools, mtools, python3 and amitools.

    idetest/bare.sh [work folder]

## twostick.c / twostick.sh

Tests `h6/stick_h6.c` together with `h6/share_h6.c`: two drive files open at once, one per IDE unit, sharing one
sector cache, plus a set of drive files that must be rejected (blank, too small, no RDSK block, a VHD whose footer
does not match the drive). Writes to both units and checks each keeps its own data, including after closing and
reopening with the files swapped between units. Runs on FAT32 (with one file deliberately fragmented across many
pieces) and exFAT, and checks the result with `fsck.vfat` / `fsck.exfat`. Needs the same tools as stick.sh; builds
its own fixture files, no arguments needed.

    idetest/twostick.sh
