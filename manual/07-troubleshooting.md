# Troubleshooting

## "It did not start. Is the machine in FEL mode?"

`start.cmd` could not talk to the machine over USB. Check that THE A1200 is actually in FEL mode (see Getting
started), that the USB cable is a data cable (not a charge-only one), and that nothing else on the PC is holding the
USB device (another `sunxi-fel` or driver tool running at the same time).

## Nothing shows on the HDMI display

Make sure HDMI is connected **before** entering FEL mode. The boot loader does not detect a display being plugged in
after it has already started (no hot-plug/EDID support), so a cable connected after the machine is already running
won't bring up a picture until you start over.

## The on-screen menu doesn't open / the Stop button looks wrong / buttons seem greyed out for no reason

Most Settings-menu actions need the USB stick present and successfully read; if a button is greyed out, read its
on-screen message first — it says what's missing (commonly, "plug in USB"). If the stick genuinely is in and a button
still behaves oddly, that may be a real issue worth reporting upstream, with as much detail (what was plugged in,
what configuration, what you expected) as you can give.

## The network comes up but an Amiga can't reach anything, or the adapter never gets an address after a replug

See Networking — unplugging/replugging a USB Ethernet adapter, or its cable, reliably losing the network connection
is a known, unfixed issue. Restarting the machine (power cycle) is the current workaround.

## A configuration with no Kickstart set won't start

This is intentional, not a bug: a Kickstart is required to actually run a configuration (Start, or choosing it from
the menu), but not to save, create, or otherwise edit one. Add a Kickstart to the configuration under Settings...,
System tab, then Start will work.

## Closing Settings without saving

Closing the Settings dialog without pressing OK/Save discards whatever you changed in it — this is deliberate, not a
bug, so that trying out a setting and backing out is always safe. To keep a change, use OK/Save (and then Start, or
Make default, to actually apply it to the running or next-booted Amiga).

## Getting the machine back to normal

Unplugging THE A1200's power always returns it to its normal boot (whatever is on the internal NAND — ordinarily
Trapdoor Linux running Amiberry), since nothing in this release writes to the NAND. There is no "undo" needed beyond
that: a FEL session that goes wrong, or a machine that hangs, is solved by a power cycle.
