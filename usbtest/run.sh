#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/usb_h6.c in QEMU: a hub with a keyboard and a mouse; moves the mouse, clicks and types. Needs
# aarch64-linux-gnu-gcc and qemu-system-aarch64.    usage: usbtest/run.sh [output folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-/tmp/usbtest}
mkdir -p "$out"
aarch64-linux-gnu-gcc -mbig-endian -mgeneral-regs-only -mstrict-align -ffreestanding -nostdlib -static -O2 -Wall -Wextra \
    -I"$here" -I"$here/../h6" -Wl,-Ttext=0x40080000 -Wl,--build-id=none \
    "$here/start.S" "$here/main.c" "$here/../h6/usb_h6.c" "$here/../h6/ecm_h6.c" "$here/../h6/pad_h6.c" -o "$out/usbtest.elf"
rm -f "$out/serial.txt"
{
    sleep 6
    echo "mouse_move 5 -3"; sleep 1
    echo "mouse_button 1"; sleep 1
    echo "mouse_button 0"; sleep 1
    echo "sendkey a"; sleep 1
    echo quit
} | timeout 30 qemu-system-aarch64 -machine virt,highmem=off -cpu cortex-a53 -m 256 -display none \
    -kernel "$out/usbtest.elf" -serial "file:$out/serial.txt" -monitor stdio \
    -device qemu-xhci,id=x -device usb-hub,bus=x.0,port=1 \
    -device usb-kbd,bus=x.0,port=1.2 -device usb-mouse,bus=x.0,port=1.3 > "$out/monitor.txt" 2>&1 || true
cat "$out/serial.txt"
