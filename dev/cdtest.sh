#!/bin/sh
# CD0: in QEMU with the real Kickstart: Workbench 3.1 as a folder drive looks at one disc, the disc is changed on the
# settings screen, it looks at the other, and that is ejected. Needs amitools (xdftool), mtools, and $WB, a Workbench 3.1 floppy image.
# usage: cdtest.sh [seconds until the disc is changed]
. "$(dirname "$0")/env.sh"
PATH=$PATH:$HOME/.local/bin
w=$HOME/cdtest; rm -rf $w; mkdir -p $w/pics; cd $w
cat > make.c <<'C'
#include "disc.h"
static uint8_t image[DISC_SIZE];
int main(void)
{
    FILE *f;
    disc_make(image, DISC_ROCK, "DISC_ONE");
    f = fopen("One.iso", "wb"), fwrite(image, 1, DISC_SIZE, f), fclose(f);
    disc_make(image, DISC_JOLIET, "DISC_TWO");
    f = fopen("Two.iso", "wb"), fwrite(image, 1, DISC_SIZE, f), fclose(f);
    return 0;
}
C
gcc -I$BM/isotest make.c -o make && ./make
xdftool "$WB" unpack . > /dev/null
d=$(ls -d */ | grep -v pics | head -1)
cat > startup <<'S'
C:SetPatch QUIET
C:MakeDir RAM:T RAM:ENV RAM:Clipboards
C:Assign T: RAM:T
C:Assign ENV: RAM:ENV
C:Assign CLIPS: RAM:Clipboards
C:Assign LIBS: SYS:Libs
FailAt 30
Info >SYS:info1
List CD0: ALL >SYS:list1
Copy "CD0:Tools/Big file.dat" SYS:big1
C:LoadWB
C:Wait 5
CD DISC_ONE:Tools
Run >NIL: Execute SYS:S/After
EndCLI >NIL:
S
cat > After <<'S'
FailAt 30
Lab one
C:Assign >NIL: DISC_TWO: EXISTS
If WARN
  C:Wait 1
  Skip one BACK
EndIf
Info >SYS:info2
List DISC_TWO: ALL >SYS:list2
Copy "CD0:Tools/Big file.dat" SYS:big2
Lab two
C:Assign >NIL: DISC_TWO: EXISTS
If NOT WARN
  C:Wait 1
  Skip two BACK
EndIf
Info >SYS:info3
Echo >SYS:done "done"
Dir >SYS:old2
S
cp startup "$d/S/Startup-Sequence"; cp After "$d/S/After"
truncate -s 128M stick.img; mkfs.vfat -F 32 -s 1 stick.img > /dev/null
mmd -i stick.img ::baremetal ::baremetal/configs ::baremetal/roms ::baremetal/harddrives ::baremetal/cdroms
printf 'kickstart=roms/kick.rom\nharddrive=harddrives/Work\nfloppydrives=1\ncd=cdroms/One.iso\n' > cfg
printf 'config=Test\n' > def
mcopy -i stick.img cfg ::baremetal/configs/Test.cfg
mcopy -i stick.img def ::baremetal/configs/default.txt
mcopy -i stick.img "$KICK" ::baremetal/roms/kick.rom
mcopy -i stick.img One.iso Two.iso ::baremetal/cdroms
mv "$d" Work; mcopy -s -Q -i stick.img Work ::baremetal/harddrives
machine="-machine virt,highmem=off,virtualization=on -cpu cortex-a53 -smp 2 -m 512 -display none -device qemu-xhci,id=x -device usb-kbd,bus=x.0 -device usb-mouse,bus=x.0 -drive if=none,id=stick,format=raw,file=stick.img -device usb-storage,bus=x.0,drive=stick"
qemu-system-aarch64 $machine -machine dumpdtb=virt.dtb > /dev/null 2>&1
fdtput -t x virt.dtb /chosen linux,initrd-start 4a000000
fdtput -t x virt.dtb /chosen linux,initrd-end $(printf '%x' $((0x4a000000 + $(stat -c %s "$KICK"))))
shot() { echo "pmemsave 0x5fc00000 0x384000 \"$w/pics/$1.raw\""; sleep 1; }
keys() { for k in "$@"; do echo "sendkey $k"; sleep 0.6; done; }
{
    sleep ${1:-22}; shot 1-one
    keys f12; sleep 1; shot 2-menu
    keys ret tab down down down down down; shot 3-drives
    keys ret; shot 4-picker
    keys down ret down down down; shot 5-chosen
    keys ret; sleep 1; shot 6-saved
    keys esc; sleep 4; shot 7-two
    sleep 14; keys f12; sleep 1; keys ret tab down down down down down ret; shot 8-picker
    keys down ret; shot 9-none
    keys down down down ret esc; sleep 10; shot 10-end; echo quit
} | timeout 170 qemu-system-aarch64 $machine -dtb virt.dtb -kernel $LB/Emu68-qemu.img \
    -device loader,file="$KICK",addr=0x4a000000,force-raw=on -serial file:serial -monitor stdio \
    -device loader,addr=0x5e000000,data=0x10001,data-len=4 -device loader,addr=0x5e000004,data=0x5fc00000,data-len=4 > monitor 2>&1
python3 - pics/*.raw <<'PY'
import sys, zlib, struct
def chunk(t, b): return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
for p in sys.argv[1:]:
    d = open(p, 'rb').read()
    rows = b''.join(b'\0' + bytes(c for o in range(y * 5120, y * 5120 + 5120, 4) for c in d[o:o+3][::-1]) for y in range(720))
    open(p[:-3] + 'png', 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 1280, 720, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))
PY
grep -aE "\[H6\]" serial | tail -30
mdir -i stick.img -b ::baremetal/harddrives/Work | grep -E '1$|2$|done'
for f in info1 list1 info2 list2 info3 old2; do echo "--- $f"; mtype -i stick.img ::baremetal/harddrives/Work/$f | head -${LINES_MOST:-22}; done
dd if=One.iso of=big bs=2048 skip=61 count=25 2>/dev/null; truncate -s 50000 big
for f in big1 big2; do mcopy -o -i stick.img ::baremetal/harddrives/Work/$f . && cmp $f big && echo "$f is right"; done
