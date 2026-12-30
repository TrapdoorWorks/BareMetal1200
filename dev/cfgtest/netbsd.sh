. "$(dirname "$0")/../env.sh"
h=$LB
unset STICK
bash $DEV/run-qemu-net.sh $LB/rom-bsd.bin 120 nb "mouse_move 0 0" >/dev/null
