# Network features

With a USB Ethernet adapter (CDC-ECM, such as an RTL8153) the A1200 gets an address by DHCP and answers as `a1200` and
`a1200.local`. The name can be changed on the settings screen's Machine tab.

**New and not yet tried on a real machine.** Built and tested on a PC and in QEMU. Try it on copies of your files first.

## Turning it on

Make `baremetal/api.txt` on the stick:

    password=at-least-8-characters
    ftp=on
    developer=on

Without this file nothing listens. `ftp=on` adds the FTP server; `developer=on` adds the log, timing and memory calls.

Everything is plain HTTP and FTP: the password can be read by anyone on your network. Use it at home only, and never
forward these ports.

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

## Restarting from the network

A restart comes back into BareMetal1200 only with a boot loader that knows how (trapdoor-linux, a version after 1.3.0,
installed rather than updated). With an older one it starts Linux.

## Wi-Fi

The Machine tab takes an SSID and passphrase and keeps them encrypted in `baremetal/wifi.txt`. There is no Wi-Fi driver
yet: nothing connects.
