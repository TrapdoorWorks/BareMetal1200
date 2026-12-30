. "$(dirname "$0")/../env.sh"
h=$LB
sh $h/cfgtest/mk.sh
export STICK=$HOME/cfgstick.img
w="mouse_move 0 0"
bash $DEV/run-qemu.sh $h/rom-only.bin 100 save1 "sendkey f12
$w
$w
sendkey tab
sendkey tab
$w
$w
$w
sendkey n
sendkey t
sendkey e
sendkey s
sendkey t
sendkey ret
$w
$w
$w
sendkey d
$w
$w
$w
$w
$w" > /dev/null
export MTOOLS_SKIP_CHECK=1
mdir -i $STICK ::baremetal/configs
echo "--- default.txt"; mtype -i $STICK ::baremetal/configs/default.txt
echo "--- test.cfg"; mtype -i $STICK ::baremetal/configs/test.cfg
fsck.fat -n $STICK | tail -5
