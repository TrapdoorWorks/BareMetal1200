. "$(dirname "$0")/../env.sh"
h=$LB
export STICK=$HOME/cfgstick.img
w="mouse_move 0 0"
bash $DEV/run-qemu.sh $h/rom-only.bin 150 n1 "sendkey f12
$w
$w
sendkey right
sendkey down
sendkey ret
sendkey down
sendkey ret
sendkey left
sendkey ret
$w
$w
$w
$w
$w
$w
$w
$w
sendkey f12
$w
$w
$w" >/dev/null
grep -ao "speed [0-9]*%  pictures [0-9]*/s" $h/qemu/n1.serial | tail -4
grep -ai "\[H6\] config\|ntsc\|reset" $h/qemu/n1.serial | tail -8
echo ntsc done
