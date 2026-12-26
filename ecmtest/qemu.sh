#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test the Ethernet adapter in QEMU (usb-net is a CDC-ECM adapter, offered as its second configuration like the
# RTL8153's). Needs aarch64-linux-gnu-gcc and qemu-system-aarch64.    usage: ecmtest/qemu.sh [output folder]
# HUB=1 puts everything behind a hub. CC picks the compiler.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-/tmp/ecmtest}
mkdir -p "$out"
${CC:-aarch64-linux-gnu-gcc} -mbig-endian -mgeneral-regs-only -mstrict-align -ffreestanding -nostdlib -static -O2 \
    -Wall -Wextra -I"$here" -I"$here/../h6" -Wl,-Ttext=0x40080000 -Wl,--build-id=none \
    "$here/start.S" "$here/qemu.c" "$here/../h6/pad_h6.c" -o "$out/ecmtest.elf"
rm -f "$out/serial.txt" "$out/net.pcap"
dd if=/dev/urandom of="$out/stick.img" bs=1M count=8 2>/dev/null
usb="-device qemu-xhci,id=x"
if [ -n "$HUB" ]; then
    usb="$usb -device usb-hub,bus=x.0,port=1 -device usb-kbd,bus=x.0,port=1.1 -device usb-net,netdev=n,bus=x.0,port=1.2"
    usb="$usb -device usb-storage,bus=x.0,port=1.3,drive=s"
else
    usb="$usb -device usb-kbd,bus=x.0 -device usb-net,netdev=n,bus=x.0 -device usb-storage,bus=x.0,drive=s"
fi
{
    i=0
    while [ $i -lt 120 ] && ! grep -q 'PASSED\|FAILED' "$out/serial.txt" 2>/dev/null; do sleep 1; i=$((i + 1)); done
    echo quit
} | timeout 150 qemu-system-aarch64 -machine virt,highmem=off -cpu cortex-a53 -m 256 -display none \
    -kernel "$out/ecmtest.elf" -serial "file:$out/serial.txt" -monitor stdio \
    -drive if=none,id=s,format=raw,file="$out/stick.img" -netdev user,id=n \
    -object filter-dump,id=f,netdev=n,file="$out/net.pcap" $usb > "$out/monitor.txt" 2>&1 || true
cat "$out/serial.txt"
grep -q PASSED "$out/serial.txt"
