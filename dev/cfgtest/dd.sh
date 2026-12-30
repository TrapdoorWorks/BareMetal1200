. "$(dirname "$0")/../env.sh"
h=$LB
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
grep -nE "h6/[a-z_0-9]+\.c.*(error|warning)|error:" $HOME/baremetal-qemu/build.log | head -12
export STICK=$HOME/cfgstick.img
w="mouse_move 0 0"
# the screen, then the Drives tab with the hard drive's list down
bash $DEV/run-qemu.sh $h/rom-only.bin 100 md1 "sendkey f12
$w
sendkey tab
sendkey tab
$w
$w
$w" >/dev/null
bash $DEV/run-qemu.sh $h/rom-only.bin 100 md2 "sendkey f12
$w
sendkey tab
sendkey tab
$w
sendkey tab
sendkey right
sendkey ret
$w
$w
$w" >/dev/null
echo shots done
