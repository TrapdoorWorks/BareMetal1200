#!/bin/sh
# A folder as Device 0 (and a .vhd or .hdf as Device 1, or the reverse) booted in QEMU with the real Kickstart.
# usage: folderdrive.sh <device0> <device1 or ""> <name>
. "$(dirname "$0")/env.sh"
here=$LB
w=$HOME/fd; rm -rf $w; mkdir -p $w; cd $w
truncate -s 128M stick.img; mkfs.vfat -F 32 -s 1 stick.img >/dev/null
mmd -i stick.img ::baremetal
for d in configs roms harddrives harddrives/Work harddrives/Work/S; do mmd -i stick.img "::baremetal/$d"; done
printf 'kickstart=roms/kick.rom\nfastmem=0\nharddrive=%s\nharddrive1=%s\n' "$1" "$2" > cfg
printf 'config=Test\n' > def
printf 'echo >SYS:booted "hello from the Amiga"\necho >SYS:second "more"\n' > seq
truncate -s 4M Other.hdf
mcopy -i stick.img cfg ::baremetal/configs/Test.cfg
mcopy -i stick.img def ::baremetal/configs/default.txt
mcopy -i stick.img $here/rom-only.bin ::baremetal/roms/kick.rom
mcopy -i stick.img seq ::baremetal/harddrives/Work/S/Startup-Sequence
mcopy -i stick.img Other.hdf ::baremetal/harddrives/Other.hdf
STICK=$w/stick.img sh $DEV/run-qemu.sh $here/rom-only.bin 40 "$3" > run.log 2>&1
grep -E "H6\]|rror" $here/qemu/$3.serial | head -20
echo "--- the folder afterwards"
mdir -i stick.img -/ ::baremetal/harddrives/Work | grep -vi "^ Volume\|^$"
mtype -i stick.img ::baremetal/harddrives/Work/booted
