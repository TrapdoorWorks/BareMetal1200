. "$(dirname "$0")/../env.sh"
h=$LB
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
grep -nE "h6/[a-z_0-9]+\.c.*(error|warning)|error:" $HOME/baremetal-qemu/build.log | head -8
cp $HOME/cfgstick.img $HOME/hvstick.img
export STICK=$HOME/hvstick.img
w="mouse_move 0 0"
open="sendkey f12
$w
$w"
run() { bash $DEV/run-qemu.sh $h/rom-only.bin $1 $2 "$3" >/dev/null; }
run 90 h1 "$open
$w"
run 100 h2 "$open
sendkey ret
$w
sendkey tab
$w
$w"
run 90 h3 "$open
sendkey tab
$w
sendkey tab
$w
$w"
# new "abc", OK it, then rename it to "abcd"
run 160 h4 "$open
sendkey n
sendkey a
sendkey b
sendkey c
sendkey ret
$w
$w
$w
sendkey esc
$w
sendkey r
sendkey d
sendkey ret
$w
$w
$w
$w"
off=$(( $(fdisk -l $STICK 2>/dev/null | awk '/img1/{print $2}') * 512 ))
[ $off -gt 0 ] 2>/dev/null || off=0
MTOOLS_SKIP_CHECK=1 mdir -i $STICK@@$off ::/baremetal/configs
MTOOLS_SKIP_CHECK=1 mtype -i $STICK@@$off ::/baremetal/configs/abcd.cfg
echo shots done
