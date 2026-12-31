# Network features

Paths written `baremetal/...` here are in the app's folder on the stick, `trapdoor/apps/baremetal1200/`.

With a USB Ethernet or Wi-Fi adapter the A1200 gets an address and answers as `a1200` and `a1200.local`. The name can
be changed on the settings screen's Machine tab.

**New and lightly tried.** Built and tested on a PC and in QEMU, and partly on one real machine. Try it on copies of
your files first.

## The Network tab

The left side picks the adapter, the right side how the address is got. Put a USB stick in first: the choices are kept
on it.

- **Preferred interface**: **Ethernet** or **Wi-Fi**. It is used whenever its adapter is plugged in, and only it. While
  it is missing the other one stands in, and its heading says so. With nothing picked, a cable with a link is used
  first, otherwise Wi-Fi.
- Each shows the adapter's maker and name, or `none found`. One with no driver yet is named with its ID numbers: please
  ask for it in the [issues](https://github.com/TrapdoorWorks/BareMetal1200/issues).
- **IP Assignment**: **Automatic** asks the router (DHCP) and shows how far that has got. **Manual** takes an IP
  address, netmask, gateway and DNS server you type.

Ethernet needs an adapter of the CDC-ECM kind, such as a Realtek RTL8153. It also shows whether the link is up, and at
what speed. Unplugging the adapter or the cable and plugging it back in may not get an address again: restart if so.

## Turning it on

On the settings screen's Machine tab, under Remote access: **Set password** (8 to 63 characters), then switch **Web/API** and **FTP** on or
off. The change takes effect at once. Without a password every API call is answered 401 and FTP refuses the login.

The network settings are in `/trapdoor/config/network.txt` and `/trapdoor/config/wifi.bin` on the stick, which trapdoor
uses too: address, DNS, time server, time zone, Wi-Fi and password are set once for both. Settings in BareMetal1200's
own older files (`api.txt`, `network.txt`, `time.txt`, `wifi.txt`) are taken over at the first start.

`network.txt` holds a salted hash of the password, not the password. A line `password=...` written
there on a PC is replaced by its hash at the next start. `developer=on`, added by hand, adds the log, timing and memory
calls.

The password itself still crosses your network unencrypted (plain HTTP and FTP): use it at home only, never forward
these ports, and do not reuse a password.

## Web page and API

Open `http://a1200.local/`: configurations (start, edit, power off), floppies (insert, eject), reset, restart and the log.
The calls behind it are in `h6/api/api.h`; `mcp/` lets Claude use them.

## FTP

The whole USB stick, port 21, passive mode, one connection at a time (in FileZilla set the limit to 1). Any user name,
the password from `network.txt`. Windows' own `ftp.exe` does not work (it needs active mode). The app's folder is
`/trapdoor/apps/baremetal1200` (`baremetal/` in this document). In it:

- New version: upload `bin/Emu68.img`. The old one stays until the new one has arrived whole. Then restart.
- `logs/serial.log` and `logs/timing.txt` can be downloaded.
- `SITE REBOOT` restarts the A1200.

Refused:

- changing a hard drive or disk in use
- changing anything in `/THEA1200` (the stock system's) or `/trapdoor/boot` (it starts the machine)
- moving or deleting the app's folder, or a folder it is in

`GET /v1/screen` answers what is on the TV now as a 1280 x 720 BMP (the Machine tab's **Screenshot**):

    curl -H "X-Password: your-password" http://a1200.local/v1/screen -o screen.bmp

## A folder as a drive

A configuration's Device 0 or Device 1 can be a folder directly in `baremetal/harddrives` (one with no `.vhd` or `.hdf`
in it). The Amiga sees it as `DH0:` or `DH1:`, named after the folder, and boots from it if it has `S/Startup-Sequence`.
The protection flags and comments the stick cannot hold are kept in `NAME.uaem` files beside the files, as FS-UAE writes
them. A folder has no checkpoints.

## Hard drive checkpoints (VHD only)

With the Amiga off, the settings screen's Storage tab, the web page or the API can take a checkpoint of a drive,
go back to it (Revert) or keep the changes (Merge). Changes go into `NAME.avhd` beside the drive.

**While a drive has a checkpoint, do not let Linux or Amiberry write its .vhd**: they see the drive without the newer
changes, and writing it can corrupt the drive when the checkpoint is merged or used again.

While a file is being uploaded over FTP, changes from the web page and API are refused.

## Restarting from the network

BareMetal1200 does not come back by itself after a restart. **Exit to trapdoor**, at the lower right of
every settings tab (and any restart), goes to trapdoor's menu; a trapdoor older than the one that added this waits for
the power button first.

## Wi-Fi

The driver is for adapters with these Realtek chips. Others are not supported yet. The download has both chips'
firmware in the app folder's `firmware/` (it is Realtek's, as
[linux-firmware](https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git) distributes it).

| Chip | USB ID | Firmware |
|---|---|---|
| RTL8188EU, EUS | `0bda:8179`, or Edimax's `7392:b811` | `firmware/rtl8188eufw.bin` |
| RTL8188CUS | `0bda:8176` | `firmware/rtl8192cufw_TMSC.bin` |

1. On the Network tab, make **Wi-Fi** the preferred interface.
2. **Scan** lists the networks in range (the Amiga waits a few seconds). Pick yours, or type its name in **SSID**: a
   hidden network has to be typed.
3. Type the **Passphrase** and press **Join now**.

**Details** shows how far the adapter got. Its **Show log** puts the USB and Wi-Fi log on the screen, with network names
and hardware addresses left out, and **Save report** writes both to `baremetal/wifi-report.txt`.

Only WPA2 networks can be joined: not open, WEP or WPA3-only ones. **Disconnect** leaves the network.

Up to eight networks are saved, each with its own passphrase, encrypted in `baremetal/wifinets.txt` (the one in use is
also in `/trapdoor/config/wifi.bin`). The **Scan** list marks them **Saved**: picking one joins it without typing, and
**Forget** removes it, also when it is out of range. At start the one in use is joined, or if it is not heard, the last
used of the saved ones that is.

**Details** shows the adapter, firmware, signal, address and traffic counts. **Save report** writes them, with the log's
Wi-Fi and USB lines, to `baremetal/wifi-report.txt`. Network names and MAC addresses are left out of the report, and the
passphrase is never in it. Read it before you send it.

Plug the adapter in before power-on if it is not seen.

## Disk images

`PUT /v1/floppies/NAME:new` makes a formatted, empty disk; `:copy?to=NAME` and `:rename?to=NAME` copy and rename one,
and `DELETE /v1/floppies/NAME` deletes it. A new one goes into `/Amiga/floppies`; one there goes by its whole path,
`/v1/floppies/%2FAmiga%2Ffloppies%2FNAME`, as `GET /v1/floppies` lists it. Hard files work the same way.
A disk that is in a drive of the running Amiga is left alone.

Drive files are the same below `/v1/hardfiles/`, with `:new?size=MB` (100, 250, 500, 1000 or 2000; `.vhd`, or `.hdf` if
the name ends so). `:tovhd` makes a fixed VHD of an `.hdf` in place: what is in it stays. A new file or a copy takes a while: the A1200's screen shows it, and `GET /v1/hardfiles:job` says how
far it is.

## The machine's settings

`GET /v1/settings` answers with the time zone, name, Wi-Fi network and the Web/API and FTP switches; a passphrase or
password is never given out. `PUT /v1/settings/NAME` sets `timezone` (minutes from UTC), `hostname`, `ssid`,
`passphrase`, `api`, `ftp` or `password`, with the value as the body. `PUT /v1/machine:linux` exits to trapdoor, and `PUT /v1/machine:menu` opens or closes the menu
on the A1200's screen.

## A key for a program on your PC

A `key-hash=sha256$1$salt$hash` line in `/trapdoor/config/network.txt` lets a long random key in as well as the password, for the web
page, the API and FTP: a script can upload a new build without knowing your password. `salt` is 16 bytes in hex and
`hash` is SHA-256 of the salt's bytes followed by the key. The drive holds only the hash. Delete the line to revoke it.

