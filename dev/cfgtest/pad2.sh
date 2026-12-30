. "$(dirname "$0")/../env.sh"
h=$LB
export STICK=$HOME/ecmstick.img MTOOLS_SKIP_CHECK=1
cp $HOME/stbase.img $STICK
w="mouse_move 0 0"
bash $DEV/run-qemu.sh $h/rom-only.bin 50 pd "sendkey f12
$w
$w
sendkey ret
$w
$w
$w" >/dev/null
