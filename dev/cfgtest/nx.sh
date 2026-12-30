. "$(dirname "$0")/../env.sh"
h=$LB
export STICK=$HOME/ststick.img MTOOLS_SKIP_CHECK=1
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
w="mouse_move 0 0"
run() { n=$1; cp $HOME/stbase.img $STICK; bash $DEV/run-qemu.sh $h/rom-only.bin 45 $n "$2" >/dev/null; echo == $n; mtype -i $STICK ::/baremetal/configs/test.cfg | grep -E '^(df0|floppyclick|hardsound)'; }
run x1 "sendkey f12
$w
$w
$w
mouse_move 238 82
$w
mouse_button 1
mouse_button 0
$w
$w
$w"
run x2 "dbl
$w
$w
$w
sendkey down
sendkey ret
$w
$w
$w"
fsck.fat -n $STICK | tail -1
sh $DEV/build-local.sh >/dev/null 2>&1; echo build $?
