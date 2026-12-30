#!/bin/sh
# put two disks on QEMU's test stick, build, and open the disk list
. "$(dirname "$0")/env.sh"
h=$LB
cd $HOME/stickqemu
i=stick.img
mmd -D s -i $i ::/baremetal/floppies 2>&1
echo "mmd $?"
mcopy -o -i $i $WB ::/baremetal/floppies/Workbench.adf 2>&1
echo "copy $?"
mcopy -o -i $i $h/testdisk.adf "::/baremetal/floppies/Our test disk.adf" 2>&1
echo "copy $?"
mdir -i $i ::/baremetal/floppies 2>&1
sh $DEV/build-local.sh qemu > build.out 2>&1
echo "build $?"
tail -3 build.out
STICK=$PWD/$i timeout 300 sh $DEV/run-qemu.sh $h/rom-only.bin 80 menu "sendkey f12" > /dev/null 2>&1
ls -l $h/qemu/menu.png $h/Emu68-qemu.img
grep -c "Disk for DF0" $h/Emu68-qemu.img
