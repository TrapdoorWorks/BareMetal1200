#!/bin/sh
. "$(dirname "$0")/env.sh"
h=$LB
g="/mnt/c/Users/Public/Documents/Amiga Files/WinUAE/Disks/Games"
mcopy -o -i $HOME/stickqemu/stick.img "$g/Defender of the Crown_1 of 2.adf" "::/baremetal/floppies/Defender 1.adf" || exit 1
grep -aE "(floppy|chip)_h6\.[ch].*(error|warning)" $HOME/baremetal-qemu/build.log | head
export STICK=$HOME/stickqemu/stick.img
w=$(for i in $(seq 45); do echo "mouse_move 0 0"; done)
for t in title:45 later:55; do
n=${t%:*}
[ $n = later ] && more=$(for i in $(seq 50); do echo "mouse_move 0 0"; done) || more=
timeout 500 sh $DEV/run-qemu.sh $h/rom-only.bin 90 $n "sendkey f12
sendkey down
sendkey shift-ret
$w
$more" > /dev/null 2>&1
done
ls $h/qemu/title.png $h/qemu/later.png
