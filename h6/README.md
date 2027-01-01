# h6

Emu68's port to THE A1200's Allwinner H6 (`src/h6/` once this is dropped into an Emu68 checkout; `emu68.patch`
adds the target and the files below to Emu68's `CMakeLists.txt`). Emu68 runs the 68000 on one ARM core; this directory
runs the AGA chips, CIAs and the rest of the machine on the second. The AGA chip core itself (`custom.c`, `disk.c`,
...) lives in the vendored `aga/` submodule; `aga-*.patch` are small additions this port needs from it (more disk
drives, write-back for floppy saving, NTSC active-line count) and are applied when `aga/` is built. `Emu68/` is also
vendored and not described here.

Everything is C, no C library beyond what Emu68 and the chip core bring (`aga_libc.c`, `support_h6.c`); where a file
says it "also builds on a PC", there is a matching `*test/` directory beside `h6/` (`configtest/`, `bsdtest/`,
`usbtest/`, `idetest/`, `writetest/`, `sharetest/`, `dirtest/`, `rtctest/`, `ecmtest/`, `configwritetest/`, `padtest/`)
that exercises it there, under VICE/QEMU/a mocked device, or plain unit tests.

## Startup and memory map

`start_h6.c` is the entry point Emu68 calls into (`platform_init()`, `platform_post_init()`, `h6_memory_size()`).
It works out where everything goes in the RAM block the boot loader leaves above U-Boot: reading the display
engine's current framebuffer address (`DE_FB_ADDR`) tells it where the boot loader's HDMI picture sits, and chip
memory, a ROM slot, 8 MB for fast memory (the most `fastmem` can ask for), the hard drive image and room for the RTG card's VRAM (16 MB, the most `rtgmem` can ask for) are each placed below that, in
that order (`h6_memory_size()`). Zorro III fast memory (`z3mem`, up to 128 MB) is at the other end of the block, which is
only used while starting up; Kickstart puts it at `0x40000000`, where the H6 has that memory too. `h6_rom_install()` is called by Emu68 once U-Boot's ramdisk (a Kickstart image,
maybe with a floppy and/or hard drive image appended) is in hand; it validates the ROM, starts USB, decides whether
to wait for a configuration to be chosen (`h6_setup_waiting()`) or boot straight in, and either way ends by calling
`h6_machine_start()`.

Autoconfig for the extra boards (fast memory, Zorro III memory, the RTG card, the directory drive, the network board) is
walked in `start_h6.c` too (`h6_board_read()`/`h6_board_write()`, `boards_list()`): each board is a fixed set of
identity nibbles at `0xE80000`, placed one at a time as Kickstart asks for its address.

The power button (`h6_power_poll()`) and both drive activity lights are also handled here: a tap shuts down, holding
it two seconds restarts, and shutdown/restart wait for the USB stick to go quiet (so a write in progress isn't cut
off) before asking the boot loader to reset the board via PSCI, leaving a note in an RTC register that survives
reset.

## The machine's state machine

`chip_h6.c` owns the running/stopped/reset state:

