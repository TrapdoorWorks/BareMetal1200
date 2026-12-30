. "$(dirname "$0")/../env.sh"
h=$LB
export STICK=$HOME/cfgstick.img
w="mouse_move 0 0"
bash $DEV/run-qemu.sh $h/rom-only.bin 100 page1 "sendkey f12
$w
$w
sendkey tab
sendkey tab
$w
$w
$w" > /dev/null
grep -a "configuration" $h/qemu/page1.serial | head -3
cd $BM
for t in configtest configwritetest writetest; do echo "== $t"; tr -d '\r' < $t/run.sh | sed "s|^here=.*|here=$PWD/$t|" > /tmp/$t.sh; sh /tmp/$t.sh /tmp/o-$t 2>&1 | tail -3; done
