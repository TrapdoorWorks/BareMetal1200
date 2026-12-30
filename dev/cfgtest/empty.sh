. "$(dirname "$0")/../env.sh"
h=$LB
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
grep -nE "h6/[a-z_0-9]+\.c.*(error|warning)|error:" $HOME/baremetal-qemu/build.log | head -12
export STICK=$HOME/nonestick.img
w="mouse_move 0 0"
bash $DEV/run-qemu.sh $h/rom-only.bin 90 e2 "$w
$w" >/dev/null
echo shots done
