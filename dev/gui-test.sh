#!/bin/sh
. "$(dirname "$0")/env.sh"
h=$LB
sh $DEV/build-local.sh qemu > $HOME/stickqemu/build.out 2>&1 || { tail -30 $HOME/stickqemu/build.out; exit 1; }
grep -aE "(floppy|chip|screen)_h6\.[ch].*(error|warning)" $HOME/baremetal-qemu/build.log | head
export STICK=$HOME/stickqemu/stick.img
left=$(for i in 1 2 3; do echo "mouse_move -109 -57"; done)
click="mouse_button 1
mouse_button 0"
wait=$(for i in $(seq 25); do echo "mouse_move 0 0"; done)
# open the popup, click DF1, and leave the pointer over the list
timeout 500 sh $DEV/run-qemu.sh $h/rom-only.bin 75 gui1 "sendkey f12
$left
$click
mouse_move 44 42
mouse_move 44 42" > /dev/null 2>&1
# the same, then click the third disk twice: it goes into DF1 and the popup stays
timeout 500 sh $DEV/run-qemu.sh $h/rom-only.bin 75 gui2 "sendkey f12
$left
$click
mouse_move 44 42
mouse_move 44 42
$click
$click
$wait" > /dev/null 2>&1
# the machine page, then closed again: nothing of the popup is left
timeout 500 sh $DEV/run-qemu.sh $h/rom-only.bin 75 gui3 "sendkey f12
sendkey tab
mouse_move 0 0" > /dev/null 2>&1
timeout 500 sh $DEV/run-qemu.sh $h/rom-only.bin 75 gui4 "sendkey f12
mouse_move 0 0
sendkey esc
$wait" > /dev/null 2>&1
ls $h/qemu/gui*.png
