# sharetest

Tests `h6/share_h6.c`, which reads a FAT32 or exFAT volume (the shared USB stick: `baremetal/` folder, ROMs, disk and
drive images), built and run on a PC. Pure PC-native: no QEMU, no target hardware. Not mentioned as tried on a
machine in the root README.

## What it checks

`test.c` builds FAT32 and exFAT disk images itself, in memory — no `mkfs` needed — then reads them back through
`share_h6.c`'s own sector-read callback, including images deliberately damaged (by hand and at random) to check that
corrupt or hostile volumes are rejected or handled safely rather than read out of bounds. The address and
undefined-behaviour sanitisers are enabled.

Covered (from the image-building helpers and test structure): laying out both volume types with different
cluster sizes, contiguous and fragmented (gapped) cluster chains, and a fuzzing pass over damaged images and short
reads, with simulated read failures (`fail_after`) to check partial/failed reads are handled.

## Running it

    sharetest/run.sh [output folder [fuzz rounds]]

Builds `test.c` against `share_h6.c` and runs it. Needs a C compiler: `$CC`, `cc`, or `gcc`; in Git Bash on Windows
with no Unix compiler, falls back to Visual Studio's `cl` (via `vswhere`) with `/fsanitize=address`. Output goes to
`/tmp/sharetest` by default.
