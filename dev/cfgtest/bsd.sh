. "$(dirname "$0")/../env.sh"
h=$LB
cd $BM
tr -d '\r' < bsdtest/run.sh > bsdtest/.run.sh; timeout 300 sh bsdtest/.run.sh 2>&1 | tail -6; rm -f bsdtest/.run.sh
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
export STICK=$HOME/ecmstick.img MTOOLS_SKIP_CHECK=1
cp $HOME/stbase.img $STICK
w="mouse_move 0 0"
bash $DEV/run-qemu.sh $h/rom-only.bin 60 bs "$w" >/dev/null
sh $DEV/build-local.sh >/dev/null 2>&1; echo build $?
