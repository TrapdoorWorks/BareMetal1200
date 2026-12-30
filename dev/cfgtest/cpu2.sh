. "$(dirname "$0")/../env.sh"
h=$LB
export MTOOLS_SKIP_CHECK=1
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
S=$HOME/cpustick.img; cp $HOME/stbase.img $S
w="mouse_move 0 0"
STICK=$S timeout 250 bash $DEV/run-qemu.sh $h/rom-only.bin 45 cp "sendkey f12
$w
$w
sendkey ret
$w
$w" >/dev/null
sh $DEV/build-local.sh >/dev/null 2>&1; echo build $?
