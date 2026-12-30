. "$(dirname "$0")/../env.sh"
h=$LB
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
grep -nE "h6/[a-z_0-9]+\.c.*(error|warning)|error:" $HOME/baremetal-qemu/build.log | head -12
cp $HOME/cfgstick.img $HOME/swapstick.img
export STICK=$HOME/swapstick.img
w="mouse_move 0 0"
keys="sendkey f12
$w
$w
sendkey ret
$w
sendkey tab
sendkey down
sendkey down
sendkey down
sendkey ret
sendkey up
sendkey ret"
bash $DEV/run-qemu.sh $h/rom-only.bin 90 s1 "$keys
$w
$w" >/dev/null
bash $DEV/run-qemu.sh $h/rom-only.bin 130 s2 "$keys
sendkey down
sendkey down
sendkey ret
$w
sendkey esc
$w
$w
$w
$w
$w" >/dev/null
echo shots done