| Function | What it does |
|---|---|
| `h6_machine_start()` / `h6_machine_stop()` | let the 68000 run, or hold it reset (used while waiting for a configuration to be picked, or while the USB stick holding the running Amiga's files has been pulled) |
| `h6_chip_start()` | called as the 68000 is about to run; hands the chips to the second core if there is one |
| `h6_core1()` | the second core's loop: once the first core is about to start the 68000, keeps calling `machine()` forever — USB polling, chip/CIA catch-up, floppy saving, audio, bsdsocket, clock, keyboard, the settings menu, then shows the finished frame |
| `h6_chip_tick()` | the single-core fallback, called from the millisecond timer interrupt instead |
| `h6_machine_reset()` | a 68000 reset: settles any floppy write in progress, resets the chips/CIAs/keyboard/joysticks/clock/IDE, calls `h6_setup_reset()` and `h6_boards_reset()`, and — if the machine is stopped — sits spinning the menu loop until something restarts it |

`setup_h6.c` tracks which named configuration (`config_h6.c`) is running: `h6_setup_boot()` loads
`baremetal/configs/default.txt` at power-on; `h6_setup_choose()`/`h6_setup_use()` stage a configuration picked in the
menu; `h6_setup_take()` (called from `h6_machine_reset()` via `h6_setup_reset()` in `start_h6.c`) makes it the one
that actually runs, at the next reset. With no usable configuration the machine falls back to whatever the ROM file,
`drive.vhd`/`drive.hdf` and `df0.adf` on the stick already gave it, as before configurations existed.

## Configuration and the on-screen Settings menu

- **`config_h6.h`/`config_h6.c`** — the `h6_config_t` struct (Kickstart and drive paths, floppy drive count,
  PAL/NTSC, graphics card on/off, fast memory, drive-sound volumes,
  stereo separation, port assignments, CPU speed class, network on/off) and the parser for
  `baremetal/configs/NAME.cfg` key=value text files and `default.txt`, in the same format Amiberry uses.
- **`config_write_h6.c`/`.h`** — the inverse: writes the same text back out, byte at a time (so endianness doesn't
  matter), and is built with no C library so it also runs on a PC (`configwritetest/`). Refuses to write anything
  its own parser wouldn't read back identically, since U-Boot's `env import -t -r` also has to parse `default.txt`.
- **`floppy_h6.c`** — much larger than its name suggests: it is also the on-screen Settings/floppy-swap GUI. Opened
  by the side button or F12, it draws a dialog over the dimmed picture (deliberately unlike any Amiga window, using
  DejaVu Sans glyphs baked into `gui_font.h` by `gui/font.py`, so it's never mistaken for Amiga content), lets the
  mouse or keyboard choose a floppy image and drive, insert/swap it (with an optional restart, for games that need
  booting from the new disk), and edit/create/run configurations. Pulling the USB stick out from under a running
  Amiga stops the machine and opens this menu, rather than leaving a black screen. `h6_menu_open()`/`h6_menu_showing()`
  are its entry points from the rest of the port; the Amiga keeps running underneath with its picture frozen and no
  input while the menu is up.
- **`setup_h6.c`/`.h`** — see above.

## Floppy and USB-stick storage

- **`share_h6.c`** — read-only access to a FAT32/exFAT volume (whole stick, or an MBR/GPT partition) on the USB
  stick: finds files and folders, never writes. Also builds on a PC (`sharetest/`).
- **`write_h6.c`** / **`store_h6.c`** — save/delete/rename/copy/create files on that volume. `write_h6.c` is the
  general-purpose version (also builds on a PC, `writetest/`); `store_h6.c` is the same logic specialised for what
  the directory drive (`dosdir_h6.c`) needs. Both are careful to leave the filesystem consistent after a power cut:
  a replaced file is never overwritten in place, and writes are ordered so a cut-off leaves either the old or the
  new state, never a mix.
- **`stick_h6.c`** — hard drive images (`baremetal/drive.hdf`, a fixed `drive.vhd`, or whatever a configuration
  names) as files on the stick. The filesystem is read exactly once, to locate the file's sectors; after that, reads
  and writes go straight to those sectors, so the file can never grow, move or be corrupted by a filesystem bug.
  Feeds `ide_h6.c`.
- **`checkpoint_h6.c`/`diffvhd_h6.c`** — a checkpoint of a fixed VHD: `NAME.avhd` beside `NAME.vhd`, a differencing
  VHD of fixed size that takes all writes while it is there, so the drive can be reverted to how it was or the changes
  merged into it. Take, Revert and Merge are on the settings screen's Hard files page, the web page, the API
  (`PUT /v1/drives/hd0:checkpoint`) and the MCP server, all only with the Amiga off. The drive and its side file count
  as in use: neither FTP nor the screen deletes, renames or copies them. A side file that does not fit its drive keeps
  the drive from being attached; a merge that a power cut stopped is finished at the next start. Linux and Amiberry
  see the drive without the checkpoint's changes, and must not write it while there is one. Also builds on a PC
  (`cptest/`).
- **`adf_h6.c`** — the same read-once/write-direct approach for floppy images (`.adf` files), with extra
  before-every-write checks that the volume and the exact sectors about to be touched still hold what they held when
  opened; a stick that changed underneath, or a file that moved, is left alone rather than risking corruption. Saves
  a track as soon as the Amiga finishes writing it, in write order, so a power cut mid-write leaves the image in a
  state a real floppy drive could also have left it in. A file with the read-only attribute (or already loaded in
  another drive, or a disk appended to a ROM file) can't be written.
- **`dosdir_h6.c`/`dosdir/dosdir.s`** — a 64 KB Zorro II board whose diagnostic area installs an AmigaDOS handler
  (assembled by `dosdir/build.sh` into `dosdir_rom.h`, checked into the repo since CI has no Amiga assembler) that
  exposes folders of the stick as volumes (Device 0 and 1). The handler only forwards request packets;
  `dosdir_h6.c` answers them, treating every address from the Amiga as untrusted and reading/writing its memory a
  byte at a time big-endian-first (so it also builds on a PC, `dirtest/`). Writable only if `h6_dosdir_store()` was
  given an `h6_store_t` (backed by `store_h6.c`); otherwise read-only.
- **`iso_h6.c`** — reads an ISO 9660 image (Rock Ridge, Joliet) on the stick for the volume behind `CD0:`, which
  `dosdir_h6.c` serves like its folders, read-only. The handler asks once a second whether the disc was changed and
  then takes the old volume off AmigaDOS's list and adds the new one. Tests: `isotest/`, `dirtest/`, and
  `dev/cdtest.sh` with the real Kickstart in QEMU.

## Hard drive (Gayle/IDE)

**`ide_h6.c`/`ide_h6.h`** emulates Gayle's identity/interrupt registers and up to two ATA drives (`H6_IDE_DRIVES`,
Device 0/1) as `scsi.device` sees them on a real A1200. A drive is either an image kept wholly in memory (one
appended after the ROM/floppy in the boot file, lost on power-off) or backed by sector read/write callbacks
(`stick_h6.c`, for `drive.hdf`/`drive.vhd` or a configuration's own drive files — written through and kept on the
stick). Also builds on a PC (`idetest/`).

## Input

- **`usb_h6.c`/`.h`** — the USB host driver: the H6's DesignWare-based xHCI controller, one hub, keyboard/mouse
  (boot protocol), HID/XInput gamepads (decoded by `pad_h6.c`), one mass-storage stick and one Ethernet adapter
  (transport for `ecm_h6.c`). Polled, no interrupts — `usb_h6_poll()` must be called regularly. Explicitly not
  handled: a second stick, isochronous transfers. **`ehci_h6.c`** and **`ohci_h6.c`** drive the leftmost and the
  internal socket, which are not on that controller.
- **`keys_h6.c`/`.h`** — turns USB keyboard reports into Amiga key codes, fed to the Amiga one byte at a time
  through CIA-A's serial register, each waiting for acknowledgement before the next.
- **`joy_h6.c`/`.h`** and **`pad_h6.c`/`.h`** — which port (mouse's port 0 / joystick's port 1) each USB pad drives,
  and decoding of a pad's HID report descriptor (or XInput) into axes/hat/buttons, including CD32-pad behaviour
  matching WinUAE. Untrusted input: lengths from the device are always checked. Tested on a PC (`padtest/`), not yet
  on a machine.
- **`cia_h6.c`/`.h`** — the two 8520 CIAs (timers, interrupts, time-of-day, the two I/O ports); also where the
  floppy drive's control lines and the keyboard's serial register live.
- **`rtc_h6.c`/`.h`** — the A1200's battery-backed clock (OKI MSM6242B) as `battclock.resource` sees it; since the H6
  board has no RTC battery of its own, the "current" time is whatever `h6_rtc_set()` was given plus elapsed time.
- **`clock_h6.c`/`.h`** — sets that clock from NTP (`net/`) at boot, and the time zone from the network settings
  (`utc=±HH:MM`; no DST, changed by hand).

## Chips and graphics

- **`chip_h6.c`/`.h`** — wires the AGA chip core (`aga/`) and the CIAs into Emu68: 68000 accesses to `0xDFF000` and
  `0xBFD000` fault, and Emu68's fault handler lands here. Owns the two-core split described above, and the state
  machine (`h6_machine_start/stop/reset`).
- **`irq_h6.c`/`.h`** — a one-millisecond GICv2 timer interrupt so the chips/CIA timers advance even while the
  68000 isn't touching them; only used without a second core.
- **`screen_h6.c`/`.h`** — Emu68's own text (boot messages, the speed line), drawn with Emu68's Topaz font straight
  into the picture the boot loader already set up (1280x720 XRGB8888, 76x42 characters); nothing is read back, and a
  `SCREEN_TEXT` compile-time flag decides whether it's shown at all (the serial port always gets the same text).
- **`audio_h6.c`/`.h`** — Paula's audio over HDMI at 48 kHz: the chip core writes samples into a ring in memory, a
  DMA channel feeds them continuously into I2S1, which the boot loader's HDMI-as-DVI setup is switched over to carry
  sound. Register sequences are taken from Linux's sunxi I2S/DMA/CCU/HDMI drivers.
- **`rtg_h6.c`/`.h`** + **`uaegfx/uaegfx.s`** (assembled into `uaegfx_rom.h` by `uaegfx/build.sh`) — a
  `uaegfx.card` of our own on a 64 KB Zorro II board, for drives set up under WinUAE with RTG. The Amiga's graphics
  software draws straight into the card's own memory; this file is told which part to show and in which colours and
  puts that on the TV (`h6_rtg_show()`), does the blits the Amiga's software can't do itself, and overlays the
  card's hardware pointer. No line drawing; 16/32-bit screen modes are untested.

## bsdsocket.library and the network (`net/`)

`bsdsocket.library` works on a real machine: `bsdsocktest` (a third-party BSD-socket compliance test for Amiga)
scores 113/125 on THE A1200 — core sockets, send/recv, select, DNS, transfer and TCP/UDP throughput all pass. The
remaining failures are narrow edge cases (raw ICMP sockets, exact `SO_RCVBUF`/`SO_SNDBUF` sizing, `sendmsg`/`recvmsg`,
urgent/out-of-band data, and a couple of AmiTCP-specific table-size quirks), not basic breakage.

- **`bsd_h6.c`/`.h`** + **`bsdsocket/bsdsocket.s`** (assembled into `bsdsocket_rom.h` by `bsdsocket/build.sh`) — a
  bsdsocket.library implementation on bare metal, the same shape as WinUAE's: another 64 KB Zorro II board whose
  diagnostic area installs the library stub. The 68000-side stub does nothing but put a call's arguments in a
  request block on the caller's stack and point a board register at it; everything (sockets, descriptor tables per
  opener, errno, signal masks, blocking calls answered as "wait" and retried from `Wait()`) happens in `bsd_h6.c`.
  Nothing here blocks; a socket event raises interrupt level 2 and the library's own interrupt server does the
  `Signal()`. `h6_bsd_allow_network()` lets a configuration (`config_h6.c`'s `network` field) turn the board off
  entirely without `bsd_h6.c` needing to know what a configuration is — the PC test harness (`bsdtest/`) links
  `bsd_h6.c` alone and never calls that setter, so it keeps running with the board always on, its old behaviour.
- **`net_host.h`** is the contract `bsd_h6.c` requires of a TCP/IP stack (non-blocking, one call at a time under
  the machine's lock, BSD-numbered errors, plain-integer addresses/ports). **`net/net_lwip.c`/`.h`** implements it
  on top of lwIP.
- **`net/net.h`/`net.c`** is a non-blocking socket layer wrapping lwIP's raw API: Ethernet interface, DHCP or
  static address, name lookup, NTP, randomness, and the poll loop (`ns_poll()` must be called regularly; after any
  call, `ns_take_events()`/`ns_ready()` say what changed — nothing calls back into the caller directly).
  **`net/net_sock.c`** is the socket layer proper: each TCP socket gets a receive ring sized to its own window (so
  one connection can't starve the others of buffers), UDP sockets ring whole datagrams behind an 8-byte header.
- **`net/net_ecm.c`** implements `net_frame.h` (what the stack needs from a network adapter) on top of `ecm_h6.c`/`.h`
  — USB CDC-ECM (written for the Realtek RTL8153, `0bda:8153`, configuration 2) — and of Wi-Fi (below); it also builds
  against mocked adapters on a PC (`ecmtest/`). `h6_link_choose()` holds the interface preferred on the Network tab. Only
  that one is used while its adapter is plugged in; with nothing picked, or the preferred one missing, a cable with a
  link comes first. A NIC unplugged and replugged (or the cable pulled and reinserted) does not reliably reacquire a DHCP lease
  yet — a known issue, not yet fixed.
- **`wifi_h6.c`** drives a Realtek RTL8188EU or RTL8188CUS (registers and their order from Linux's `rtl8xxxu`), with
  the chip's firmware read from `baremetal/firmware/`. The RTL8188CUS has only run against the test's pretend chip, and
  its IQ calibration is not done. The Details popup's **Show log** puts the USB and Wi-Fi log on the screen, for a
  photograph; **`wifi_sta_h6.c`** and **`wifi_crypto_h6.c`** join a WPA2 network.
  `start_h6.c` does the listening and joining, both at start and for the screen's Scan, Join now and Disconnect.
- **`net/net_port_h6.c`** is the bare-metal side of `net_port.h` (locking, entropy from the cycle counter) . `net/net_libc.c` fills in the handful of libc functions lwIP needs
  that Emu68 doesn't provide.
- **`net/lwipopts.h`**, **`net/net_config.h`**, **`net/arch/cc.h`** are lwIP 2.2.1 configuration: no OS, IPv4 only,
  raw API, everything statically allocated, AArch64 big-endian target description.
- `start_h6.c`'s `network_start()`/`clock_start()` bring the adapter up automatically, by DHCP or with the address
  typed on the Network tab (`/trapdoor/config/network.txt`), whenever the running configuration's `network` setting allows it.
  Wi-Fi is listened for and joined a step at a time by the second core, so nothing waits for it. Kickstart looks for the
  clock only as it starts: trapdoor leaves the time at 0x43301000 (its `app/launch.h`), and only without that, and with a
  configuration that starts by itself, is Kickstart held for NTP: 12 seconds at most, 6 with no link, 30 with Wi-Fi still joining.
- `stage()` in `start_h6.c` shows each step of the start on the screen and puts `[BOOT] N ms: step` in the log.

## Licensing note

Per the root README: `aga/` (vendored) is GPL-2.0-only; Emu68 (vendored) is MPL-2.0; `h6/net/lwip/` is lwIP under a
BSD licence (`h6/lwip/COPYING`); other files in `h6/` are marked individually, most `GPL-2.0-only`; the USB, sound and timer interrupt files (`usb_h6`, `ehci_h6`, `ohci_h6`, `audio_h6`, `irq_h6.c`) are `GPL-2.0-or-later`. `gui_font.h`'s DejaVu
Sans glyph data carries the Bitstream Vera / DejaVu licence notice reproduced in that file.
