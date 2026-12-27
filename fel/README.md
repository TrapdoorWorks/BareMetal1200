# fel

The files that make up the released "FEL kit": everything needed to start Emu68 (or
just the boot loader) on THE A1200 over Allwinner's FEL USB recovery mode, from a PC,
without writing anything to the machine's NAND.

`.github/workflows/build.yml` assembles the kit from this directory plus build output:
`fel/start.cmd` and `fel/uEnv-emu68*.txt` are copied in verbatim; `Emu68.img`, the
`.hunk` test programs, `testrom.rom`, `testdisk.adf` come from `build.sh`/`m68k/build.sh`;
`u-boot-fel.bin` from `hdmi/build.sh`; and `thea1200.dtb`/`sunxi-fel.exe` come from a
trapdoor-linux release. `start.cmd` is the entry point a user runs; it references the
boot loader binary and the `uEnv-emu68*.txt` settings files by name.

## start.cmd

    start.cmd              # runs bars.hunk (the default test picture)
    start.cmd speed         # runs speed.hunk, at 1.8 GHz
    start.cmd rom kick.rom          [disk.adf]
    start.cmd rom c:\path\to\kick.rom [disk.adf]

Writes `u-boot-fel.bin`, `Emu68.img`, the chosen program image, `thea1200.dtb`, and a
`uEnv-*.txt` settings file to fixed RAM addresses with `sunxi-fel.exe`, then lets the
machine run — nothing is written to the NAND, so unplug the power to get the machine
back afterwards. The machine must already be in FEL mode with HDMI connected.

For `rom`, the ROM must be 256 KB or 512 KB and unencrypted; if given a disk image too,
`start.cmd` checks it is exactly 901120 bytes (880 KB) and joins ROM and disk into one
temporary file (`%TEMP%\emu68-rom-adf.bin`) before sending it — doubling a 256 KB ROM
first so the result is 512 KB, since the ROM is mirrored up to that size.

Drive lights report progress: both on once the boot loader has set up the picture, one
off once Emu68 has started, both off once Emu68 has found (loaded) the test picture.

## hdmi.cmd

Sends only `u-boot-fel.bin`, with a `uEnv.txt` this script writes on the fly (not kept
in the repository, since it must have Unix line endings), that prints a short "Hello
from THE A1200" message to the TV and the serial port, with no Emu68 and no Amiga code
at all — a minimal check that the boot loader itself starts and HDMI comes up. Same
no-NAND-write, FEL-mode, HDMI-first requirements as `start.cmd`.

## uEnv-*.txt settings files

Each is a U-Boot environment file sent to `0x43100000`; the boot loader reads its
`bootcmd` from there. All of them send output to both the serial port and the screen
(`vidconsole`). `start.cmd` and `fel/uEnv-stick.txt`'s own boot script pick one of
these depending on what is being started:

| File | Used for | What `bootcmd` does |
|---|---|---|
| `uEnv-emu68.txt` | the default/test-program path (`bars`/`speed`/any `.hunk`) | Straight `booti` of Emu68 at `0x44000000` with a 4096-byte (`0x1000`) program image at `0x48000000` — the padded hunk size `m68k/build.sh` produces. No clock change: the boot loader's own 888 MHz. |
| `uEnv-emu68-1800.txt` | `start.cmd speed` | Same `booti` (still 4096 bytes), but first moves the AXI clock off the CPU PLL, reprograms the PLL for 1.8 GHz, waits, and switches AXI back — the same clock dance trapdoor Linux does, needed so `speed.s` reports a real figure. No temperature protection: the machine must be unplugged after reading the result. |
| `uEnv-emu68-rom.txt` | `start.cmd rom <file>` (ROM only) | Same clock-switch dance, then `booti` with a 512 KB (`0x80000`) image — the maximum ROM size this kit accepts. |
| `uEnv-emu68-rom-adf.txt` | `start.cmd rom <file> <disk.adf>` | Same clock-switch dance, `booti` with a `0x15c000`-byte (1,425,408 byte) image — exactly a 512 KB ROM followed by an 880 KB ADF, the size `start.cmd` produces when it joins the two files. |
| `uEnv-stick.txt` | testing the stick-boot sequence over FEL, instead of flashing it to NAND | Powers the USB sockets, starts USB, sets `thea_taps=2` and `thea_dev=0` to skip the real button-tap/drive-search logic, loads `baremetal/boot.txt` from the first USB device, imports the `thea_stick` variable from it, and runs it — i.e. it hands off to whatever is in `stick-boot.txt` (see below), tried from a PC over FEL rather than by flashing `../stick/build.sh`'s NAND image. |

## stick-boot.txt

The `thea_stick` U-Boot variable/command itself, meant to be dropped into
`baremetal/boot.txt` on a USB stick (or loaded by `uEnv-stick.txt` for an over-FEL test).
On a second button tap (`thea_taps = 2`) it loads `baremetal/Emu68.img`,
`baremetal/thea1200.dtb`, and `baremetal/rom.bin` from the stick, runs the same
AXI/PLL clock-switch sequence as the `-1800`/`-rom*` settings above, and boots Emu68
with whatever size `rom.bin` turned out to be (falling back to size 0 — no program —
if it's missing). This is the released NAND boot loader's actual stick-boot logic
(see `../stick/build.sh`, which assembles the equivalent command into trapdoor-linux's
`BOOTCMD` for the NAND build); `uEnv-stick.txt`/`stick-boot.txt` here let the same
sequence be exercised over FEL, without touching the NAND, before trusting it to a
flash write. This repository's first release uses only the PC-side loader (`start.cmd`
above); the NAND/stick-boot path this file and `../stick/` describe is not part of it yet.
