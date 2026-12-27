# m68k

The 68000-side test programs, assembled by `build.sh` with `binutils-m68k-linux-gnu`
(`m68k-linux-gnu-as`/`-objcopy`/`-objdump`). None use an absolute address, so the
output carries no relocations (`build.sh` checks this and fails if one appears); this
is required because the hunk files below have no relocation table.

    m68k/build.sh [output folder]      # default: ../out

## Programs for Emu68

Emu68 starts each of these with the screen already set up (`%a0` points at it, 1280x720,
4 bytes a pixel, stored blue/green/red/unused). Each `.s` file here (except `amiga/`)
is assembled, converted to a raw binary, wrapped in a one-hunk Amiga "hunk" executable
(header, code, end mark), and padded to 4096 bytes — the size `fel/uEnv-emu68.txt`'s
`booti` call loads — then written out under the source file's name with no extension
(e.g. `bars.s` -> `out/bars`, which `fel/start.cmd` copies to `bars.hunk`).

| File | What it does |
|---|---|
| `bars.s` | Colour bars (8 bars x 600 lines) and a white square sliding along the bottom. The default test picture `fel/start.cmd` loads. |
| `speed.s` | Three timed loops (register maths, memory copy, multiply/divide) plus the ARM clock, read through Emu68's `movec` control registers (0x0e0 counter rate, 0x0e1 counter, 0x0e5 ARM cycle counter). Draws the results on screen in a small bitmap font. Run with `start.cmd speed`, which also switches the boot loader to `uEnv-emu68-1800.txt` (1.8 GHz). |
| `chips.s` | Draws through the real Amiga chip registers at `0xdff000` instead of the framebuffer Emu68 hands over: three bitplanes of colour bars, copper-list stripes below them, and a square moved every few frames by the blitter. Only polls the beam position; no interrupts. |
| `irq.s` | Same idea as `chips.s` but driven by interrupts instead of polling: the 68000 sits in `STOP`, and three squares each move from their own source — the vertical blank, a CIA-A timer (~22 Hz), a CIA-B timer (~11 Hz). |

## Kickstart test files

Also built by `build.sh`, from `rom/` and `disk/`, for testing how far a Kickstart ROM
gets when started this way rather than running real Amiga firmware:

- `rom/testrom.s` -> `out/testrom.rom`: a 256 KB stand-in ROM, assembled at `0xF80000`
  and padded with zeroes. It pokes the same addresses a real Kickstart probes at
  startup (chip RAM, the space above it, the space at `0x10000000`, the diagnostic ROM
  area, the custom chip registers, DF0, and whether the ROM itself is writable or
  mirrored at `0xFC0000`) and shows a screen colour per failing check, green if every
  check passes. Used with `start.cmd rom testrom.rom` to sanity-check the boot path
  before trying a real Kickstart image.
- `disk/testboot.s` -> `out/testdisk.adf`: an 880 KB `.adf` boot disk. Its boot block is
  read and called by Kickstart, then issues a `trackdisk.device` `CMD_READ` for a
  sector in the middle of the disk (where `build.sh` has written the ASCII marker
  `"THEA"`) and shows green stripes if that sector read back correctly, red if not.
  `build.sh` computes and inserts the boot block's checksum itself. Used with
  `start.cmd rom kick.rom testdisk.adf` to put a disk in DF0 alongside a ROM.

## AmigaOS program

`amiga/speed.s` is the same three timed loops as `speed.s`, but built (by the `*/amiga/*`
branch of `build.sh`) as an ordinary, unpadded AmigaOS CLI program rather than a
hunk Emu68 loads directly. It opens `dos.library`, times each loop with `DateStamp`
(50 ticks/second) instead of Emu68's cycle counters, and prints the results with
`VPrintf`. Needs a 68020 or better and Kickstart 2 or later. Its purpose is to compare
Emu68's speed against a real Amiga, or against Amiberry, running the identical loops
from `speed.s`, so the three loop bodies are kept in step between both files.
