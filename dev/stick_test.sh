#!/bin/sh
. "$(dirname "$0")/env.sh"
set -e
here=$LB
out=$here/qemu
name=stickhot
rm -f $out/$name.serial $out/$name.raw
machine="-machine virt,highmem=off,virtualization=on -cpu cortex-a53 -smp 2 -m 512 -display none -device qemu-xhci,id=x -device usb-kbd,bus=x.0 -device usb-mouse,bus=x.0"
machine="$machine -drive if=none,id=stick,format=raw,file=$HOME/atkstick.img -device usb-storage,id=stickdev,bus=x.0,drive=stick"
qemu-system-aarch64 $machine -machine dumpdtb=$out/virt.dtb > /dev/null 2>&1
start=$((0x4a000000))
fdtput -t x $out/virt.dtb /chosen linux,initrd-start $(printf '%x' $start)
fdtput -t x $out/virt.dtb /chosen linux,initrd-end $(printf '%x' $((start + $(stat -c %s "$here/rom-only.bin"))))
{
    sleep 30
    echo sendkey f12
    sleep 1
    echo "pmemsave 0x5fc00000 0x384000 \"$out/${name}_before.raw\""
    sleep 1
    echo "device_del stickdev"
    sleep 1
    echo sendkey tab
    sleep 1
    echo "pmemsave 0x5fc00000 0x384000 \"$out/${name}_pulled.raw\""
    sleep 1
    echo "device_add usb-storage,id=stickdev,bus=x.0,drive=stick"
    sleep 2
    echo sendkey tab
    sleep 1
    echo "pmemsave 0x5fc00000 0x384000 \"$out/${name}_backin.raw\""
    sleep 2
    echo quit
} | timeout 90 qemu-system-aarch64 $machine -dtb $out/virt.dtb \
    -kernel $here/Emu68-qemu.img -device loader,file="$here/rom-only.bin",addr=0x4a000000,force-raw=on -serial file:$out/$name.serial -monitor stdio \
    -device loader,addr=0x5e000000,data=0x10001,data-len=4 -device loader,addr=0x5e000004,data=0x5fc00000,data-len=4 > $out/$name.monitor 2>&1
for stage in before pulled backin; do
python3 - $out/${name}_$stage <<'PY'
import sys, zlib, struct
p = sys.argv[1]
d = open(p + '.raw', 'rb').read()
rows = b''.join(b'\0' + b''.join(d[o:o+3][::-1] for o in range(y * 5120, y * 5120 + 5120, 8)) for y in range(0, 720, 2))
def chunk(t, b): return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
open(p + '.png', 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 640, 360, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))
PY
done
echo done
