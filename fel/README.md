# fel

For developing: starts a build from a PC. Releases no longer carry it; installing and starting are
[trapdoor](https://github.com/TrapdoorWorks/trapdoor)'s job. The description of the kit below is of releases up to 0.1.0.

The files that make up the released "FEL kit": everything needed to start Emu68 (or
just the boot loader) on THE A1200 over Allwinner's FEL USB recovery mode, from a PC,
without writing anything to the machine's NAND.

`.github/workflows/build.yml` assembles the kit from this directory plus build output:
`start.cmd`, `SOURCES.txt` and three `uEnv-*.txt` files are copied in verbatim; `Emu68.img` comes from `build.sh`;
`u-boot-fel.bin` from `hdmi/build.sh`; and `thea1200.dtb`/`sunxi-fel.exe` come from a
trapdoor-linux release. The licences go in beside them (`LICENSE.txt`, `licenses/`). `start.cmd` is the entry point a
user runs; it references the boot loader binary and the `uEnv-*.txt` settings files by name. A change to what goes into
the kit means a look at `SOURCES.txt`.

## start.cmd

    start.cmd              # starts from the USB stick (uEnv-stick.txt)
    start.cmd rom kick.rom          [disk.adf]
    start.cmd rom c:\path\to\kick.rom [disk.adf]

Writes `u-boot-fel.bin`, `Emu68.img`, the ROM if one is given, `thea1200.dtb`, and a
`uEnv-*.txt` settings file to fixed RAM addresses with `sunxi-fel.exe`, then lets the
machine run — nothing is written to the NAND, so unplug the power to get the machine
back afterwards. The machine must already be in FEL mode with HDMI connected.

For `rom`, the ROM must be 256 KB or 512 KB and unencrypted; if given a disk image too,
`start.cmd` checks it is exactly 901120 bytes (880 KB) and joins ROM and disk into one
temporary file (`%TEMP%\emu68-rom-adf.bin`) before sending it — doubling a 256 KB ROM
first so the result is 512 KB, since the ROM is mirrored up to that size.

Drive lights report progress: both on once the boot loader has set up the picture, one
off once Emu68 has started, both off once Emu68 has found (loaded) the Kickstart.

## hdmi.cmd

Sends only `u-boot-fel.bin`, with a `uEnv.txt` this script writes on the fly (not kept
in the repository, since it must have Unix line endings), that prints a short "Hello
from THE A1200" message to the TV and the serial port, with no Emu68 and no Amiga code
at all — a minimal check that the boot loader itself starts and HDMI comes up. Same
no-NAND-write, FEL-mode, HDMI-first requirements as `start.cmd`.

## uEnv-*.txt settings files

Each is a U-Boot environment file sent to `0x43100000`; the boot loader reads its
`bootcmd` from there. All of them send output to both the serial port and the screen
(`vidconsole`). `start.cmd` picks one of
these depending on what is being started:

| File | Used for | What `bootcmd` does |
|---|---|---|
| `uEnv-emu68-rom.txt` | `start.cmd rom <file>` (ROM only) | First moves the AXI clock off the CPU PLL, reprograms the PLL for 1.8 GHz, waits and switches AXI back, then `booti` with a 512 KB (`0x80000`) image — the maximum ROM size this kit accepts. |
| `uEnv-emu68-rom-adf.txt` | `start.cmd rom <file> <disk.adf>` | Same clock-switch dance, `booti` with a `0x15c000`-byte (1,425,408 byte) image — exactly a 512 KB ROM followed by an 880 KB ADF, the size `start.cmd` produces when it joins the two files. |
| `uEnv-stick.txt` | `start.cmd` | Powers the USB sockets, looks on each stick for the Kickstart (the default configuration's, else `baremetal/roms/kick31.rom`), switches to 1.8 GHz and boots the `Emu68.img` sent over FEL. |
