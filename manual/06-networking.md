# Networking

Plugging a USB Ethernet adapter into THE A1200 brings networking up for the running Amiga automatically: an address
by DHCP, name lookup, and the clock set from NTP at boot. No network setup is exposed beyond the per-configuration
on/off switch described below — there is no way yet to use a static address or choose a different time server.

## bsdsocket.library

Amiga programs that use `bsdsocket.library` (the standard BSD-style sockets API on the Amiga) can use the network.
This has been tested against `bsdsocktest`, a third-party compliance test, on real hardware, scoring 113 out of 125:
core functionality — opening sockets, sending and receiving, `select()`, DNS lookups, data transfer, and TCP/UDP
throughput — all pass. The handful of failures are narrow edge cases unlikely to affect ordinary programs: raw ICMP
sockets, the exact byte sizes reported for socket buffers, `sendmsg()`/`recvmsg()` (most software uses `send()`/
`recv()` instead), out-of-band (urgent) data delivery, and a couple of quirks specific to AmiTCP's own extensions.

## Turning it off

A configuration's Network tab (see Configuration) has an on/off toggle (the `network` key in its `.cfg` file,
`network=on` by default). Turning it off stops that configuration's Amiga from being offered `bsdsocket.library` at
all, while leaving the adapter itself running at the machine level (DHCP, NTP) for any other configuration. There is
no way yet to give one configuration a different network setup (address, DNS, time server) from another — only
whether `bsdsocket.library` is offered or not.

## What is a known issue

Unplugging and replugging a USB Ethernet adapter, or pulling and reinserting its cable, does not reliably bring the
network back up — the machine may show a link but never get an address again until it is restarted. This has not
been fixed yet.
