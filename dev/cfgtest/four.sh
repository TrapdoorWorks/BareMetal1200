. "$(dirname "$0")/../env.sh"
h=$LB
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
grep -nE "h6/[a-z_0-9]+\.c.*(error|warning)|error:" $HOME/baremetal-qemu/build.log | head -12
export STICK=$HOME/cfgstick.img
w="mouse_move 0 0"
tabs="sendkey f12
$w
$w"
# to the Drives tab, the number of drives to 4, DF3's row visible
four="sendkey right
sendkey up
sendkey right
sendkey down
sendkey down
sendkey down
sendkey ret
sendkey down
sendkey down
sendkey ret"
bash $DEV/run-qemu.sh $h/rom-only.bin 100 f1 "$tabs
$four
$w
$w
$w" >/dev/null
# start it, then look at the Disks page
bash $DEV/run-qemu.sh $h/rom-only.bin 140 f2 "$tabs
$four
sendkey up
sendkey up
sendkey up
sendkey left
sendkey left
sendkey ret
$w
$w
$w
$w
sendkey f12
$w
sendkey tab
$w
$w
$w" >/dev/null
echo shots done
