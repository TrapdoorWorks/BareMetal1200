# Configuration

## Named configurations

Put named configurations in `baremetal/configs/` on the USB stick, one per file, named `NAME.cfg`. Each is a plain
text file of `key=value` lines (comments start with `#`); all paths inside it are relative to `baremetal/` on the
stick.

    kickstart=roms/kick31.rom        required; every path is below baremetal/
    harddrive=harddrives/system.vhd      the drives are optional: absent or empty is none
    harddrive1=
    df0=floppies/game.adf
    df1=
    df2=
    df3=
    floppydrives=2
    video=pal
    shared=shared                    a folder, the read-only volume Shared: in AmigaDOS
    graphicscard=on                  on, off
    fastmem=8                        0, 8
    stereo=100                       0 to 100
    port0=mouse                      mouse, joystick, none
    port1=joystick
    cpuspeed=full                    full, a1200, a500: the 68000 held to about a stock machine's speed
    network=on                       on (the default), off: whether bsdsocket.library is offered to the Amiga

`baremetal/configs/default.txt` names which configuration starts automatically at power-on (`config=NAME`); without
one, or with no configurations at all, the on-screen menu opens so you can choose, and the machine falls back to a
plain ROM/disk/hard-drive setup if nothing is chosen (see Getting started).

A Kickstart is only required to actually **start** a configuration, not to save or create one — you can build a
configuration up (add a hard drive, change settings) before you have pointed it at a ROM.

## The on-screen Settings menu

Press the side button (or F12 at a PC keyboard) to open the menu over the running Amiga's dimmed picture. It never
looks like Amiga content on purpose — it is drawn in a plain sans-serif font, not a Topaz/Workbench look, so it is
never mistaken for something the Amiga itself drew.

The menu lists configurations found on the stick, each with buttons:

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
| Close | dismisses the menu and returns to the running Amiga |

A button is greyed out, with an explanatory message, when the action genuinely cannot be done right now — for
example, most actions need the USB stick to be present and read, so they are disabled with a "plug in USB" message
if it isn't.

On-screen help: "0 to 3 change a floppy; Return opens Settings; the side button twice goes straight to DF0."

### Settings tabs

Opening Settings... for a configuration shows four tabs:

| Tab | Covers |
|---|---|
| System | Kickstart, PAL/NTSC, graphics card, fast memory, floppy drive count, port 0/port 1 assignment, CPU speed |
| Drives | hard drives (Device 0 and 1), the `Shared:` folder and its boot priority, floppies DF0-DF3 |
| Sound | stereo separation, floppy and hard drive sound effect volumes |
| Network | the `network` on/off toggle, with a live status line for whatever Ethernet adapter is attached (see Networking) |

## Pulling the USB stick while running

If the stick is pulled out while an Amiga is running from it, the machine halts immediately (rather than risking
writes to a drive that is no longer there) and the on-screen menu opens automatically, showing why. Put the stick
back in and press Start to resume — this is always a full restart of that configuration, not a pause/resume; nothing
in memory survives it, by design, since continuing to run against a storage device that might have changed under you
is not safe.
