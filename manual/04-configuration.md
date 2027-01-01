# Configuration

## Named configurations

Named configurations are in the app folder's `configs/`, one per file, named `NAME.cfg`. Each is a plain text file of
`key=value` lines (comments start with `#`); all paths inside it are relative to the app folder, or from the top
of the stick if they start with `/` (see Storage).

    kickstart=roms/kick31.rom        required; below the app folder, or /THEA1200/Kickstarts/...
    extrom=roms/extended.rom         an extended ROM: absent or empty is none (see below)
    harddrive=harddrives/system.vhd      the drives are optional: absent or empty is none
    harddrive1=
    df0=floppies/game.adf
    df1=
    df2=
    df3=
    floppydrives=2
    floppyspeed=1                    1, 2, 4, 8: how many times a real drive's speed floppies are read at
    video=pal
    harddrivereadonly=off            on: the Amiga cannot change Device 0, where that is a folder; harddrive1readonly= for Device 1
    cd=cdroms/disc.iso               a CD image, read-only as CD0:; leave it out for no CD drive
    graphicscard=on                  on, off
    chipmem=2048                     512, 1024, 2048: chip memory, in KB
    fastmem=8                        0, 1, 2, 4, 8: fast memory, in MB
    z3mem=0                          0, 1, 2, 4, 8, 16, 32, 64, 128: Zorro III fast memory as well, in MB (the screen offers 16 and up)
    rtgmem=8                         4, 8, 16: the graphics card's memory, in MB
    stereo=100                       0 to 100
    port0=mouse                      mouse, joystick, none
    port1=joystick
    cpuspeed=full                    full, a1200, a500: the 68000 held to about a stock machine's speed
    network=on                       on (the default), off: whether bsdsocket.library is offered to the Amiga

`configs/default.txt` names which configuration starts by itself (`config=NAME`, written by **Make default**). Without
one the on-screen menu opens so that you can choose or make one.

A Kickstart is only required to actually **start** a configuration, not to save or create one — you can build a
configuration up (add a hard drive, change settings) before you have pointed it at a ROM.

### Extended ROMs

Some ROMs come in two parts, a Kickstart and an extended ROM of 512 KB (or 256 KB), such as those that people have built
with more in them. Name the second part with `extrom=`, or **Extended ROM** on the System tab. The Amiga sees it at
`0xE00000` and `0xF00000`.

Both parts in one 1 MB file, in either order, need only `kickstart=`. An ordinary A1200 Kickstart needs no extended ROM.
The extended ROMs of the CD32 and the CDTV are of no use here: they want hardware this machine does not have.
AROS, the free Kickstart replacement, is such a pair: `kickstart=roms/aros-rom.bin` and `extrom=roms/aros-ext.bin`.

## The on-screen menu

Press the side button (or F12 at a PC keyboard) to open the menu over the running Amiga's dimmed picture. It is drawn
in a plain sans-serif font, not a Workbench look, so that it is never mistaken for something the Amiga drew.

Across its top are five tabs:

| Tab | Covers |
|---|---|
| Configs | the configurations, with the buttons below |
| Storage | hard drive and disk image files: new, copy, rename, delete, and drive checkpoints |
| Floppies | disk images |
| Network | the adapter, the Wi-Fi network and the address (see Networking) |
| Machine | the clock's time zone, the machine's name on the network, remote access (web, API, FTP) and its password |

The **X** at the upper right, or Esc, goes back to the running Amiga. With no Amiga running it asks whether to return to
trapdoor's menu.

**Return to trapdoor**, at the lower right of every tab, leaves BareMetal1200 for trapdoor's menu, also while an Amiga
runs. It asks first, as what the Amiga has not saved is lost. From the keyboard it is the last item of the Machine tab.

Holding the side button for two seconds goes to trapdoor from anywhere, also while an Amiga runs, with no question: what
the Amiga has not saved is lost. It waits for
writes to the stick to finish, and does nothing while a file is being copied or made in the Storage or Floppies tab.

The Configs tab lists the configurations found on the stick, with these buttons:

| Button | Does |
|---|---|
| Start | runs the selected configuration (needs a valid Kickstart) |
| Stop | halts the running Amiga, without losing the configuration |
| Settings... | opens the tabbed settings dialog for this configuration (storage, display, input, network, and so on) |
| Make default | sets this configuration to start automatically at power-on |
| Duplicate... | copies the configuration under a new name |
| Rename... | renames it |
| Delete... | removes it (the stick's `.cfg` file) |
| New... | creates a new, empty configuration |

A button is greyed out, with an explanatory message, when the action genuinely cannot be done right now — for
example, most actions need the USB stick to be present and read, so they are disabled with a "plug in USB" message
if it isn't.

On-screen help: "0 to 3 change a floppy; Return opens Settings; hold the side button to exit to trapdoor."

### Settings tabs

Opening Settings... for a configuration shows four tabs:

| Tab | Covers |
|---|---|
| System | Amiga type (one for now), CPU speed, Kickstart, extended ROM, chip memory, fast memory, Zorro III fast memory, PAL/NTSC, graphics card, RTG memory (the graphics card's), port 0/port 1 assignment |
| Drives | hard drives (Device 0 and 1), each a hard drive image or a folder (which can be read only), the CD in CD0, floppy drive count, floppy speed, floppies DF0-DF3 |
| Sound | stereo separation, floppy and hard drive sound effect volumes |
| Network | the `network` on/off toggle, with a live status line for whatever Ethernet adapter is attached (see Networking) |

## Pulling the USB stick while running

If the stick is pulled out while an Amiga is running from it, the machine halts immediately (rather than risking
writes to a drive that is no longer there) and the on-screen menu opens automatically, showing why. Put the stick
back in and press Start to resume — this is always a full restart of that configuration, not a pause/resume; nothing
in memory survives it, by design, since continuing to run against a storage device that might have changed under you
is not safe.
