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
    "$here/start.S" "$here/main.c" "$here/../h6/usb_h6.c" "$here/../h6/ehci_h6.c" "$here/../h6/ohci_h6.c" "$here/../h6/queue_h6.c" "$here/../h6/kept_h6.c" "$here/../h6/perf_h6.c" "$here/../h6/ecm_h6.c" "$here/../h6/pad_h6.c" -o "$out/usbtest.elf"
rm -f "$out/serial.txt"
{
    sleep 6
    echo "mouse_move 5 -3"; sleep 1
    echo "mouse_button 1"; sleep 1
    echo "mouse_button 0"; sleep 1
    echo "mouse_move 0 0 1"; sleep 1
    echo "mouse_move 2 0 -1"; sleep 1
    echo "sendkey a"; sleep 1
    echo quit
} | timeout 30 qemu-system-aarch64 -machine virt,highmem=off -cpu cortex-a53 -m 256 -display none \
    -kernel "$out/usbtest.elf" -serial "file:$out/serial.txt" -monitor stdio \
    -device qemu-xhci,id=x -device usb-hub,bus=x.0,port=1 \
    -device usb-kbd,bus=x.0,port=1.2 -device usb-mouse,bus=x.0,port=1.3 > "$out/monitor.txt" 2>&1 || true
cat "$out/serial.txt"

# a stick whose transfers fail now and then, in an EHCI socket and on the xHCI controller: nothing is to be lost
aarch64-linux-gnu-gcc -DUSB_FAULTS -mbig-endian -mgeneral-regs-only -mstrict-align -ffreestanding -nostdlib -static -O2 -Wall -Wextra \
    -I"$here" -I"$here/../h6" -Wl,-Ttext=0x40080000 -Wl,--build-id=none \
    "$here/start.S" "$here/main.c" "$here/../h6/usb_h6.c" "$here/../h6/ehci_h6.c" "$here/../h6/ohci_h6.c" "$here/../h6/queue_h6.c" "$here/../h6/kept_h6.c" "$here/../h6/perf_h6.c" "$here/../h6/ecm_h6.c" "$here/../h6/pad_h6.c" -o "$out/faults.elf"
faults() { # name, the stick's bus
    truncate -s 64M "$out/faults-$1.img"
    rm -f "$out/faults-$1.txt"
    { sleep 25; echo quit; } | timeout -s KILL 40 qemu-system-aarch64 -machine virt,highmem=off -cpu cortex-a53 -m 256 \
        -display none -kernel "$out/faults.elf" -serial "file:$out/faults-$1.txt" -monitor stdio \
        -drive "if=none,id=d,format=raw,file=$out/faults-$1.img" -device qemu-xhci,id=x -device usb-ehci,id=e \
        -device usb-storage,bus=$2.0,port=1,drive=d > "$out/monitor-$1.txt" 2>&1 || true
}
faults ehci e & faults xhci x & wait
for bus in ehci xhci; do
    echo "--- failing transfers, $bus"
    sed 's/[0-9a-f]\{8\}/N/g; s/ [0-9]* bytes/ N bytes/' "$out/faults-$bus.txt" | sort | uniq -c | sort -rn | head -20
    if ! grep -q "sectors, 0 bad" "$out/faults-$bus.txt" || grep -q "stopped answering\|stick gone" "$out/faults-$bus.txt"; then
        echo "the stick was lost or its data wrong"
        exit 1
    fi
done

# the EHCI sockets: a stick and a mouse on QEMU's usb-ehci, then both pulled out and put back
truncate -s 64M "$out/stick.img"
rm -f "$out/ehci.txt"
{
    sleep 8
    echo "mouse_move 7 2"; sleep 1
    echo "device_del m"; sleep 1
    echo "device_del s"; sleep 2
    echo "device_add usb-mouse,bus=e.0,port=2,id=m"; sleep 3
    echo "mouse_move -4 4"; sleep 1
    echo "device_add usb-storage,bus=e.0,port=1,drive=d,id=s"; sleep 8
    echo quit
} | timeout -s KILL 60 qemu-system-aarch64 -machine virt,highmem=off -cpu cortex-a53 -m 256 -display none \
    -kernel "$out/usbtest.elf" -serial "file:$out/ehci.txt" -monitor stdio \
    -blockdev "driver=file,node-name=d,filename=$out/stick.img" \
    -accel tcg,thread=single -device qemu-xhci,id=x -device usb-ehci,id=e \
    -device usb-storage,bus=e.0,port=1,drive=d,id=s -device usb-mouse,bus=e.0,port=2,id=m > "$out/monitor2.txt" 2>&1 || true
echo "--- EHCI"
cat "$out/ehci.txt"

# slower devices straight in an EHCI socket: handed to the OHCI companion; pulled out and put back
rm -f "$out/ohci.txt"
{
    sleep 9
    echo "mouse_move 6 -2"; sleep 1
    echo "sendkey b"; sleep 1
    echo "device_del m"; sleep 2
    echo "device_add usb-mouse,bus=e.0,port=2,id=m,usb_version=1"; sleep 3
    echo "mouse_move -3 5"; sleep 1
    echo quit
} | timeout -s KILL 60 qemu-system-aarch64 -machine virt,highmem=off -cpu cortex-a53 -m 256 -display none \
    -accel tcg,thread=single -kernel "$out/usbtest.elf" -serial "file:$out/ohci.txt" -monitor stdio \
    -blockdev "driver=file,node-name=d,filename=$out/stick.img" \
    -device qemu-xhci,id=x -device ich9-usb-ehci1,id=e -device pci-ohci,masterbus=e.0,firstport=0,num-ports=3 \
    -device usb-storage,bus=e.0,port=1,drive=d,id=s -device usb-mouse,bus=e.0,port=2,id=m,usb_version=1 \
    -device usb-kbd,bus=e.0,port=3,id=k,usb_version=1 > "$out/monitor3.txt" 2>&1 || true
echo "--- OHCI"
cat "$out/ohci.txt"
grep -a "^Error\|qemu-system" "$out/monitor3.txt" || true
