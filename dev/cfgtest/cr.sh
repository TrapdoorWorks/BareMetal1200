. "$(dirname "$0")/../env.sh"
h=$LB
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
grep -nE "h6/[a-z_0-9]+\.c.*(error|warning)|error:" $HOME/baremetal-qemu/build.log | head -8
export STICK=$HOME/pkstick.img
w="mouse_move 0 0"
bash $DEV/run-qemu.sh $h/rom-only.bin 45 c1 "sendkey f12
$w
$w
$w
sendkey tab
$w
$w
sendkey n
$w
sendkey a
sendkey b
sendkey c
$w
$w" >/dev/null
sh $DEV/build-local.sh >/dev/null 2>&1; echo build $?
