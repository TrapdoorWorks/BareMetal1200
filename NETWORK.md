# Network features

With a USB Ethernet adapter (CDC-ECM, such as an RTL8153) the A1200 gets an address by DHCP and answers as `a1200` and
`a1200.local`. The name can be changed on the settings screen's Machine tab.

**New and not yet tried on a real machine.** Built and tested on a PC and in QEMU. Try it on copies of your files first.

## Turning it on

On the settings screen's Machine tab: **Set password** (8 to 63 characters), then switch **Web/API** and **FTP** on or
off. The change takes effect at once. Without a password every API call is answered 401 and FTP refuses the login.

The stick's `baremetal/api.txt` holds a salted hash of the password, not the password. A line `password=...` written
there on a PC is replaced by its hash at the next start. `developer=on`, added by hand, adds the log, timing and memory
calls.

The password itself still crosses your network unencrypted (plain HTTP and FTP): use it at home only, never forward
these ports, and do not reuse a password.

## Web page and API

Open `http://a1200.local/`: configurations (start, edit, power off), floppies (insert, eject), reset, restart and the log.
The calls behind it are in `h6/api/api.h`; `mcp/` lets Claude use them.

## FTP

The stick's `baremetal/` folder, port 21, passive mode, one connection at a time (in FileZilla set the limit to 1). Any
user name, the password from `api.txt`. Windows' own `ftp.exe` does not work (it needs active mode).

- New version: upload `bin/Emu68.img`. The old one stays until the new one has arrived whole. Then restart.
- `logs/serial.log` and `logs/timing.txt` can be downloaded.
- A hard drive or disk in use is refused.
- `SITE REBOOT` restarts the A1200.

`GET /v1/screen` answers what is on the TV now as a 1280 x 720 BMP (the Machine tab's **Screenshot**):

    curl -H "X-Password: your-password" http://a1200.local/v1/screen -o screen.bmp

## A folder as a drive

A configuration's Device 0 or Device 1 can be a folder directly in `baremetal/harddrives` (one with no `.vhd` or `.hdf`
in it). The Amiga sees it as `DH0:` or `DH1:`, named after the folder, and boots from it if it has `S/Startup-Sequence`.
The protection flags and comments the stick cannot hold are kept in `NAME.uaem` files beside the files, as FS-UAE writes
them. A folder has no checkpoints.

## Hard drive checkpoints (VHD only)

With the Amiga off, the settings screen's Hard files tab, the web page or the API can take a checkpoint of a drive,
go back to it (Revert) or keep the changes (Merge). Changes go into `NAME.avhd` beside the drive.

**While a drive has a checkpoint, do not let Linux or Amiberry write its .vhd**: they see the drive without the newer
changes, and writing it can corrupt the drive when the checkpoint is merged or used again.

While a file is being uploaded over FTP, changes from the web page and API are refused.

## Restarting into Linux

The Machine tab has **Restart into Linux** (press it twice).

## Restarting from the network

A restart comes back into BareMetal1200 only with a boot loader that knows how (trapdoor-linux, a version after 1.3.0,
installed rather than updated). With an older one it starts Linux.

## Wi-Fi

The Machine tab takes an SSID and passphrase and keeps them encrypted in `baremetal/wifi.txt`. There is no Wi-Fi driver
yet: nothing connects.

## Disk images

`PUT /v1/floppies/NAME:new` makes a formatted, empty disk; `:copy?to=NAME` and `:rename?to=NAME` copy and rename one,
and `DELETE /v1/floppies/NAME` deletes it. A disk that is in a drive of the running Amiga is left alone.

Drive files are the same below `/v1/hardfiles/`, with `:new?size=MB` (100, 250, 500, 1000 or 2000; `.vhd`, or `.hdf` if
the name ends so). `:tovhd` makes a fixed VHD of an `.hdf` in place: what is in it stays. A new file or a copy takes a while: the A1200's screen shows it, and `GET /v1/hardfiles:job` says how
far it is.

## The machine's settings

`GET /v1/settings` answers with the time zone, name, Wi-Fi network and the Web/API and FTP switches; a passphrase or
password is never given out. `PUT /v1/settings/NAME` sets `timezone` (minutes from UTC), `hostname`, `ssid`,
`passphrase`, `api`, `ftp` or `password`, with the value as the body. `PUT /v1/machine:linux` restarts into Linux, and `PUT /v1/machine:menu` opens or closes the menu
on the A1200's screen.

## A key for a program on your PC

A `key-hash=sha256$1$salt$hash` line in `baremetal/api.txt` lets a long random key in as well as the password, for the web
page, the API and FTP: a script can upload a new build without knowing your password. `salt` is 16 bytes in hex and
`hash` is SHA-256 of the salt's bytes followed by the key. The drive holds only the hash. Delete the line to revoke it.

