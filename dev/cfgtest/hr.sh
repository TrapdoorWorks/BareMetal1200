. "$(dirname "$0")/../env.sh"
h=$LB
export STICK=$HOME/ststick.img MTOOLS_SKIP_CHECK=1
cp $HOME/stbase.img $STICK
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
grep -nE "h6/[a-z_0-9]+\.c.*(error|warning)|error:" $HOME/baremetal-qemu/build.log | head -10
w="mouse_move 0 0"
bash $DEV/run-qemu.sh $h/rom-only.bin 45 hr "sendkey f12
$w
$w
sendkey tab
sendkey tab
$w
$w" >/dev/null
sh $DEV/build-local.sh >/dev/null 2>&1; echo build $?
