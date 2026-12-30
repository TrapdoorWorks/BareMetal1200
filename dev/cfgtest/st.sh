. "$(dirname "$0")/../env.sh"
h=$LB
export STICK=$HOME/ststick.img MTOOLS_SKIP_CHECK=1
cp $HOME/hfstick.img $STICK
mcopy -i $STICK "::/baremetal/floppies/Games/Defender Disk1.adf" /tmp/d.adf 2>/dev/null </dev/null
mcopy -o -i $STICK $HOME/blank.adf "::/baremetal/floppies/Games/Defender Disk2.adf"
mtype -i $STICK ::/baremetal/configs/test.cfg > /tmp/t.cfg
sed -i '/^df0=/d' /tmp/t.cfg; printf '\ndf0=floppies/Games/Defender Disk1.adf\n' >> /tmp/t.cfg
mcopy -o -i $STICK /tmp/t.cfg ::/baremetal/configs/test.cfg
cp $STICK $HOME/stbase.img
w="mouse_move 0 0"
run() { n=$1; cp $HOME/stbase.img $STICK; bash $DEV/run-qemu.sh $h/rom-only.bin 45 $n "$2" >/dev/null; echo == $n; }
run s1 "sendkey f12
$w
$w
$w"
run s2 "dbl
$w
$w
$w"
run s3 "sendkey f12
$w
$w
sendkey ret
$w
sendkey tab
sendkey tab
$w
$w"
