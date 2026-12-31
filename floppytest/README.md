# floppytest

Tests `aga/machine/core/src/disk.c` on a PC, with `h6/aga-disk.patch` applied to a working copy of `aga/machine/core`
first (`run.sh` makes the copy and applies the patch itself). Checks what happens as the simulated floppy head
crosses the end of a standard double-density `.adf` image (901120 bytes, 80 cylinders): tracks 159, 160, 161, 164 and
165 are tried, straddling the boundary. A read of a track past the end of the image comes back with no sync words
(blank), and a DMA write that runs past the end of the image never touches memory beyond it — bytes placed after the
image stay untouched — while a write inside the image lands correctly and sets the drive's dirty flag.
Then `floppyspeed`: at 2, 4 and 8 a DMA read brings the same words in as many times fewer lines, and writes and the idle
disk keep a real drive's speed.

`screen.c` then tests the Network and Machine pages of `h6/floppy_h6.c`, the rest of the machine stood in for: the
adapter marks, the name on the network, the Wi-Fi fields, the list of networks, the Details popup and its report, and an
address set by hand, typed and clicked, saved on a stick that is a few files in memory, and read back. Given a folder,
`run.sh` also writes pictures of the screen there (`.ppm`).

Needs gcc, `patch` and `sed`; no other dependencies.

    floppytest/run.sh
