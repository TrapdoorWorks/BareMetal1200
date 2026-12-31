# dirtest

Tests `h6/dosdir_h6.c` (with `h6/share_h6.c` and `h6/store_h6.c`) on a PC: the AmigaDOS handler packet protocol for
the shared-folder Zorro board, served off a FAT32 or exFAT image. The Amiga side is faked — its memory is a block in
the test, and `send()` plays the part of the assembler handler in `h6/dosdir/dosdir.s`, going through
`h6_dosdir_write` register pokes the same way the real one would. The FAT32/exFAT images come from `sharetest/test.c`
(pulled in whole, under `sharetest_main`, for its image builder).

`scripted()` runs a fixed sequence of packets: lookups, locks and their parents, listing a directory, reading a file
in pieces, protection bits, renaming and moving, folder growth, deleting while a listing is open, and what happens
when the stick runs out of room or locks run out. `read_only()` sets `sharedreadonly` on a stick
that can be written: every change is refused and not a byte of the image differs. `random_packets()` then fires packet types and arguments chosen at
random (including corrupted names and addresses) at a repeat count given on the command line, on both a read-only
stick and, once, a writable one. The harness is built twice, with different `CHUNK` sizes, so that reads landing on
several pieces are common.

Needs a C compiler with the address and undefined-behaviour sanitisers (`$CC`, `cc` or `gcc`); on Windows, run it in
WSL.

    dirtest/run.sh [output folder [random packet count]]
