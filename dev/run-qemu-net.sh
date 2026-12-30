#!/bin/sh
# Boot Emu68-qemu.img in QEMU with a rom.bin, and save the picture and the messages.
# usage: run-qemu.sh <rom.bin> <seconds> <out name> [monitor commands, one per line, run before the dump]
. "$(dirname "$0")/env.sh"
here=$LB
out=$here/qemu
mkdir -p $out
rm -f $out/$3.serial $out/$3.raw
machine="-machine virt,highmem=off,virtualization=on -cpu cortex-a53 -smp 2 -m 512 -display none -device qemu-xhci,id=x -device usb-kbd,bus=x.0 -device usb-mouse,bus=x.0 -netdev user,id=n -device usb-net,netdev=n,bus=x.0"
# STICK=<image> plugs it in as a USB stick
[ -n "$STICK" ] && machine="$machine -drive if=none,id=stick,format=raw,file=$STICK -device usb-storage,bus=x.0,drive=stick"
# Emu68 reads the initrd's place as one 32-bit cell each, where QEMU writes two: give it a tree of our own
qemu-system-aarch64 $machine -machine dumpdtb=$out/virt.dtb > /dev/null 2>&1
start=$((0x4a000000))
fdtput -t x $out/virt.dtb /chosen linux,initrd-start $(printf '%x' $start)
fdtput -t x $out/virt.dtb /chosen linux,initrd-end $(printf '%x' $((start + $(stat -c %s "$1"))))
{
    sleep $2
    [ -n "$4" ] && printf '%s\n' "$4" | while read -r c; do if [ "$c" = dbl ]; then echo sendkey f12; sleep 0.3; echo sendkey f12; else echo "$c"; fi; sleep 1; done
    echo "pmemsave 0x5fc00000 0x384000 \"$out/$3.raw\""
    sleep 2
    echo quit
} | timeout $(($2 + 160)) qemu-system-aarch64 $machine -dtb $out/virt.dtb \
    -kernel $here/Emu68-qemu.img -device loader,file="$1",addr=0x4a000000,force-raw=on -serial file:$out/$3.serial -monitor stdio \
    -device loader,addr=0x5e000000,data=0x10001,data-len=4 -device loader,addr=0x5e000004,data=0x5fc00000,data-len=4 > $out/$3.monitor 2>&1
python3 - $out/$3 <<'PY'
import sys, zlib, struct
p = sys.argv[1]
d = open(p + '.raw', 'rb').read()
rows = b''.join(b'\0' + b''.join(d[o:o+3][::-1] for o in range(y * 5120, y * 5120 + 5120, 8)) for y in range(0, 720, 2))
def chunk(t, b): return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
open(p + '.png', 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 640, 360, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))
PY
tail -20 $out/$3.serial
