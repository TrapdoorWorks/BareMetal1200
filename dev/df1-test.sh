#!/bin/sh
. "$(dirname "$0")/env.sh"
h=$LB
sh $DEV/build-local.sh qemu > $HOME/stickqemu/build.out 2>&1 || { tail -30 $HOME/stickqemu/build.out; exit 1; }
grep -aE "(floppy|chip)_h6\.[ch].*(error|warning)|disk\.c.*error" $HOME/baremetal-qemu/build.log | head
export STICK=$HOME/stickqemu/stick.img
m=$(for i in $(seq 12); do echo "mouse_move 0 0"; done)
# Workbench into DF0, then the test disk into DF1, then look at the list
timeout 300 sh $DEV/run-qemu.sh $h/rom-only.bin 70 two "sendkey f12
sendkey down
sendkey down
sendkey ret
sendkey f12
sendkey right
sendkey up
sendkey ret
$m" > /dev/null 2>&1
timeout 300 sh $DEV/run-qemu.sh $h/rom-only.bin 70 list "sendkey f12
sendkey down
sendkey down
sendkey ret
sendkey f12
sendkey right" > /dev/null 2>&1
ls $h/qemu/two.png $h/qemu/list.png
