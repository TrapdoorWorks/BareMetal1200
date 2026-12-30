. "$(dirname "$0")/../env.sh"
h=$LB
cd $BM
for t in ecmtest/mock.sh ecmtest/qemu.sh; do tr -d '\r' < $t > ecmtest/.run.sh; echo == $t; timeout 400 sh ecmtest/.run.sh 2>&1 | tail -6; done; rm -f ecmtest/.run.sh
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
export STICK=$HOME/ecmstick.img MTOOLS_SKIP_CHECK=1
cp $HOME/stbase.img $STICK
w="mouse_move 0 0"
bash $DEV/run-qemu.sh $h/rom-only.bin 45 ec "sendkey f12
$w
$w
sendkey tab
sendkey tab
$w
$w" >/dev/null
sh $DEV/build-local.sh >/dev/null 2>&1; echo build $?
