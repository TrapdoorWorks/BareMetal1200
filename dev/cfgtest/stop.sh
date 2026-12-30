. "$(dirname "$0")/../env.sh"
h=$LB
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
grep -nE "h6/[a-z_0-9]+\.c.*(error|warning)|error:" $HOME/baremetal-qemu/build.log | head -12
cp $HOME/cfgstick.img $HOME/stopstick.img
export STICK=$HOME/stopstick.img
w="mouse_move 0 0"
open="sendkey f12
$w
$w"
run() { bash $DEV/run-qemu.sh $h/rom-only.bin $1 $2 "$3" >/dev/null; grep -ao "\[H6\] \(reset\|started\|configuration[^\[]*\)" $h/qemu/$2.serial | tail -6; echo == $2; }
# stop
run 100 t1 "$open
sendkey right
sendkey down
sendkey ret
$w
$w
$w"
# stop, then start again
run 140 t2 "$open
sendkey right
sendkey down
sendkey ret
$w
$w
sendkey up
sendkey ret
$w
$w
$w
$w
$w
$w"
# clear the default
run 100 t3 "$open
sendkey right
sendkey down
sendkey down
sendkey down
sendkey ret
$w
$w"
# power on with no default: the menu is there by itself
run 90 t4 "$w
$w"
# and start one from it
run 140 t5 "$w
sendkey down
$w
sendkey right
sendkey ret
$w
$w
$w
$w
$w
$w"
echo shots done
