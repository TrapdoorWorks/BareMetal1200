. "$(dirname "$0")/../env.sh"
h=$LB
export MTOOLS_SKIP_CHECK=1
cd $BM
for t in configtest/run.sh configwritetest/run.sh; do tr -d '\r' < $t > $(dirname $t)/.run.sh; echo == $t; timeout 250 sh $(dirname $t)/.run.sh /tmp/t-$(dirname $t) 2>&1 | tail -3; echo "rc=$?"; rm -f $(dirname $t)/.run.sh; done
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?; grep -E "error:|corrupt" $HOME/baremetal-qemu/build.log | head -8
S=$HOME/cpustick.img; cp $HOME/stbase.img $S
w="mouse_move 0 0"
STICK=$S timeout 250 bash $DEV/run-qemu.sh $h/rom-only.bin 45 cp "sendkey f12
$w
$w
sendkey ret
$w
$w" >/dev/null
sh $DEV/build-local.sh >/dev/null 2>&1; echo build $?
