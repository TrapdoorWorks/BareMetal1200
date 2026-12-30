. "$(dirname "$0")/../env.sh"
h=$LB
export STICK=$HOME/ecmstick.img MTOOLS_SKIP_CHECK=1
cp $HOME/stbase.img $STICK
w="mouse_move 0 0"
bash $DEV/run-qemu-net.sh $h/rom-only.bin 55 nt "sendkey f12
$w
$w
sendkey tab
sendkey tab
$w
$w" >/dev/null
