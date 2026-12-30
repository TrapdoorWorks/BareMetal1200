. "$(dirname "$0")/../env.sh"
h=$LB
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
grep -nE "h6/[a-z_0-9]+\.c.*(error|warning)|error:" $HOME/baremetal-qemu/build.log | head -12
cp $HOME/cfgstick.img $HOME/nonestick.img
export STICK=$HOME/nonestick.img MTOOLS_SKIP_CHECK=1
off=0; mdir -i $STICK ::/baremetal >/dev/null 2>&1 || off=1048576
mdel -i $STICK@@$off "::/baremetal/configs/*.cfg" ::/baremetal/configs/default.txt
w="mouse_move 0 0"
bash $DEV/run-qemu.sh $h/rom-only.bin 90 e1 "sendkey f12
$w
$w
sendkey right
$w
$w" >/dev/null
echo shots done
