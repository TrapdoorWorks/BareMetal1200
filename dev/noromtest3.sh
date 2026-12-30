#!/bin/sh
. "$(dirname "$0")/env.sh"
here=$LB
out=$here/qemu
mkdir -p $out
rm -f $out/norom3.serial $out/norom3.raw
machine="-machine virt,highmem=off,virtualization=on -cpu cortex-a53 -smp 2 -m 512 -display none -device qemu-xhci,id=x -device usb-kbd,bus=x.0 -device usb-mouse,bus=x.0"
[ -n "$STICK" ] && machine="$machine -drive if=none,id=stick,format=raw,file=$STICK -device usb-storage,bus=x.0,drive=stick"
qemu-system-aarch64 $machine -machine dumpdtb=$out/virt.dtb > /dev/null 2>&1
{
    sleep 4
    echo sendkey f12
    sleep 2
    echo "pmemsave 0x5fc00000 0x384000 \"$out/norom3.raw\""
    sleep 2
    echo quit
} | timeout 30 qemu-system-aarch64 $machine -dtb $out/virt.dtb \
    -kernel $here/Emu68-qemu.img -serial file:$out/norom3.serial -monitor stdio \
    -device loader,addr=0x5e000000,data=0x10001,data-len=4 -device loader,addr=0x5e000004,data=0x5fc00000,data-len=4 > $out/norom3.monitor 2>&1
python3 - $out/norom3 <<'PY'
import sys, zlib, struct
p = sys.argv[1]
d = open(p + '.raw', 'rb').read()
rows = b''.join(b'\0' + b''.join(d[o:o+3][::-1] for o in range(y * 5120, y * 5120 + 5120, 8)) for y in range(0, 720, 2))
def chunk(t, b): return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
open(p + '.png', 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 640, 360, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))
PY
