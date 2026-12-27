# Reference

## start.cmd options

Run from the folder you unzipped the kit into, with THE A1200 already in FEL mode:

| Command | Runs |
|---|---|
| `start.cmd` | `bars.hunk`: colour bars and a moving square — the default test picture |
| `start.cmd speed` | `speed.hunk`: a 68000 speed test, at 1.8 GHz (the boot loader otherwise runs at 888 MHz) |
| `start.cmd chips` | a test that draws through the real chip registers: colour bars in bitplanes, copper stripes, a blitter-moved square |
| `start.cmd irq` | the same idea as `chips`, but each of three moving squares is driven by its own hardware interrupt (vertical blank, CIA-A, CIA-B) instead of being polled |
| `start.cmd rom c:\path\to\kick.rom` | boots your own Kickstart ROM image (256 or 512 KB, not encrypted) |
| `start.cmd rom c:\path\to\kick.rom disk.adf` | the same, with an 880 KB floppy disk image placed in DF0, write protected |

None of these write anything to THE A1200's NAND flash.

## Drive activity lights, as status during start.cmd

| Lights | Means |
|---|---|
| Both on | the boot loader has set up the HDMI picture and is handing off to Emu68 |
| One goes off | Emu68 has started |
| Both off | Emu68 found what it needed (the Kickstart, if one was sent) |

## Keys, at the running machine

| Key | Does |
|---|---|
| Side button (or F12) | opens/closes the on-screen Settings/configuration menu |
| Side button, twice, quickly | goes straight to the DF0 floppy-swap screen |
| 0, 1, 2, 3 | opens the floppy-swap screen for that drive number |
| Return (in the menu) | opens Settings for the selected configuration |

## File types

| Extension | What it is |
|---|---|
| `.rom` | a Kickstart ROM image, 256 or 512 KB, not encrypted |
| `.adf` | an Amiga floppy disk image, 880 KB |
| `.hdf` | a raw hard drive image with a rigid disk block |
| `.vhd` | a Virtual Hard Disk image; must be a **fixed** VHD (convert a dynamic one with `stick/make-drive.py`) |
| `.cfg` | a named configuration (`baremetal/configs/NAME.cfg`) |

## Where to look next

- The project's README (in the source repository) tracks what has and hasn't been tried on real hardware, in more
  technical detail than this guide.
- Per-directory README files in the source repository document each part of the port for anyone building it from
  source or wanting to understand how a particular feature (networking, storage, input, the chip core) works.
