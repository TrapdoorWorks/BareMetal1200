# Reference

## Keys, at the running machine

| Key | Does |
|---|---|
| Side button (or F12) | opens/closes the on-screen Settings/configuration menu |
| Side button, twice, quickly | goes straight to the DF0 floppy-swap screen |
| Side button, held for two seconds | leaves for trapdoor; what the Amiga has not saved is lost |
| 0, 1, 2, 3 | opens the floppy-swap screen for that drive number |
| Return (in the menu) | opens Settings for the selected configuration |

## File types

| Extension | What it is |
|---|---|
| `.rom` | a Kickstart ROM image, 256 KB, 512 KB or 1 MB, or an extended ROM, 256 or 512 KB; not encrypted |
| `.adf` | an Amiga floppy disk image, 880 KB |
| `.hdf` | a raw hard drive image with a rigid disk block |
| `.vhd` | a Virtual Hard Disk image; must be a **fixed** VHD (convert a dynamic one with `stick/make-drive.py`) |
| `.cfg` | a named configuration (the app folder's `configs/NAME.cfg`) |

## Where to look next

- The project's README (in the source repository) tracks what has and hasn't been tried on real hardware, in more
  technical detail than this guide.
- Per-directory README files in the source repository document each part of the port for anyone building it from
  source or wanting to understand how a particular feature (networking, storage, input, the chip core) works.
