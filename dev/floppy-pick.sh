#!/bin/sh
. "$(dirname "$0")/env.sh"
h=$LB
STICK=$HOME/stickqemu/stick.img timeout 300 sh $DEV/run-qemu.sh $h/rom-only.bin 80 pick "sendkey f12
sendkey down
sendkey down
sendkey ret
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0
mouse_move 0 0" > /dev/null 2>&1
grep -aoE "disk: [^[]*|\[H6\] [^[]*disk[^[]*" $h/qemu/pick.serial
