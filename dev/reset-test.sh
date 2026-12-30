#!/bin/sh
. "$(dirname "$0")/env.sh"
h=$LB
sh $DEV/build-local.sh qemu > $HOME/stickqemu/build.out 2>&1 || { tail -30 $HOME/stickqemu/build.out; exit 1; }
grep -aE "(floppy|share|screen|chip|keys|start|rtg|ide)_h6\.[ch].*(error|warning)|ExecutionLoop.*error" $HOME/baremetal-qemu/build.log | head
export STICK=$HOME/stickqemu/stick.img
# the test disk, inserted with a restart
timeout 300 sh $DEV/run-qemu.sh $h/rom-only.bin 80 boot "sendkey f12
sendkey down
sendkey shift-ret
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0" > /dev/null 2>&1
# a plain Ctrl-Amiga-Amiga from Workbench, twice
w="mouse_move 0 0"
waits=$(for i in $(seq 25); do echo "$w"; done)
timeout 400 sh $DEV/run-qemu.sh $h/rom-only.bin 80 warm "sendkey ctrl-meta_l-meta_r
$waits
sendkey ctrl-meta_l-meta_r
$waits" > /dev/null 2>&1
for n in boot warm; do echo "== $n"; grep -aoE "\[H6\] (reset|hard|8 MB|graphics)[^[]*" $h/qemu/$n.serial; done
