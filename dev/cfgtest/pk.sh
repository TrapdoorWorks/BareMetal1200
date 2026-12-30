. "$(dirname "$0")/../env.sh"
h=$LB
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
export STICK=$HOME/pkstick.img MTOOLS_SKIP_CHECK=1
cp $HOME/hfstick.img $STICK
w="mouse_move 0 0"
bash $DEV/run-qemu.sh $h/rom-only.bin 45 k1 "sendkey f12
$w
$w
$w
sendkey ret
$w
$w
sendkey tab
sendkey ret
$w
$w" >/dev/null
sh $DEV/build-local.sh >/dev/null 2>&1; echo build $?
