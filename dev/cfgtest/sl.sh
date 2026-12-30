. "$(dirname "$0")/../env.sh"
h=$LB
export STICK=$HOME/ststick.img MTOOLS_SKIP_CHECK=1
cp $HOME/stbase.img $STICK
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
grep -nE "h6/[a-z_0-9]+\.c.*(error|warning)|error:" $HOME/baremetal-qemu/build.log | head -10
w="mouse_move 0 0"
# Settings, Sound: click near three quarters of the floppy click's track, drag the disk sounds' with the keys, OK
bash $DEV/run-qemu.sh $h/rom-only.bin 45 sl "sendkey f12
$w
$w
sendkey ret
$w
sendkey tab
sendkey tab
sendkey down
sendkey right
sendkey right
sendkey right
sendkey down
sendkey right
sendkey right
sendkey right
sendkey right
sendkey right
sendkey right
$w
$w" >/dev/null
