# writetest

Tests `h6/write_h6.c`, which writes files, folders and renames to a FAT32 or exFAT volume (the shared USB stick),
alongside `h6/share_h6.c` for reading back what was written. This is distinct from `configwritetest`, which tests
`h6/config_write_h6.c` (editing the configuration file) — this one is about general file/folder writes: create,
delete, rename and copy. Pure PC-native (gcc, on Linux or WSL): no QEMU, no target hardware. Not mentioned as tried
on a machine in the root README.

## What it checks

`test.c` makes real FAT32 and exFAT volumes with `mkfs.fat`/`mkfs.exfat` and partitions them with `sfdisk`, then
exercises `write_h6.c` against them. After each change it:

- reads the whole tree with a checker of its own (every cluster used exactly once and accounted for, nothing else
  disturbed)
- reads the new/changed file back through `share_h6.c`
- runs `fsck.fat`/`fsck.exfat` against the result (via `mtools`)

Covered, per the test's own structure and comments:

- basic creation and writing for both FAT32 and exFAT, several cluster sizes and volume layouts/shapes
- deleting a file, with the power cut after every sector written: the file ends up there and whole, or gone, with
  nothing else changed; deleting a file of a kind the driver doesn't recognize (`delete_foreign`)
- creating a new file where the power cut lands mid-write, leaving either the old file, the new file, or (for a
  brand-new file) nothing, with nothing else changed
- streams (a file of a size not known in advance that replaces another when complete, as FTP uploads do): sizes and
  piece sizes, cancel, a full volume, refusals, and power cuts at most sectors
- renaming, including the power cut mid-rename, covering the case that cannot be done as a single write
  ("`two_steps`")
- a large (8 GB) volume, exercised similarly
- a fuzzing pass (`fuzz()`) over FAT32 and exFAT, several layouts
- with an AArch64 cross-compiler available, also compiles `write_h6.c` as Emu68 builds it (big-endian, freestanding,
  general-registers-only) and checks with `nm` that it calls nothing outside itself besides `memcpy`/`memset`
  (Emu68's own)

## Running it

    writetest/run.sh [output folder [fuzz rounds]]

Needs gcc, `mkfs.fat`, `fsck.fat`, `mtools` and `sfdisk`; `mkfs.exfat` and `fsck.exfat` for the exFAT half (Linux or
WSL). An `aarch64-linux-gnu-gcc` if present is used only for the cross-build/symbol check, not to run anything.
Only image files inside the output folder are written. Output goes to `/tmp/writetest` by default.
