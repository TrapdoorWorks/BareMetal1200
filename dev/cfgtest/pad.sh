. "$(dirname "$0")/../env.sh"
h=$LB
cd $BM
for t in padtest/run.sh configtest/run.sh configwritetest/run.sh bsdtest/run.sh ecmtest/mock.sh usbtest/run.sh; do tr -d '\r' < $t > $(dirname $t)/.run.sh; echo == $t; timeout 250 sh $(dirname $t)/.run.sh /tmp/t-$(dirname $t) 2>&1 | tail -3; echo "rc=$?"; rm -f $(dirname $t)/.run.sh; done
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
export STICK=$HOME/ecmstick.img MTOOLS_SKIP_CHECK=1
cp $HOME/stbase.img $STICK
w="mouse_move 0 0"
bash $DEV/run-qemu.sh $h/rom-only.bin 45 pd "sendkey f12
$w
$w" >/dev/null
sh $DEV/build-local.sh >/dev/null 2>&1; echo build $?
