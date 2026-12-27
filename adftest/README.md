# adftest

Tests `h6/adf_h6.c` on a PC: the disk files the Amiga's floppy drives read and write, and the chip core's disk
writes through it. Builds and runs on the PC only; nothing here runs on the H6.

A FAT32 or exFAT stick is built in memory (no `mkfs` needed): a `baremetal/floppies` folder with split, whole,
locked and deep files and one HD-size file, behind a plain, MBR or GPT partition table. Every save is checked
against the whole stick image byte for byte, so a write landing anywhere but the file's own sectors is caught.

Covers:
- opening a floppy file and saving it back, with FAT32 and exFAT, with and without a partition table, with
  different cluster sizes, and checking nothing but the file's sectors changed
- refusing to open: a short read, a bad `valid` or starting cluster, a cluster chain that is too short, that
  circles, or that runs into a free cluster; opening the same file twice in different drives
- a changed stick: another volume's boot sector, or a changed sector where the file's data should be, is
  caught and the save refused, with nothing written
- the stick failing partway through a save (`write_limit`), then succeeding on a retry
- the chip core (`aga/`) driving real disk writes: motor on, step, a track written through the blitter-less
  copper/DMA path, saved, then read back from the stick; write protection on a locked file; swapping and
  ejecting disks before or during a save; the stick failing mid-write and the disk being tried again, with two
  ejects needed to throw the pending write away
- a power cut partway through a save, at every possible sector count: everything outside the file is untouched,
  each of the file's own sectors is either the old or the new data (never a mix), and the file reopens cleanly
  afterwards

Run with `adftest/run.sh [output folder]`. It patches a copy of the chip core from `aga/machine/core` with
`h6/aga-disk.patch` and `h6/aga-disk-save.patch`, then compiles that core together with `test.c`, `h6/adf_h6.c`
and `h6/share_h6.c` with gcc's address and undefined-behaviour sanitisers. Needs gcc and git.
