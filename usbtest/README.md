# usbtest

Tests `h6/usb_h6.c` — the USB host driver for mouse and keyboard, including a hub — in QEMU, not as a plain PC-native
test. This is the test the root README refers to: mouse and keyboard work on a machine as of 2026-12-24, driven by
this same driver.

## What it does

Unlike the other test harnesses here, this one does not link `usb_h6.c` into a PC program. It cross-compiles a tiny
freestanding AArch64 big-endian kernel (`start.S` + `main.c`) that calls `usb_h6_init`/`usb_h6_poll` directly, and
boots that kernel under QEMU's `virt` machine with an emulated xHCI controller, a USB hub, and emulated USB keyboard
and mouse devices attached to it. `main.c` scans PCI config space for the xHCI controller (class `0c0330`), enables
it, and polls the driver in a loop, printing each mouse move/button, pad state and keyboard report line to the
virtual serial port. `support.h` and `start.S` provide only what `usb_h6.c` needs from Emu68's own support code
(little-endian MMIO accessors, stack setup, big-endian mode) so the driver runs unmodified, as it will under Emu68.

`run.sh` then drives QEMU's monitor to move the mouse, click a button and send a keystroke, with a `timeout 30`
safety net, and prints the serial output it captured — a mouse move, a button press and release, and a keypress —
as a manual-inspection smoke test rather than automated pass/fail checks.

## Running it

    usbtest/run.sh [output folder]

Needs `aarch64-linux-gnu-gcc` and `qemu-system-aarch64`. Builds the kernel, boots it in QEMU with synthetic USB
input, and prints what the driver reported on the serial port. Output goes to `/tmp/usbtest` by default.
