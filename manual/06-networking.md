# Networking

With a USB Ethernet adapter (CDC-ECM kind, such as a Realtek RTL8153) or a Wi-Fi adapter (Realtek RTL8188EU or EUS
chip), the machine gets on the network and its clock is set from the Internet at start.

## The Network tab

- **Preferred interface**: Ethernet or Wi-Fi.
- **IP Assignment**: Automatic asks the router (DHCP). Manual takes an address, netmask, gateway and DNS server you type.
- **Wi-Fi**: Scan lists the networks in range; pick one or type its name, type the passphrase, and press Join now. Only
  WPA2 networks can be joined. The chip's firmware has to be in the app folder as `firmware/rtl8188eufw.bin`, as
  [linux-firmware](https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git) distributes it.

## bsdsocket.library

Amiga programs that use `bsdsocket.library` can use the network. It passes 113 of the 125 tests of `bsdsocktest` on the
machine; the failures are narrow cases (raw ICMP, socket buffer sizes, `sendmsg()`/`recvmsg()`, out-of-band data). A
configuration's Network tab can turn it off for that configuration.

## From a PC

On the Machine tab, set a password, then switch on **Web/API** or **FTP**. The machine answers as `http://a1200.local/`
(the name can be changed there): configurations, floppies, reset and the log in a web page, and the app folder over FTP.
The password crosses your network unencrypted: use this at home only. The details are in `NETWORK.md` in the source
repository.

## A known issue

Unplugging and replugging a USB Ethernet adapter, or its cable, does not reliably bring the network back. Restart the
machine.
