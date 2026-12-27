# padtest

Tests `h6/pad_h6.c` (gamepad and joystick decoding) and `h6/joy_h6.c` (the Amiga's two joystick ports), built and run on
a PC with gcc and the address and undefined-behaviour sanitisers. Pure PC-native: no QEMU, no target hardware.

Gamepads and joysticks are tested on a PC this way, not yet on a machine (see the root README).

## What it checks

`test.c` parses HID report descriptors written by hand from the HID specification (not captured from real pads) and
checks the buttons and axes decoded from sample reports against what is expected, for several shapes of descriptor:

- a generic pad with report IDs, padding, a hat switch and 12 buttons
- a "wide" pad with 16-bit signed axes, a four-usage d-pad, push/pop and a long item, no report IDs
- a two-player "twin adapter" descriptor using report IDs 1 and 2
- a plain mouse descriptor (expected to be rejected as a pad)
- an Xbox 360 pad, decoded by its own fixed-layout path (`pad_x360_report`)
- `JOYxDAT` encoding (`pad_joydat`), checked against how an Amiga program reads it
- CD32 pad reads through the full port protocol (`pad_cia`/`pad_potgo`/`pad_potgor`/`pad_fire`), for both ports
- `pad_map_device`, mapping two known THEGamepad and DualShock 4 vendor/product IDs to CD32 buttons
- a fuzzer that feeds `pad_parse` and `pad_report` random and corrupted descriptors and reports (300000 rounds by
  default), checking it never asserts, never reads out of bounds (caught by the sanitisers), and the decoded buttons
  stay within range

`joy.c` then checks `h6_joy_*` (the ports the two chips see): mouse vs. joystick port assignment, up to four pads
sharing a port, withholding a port, and CD32 protocol switching and reset, via `h6_joy_dat`, `h6_joy_fire` and
`h6_joy_potgor`.

## Running it

    padtest/run.sh [output folder [fuzz rounds]]

Builds `test.c` against `pad_h6.c` and runs it, then builds `joy.c` against `joy_h6.c` and `pad_h6.c` and runs that.
Needs gcc (or set `$CC`). Output goes to `/tmp/padtest` by default.
