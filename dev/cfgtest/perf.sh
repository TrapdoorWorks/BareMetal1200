. "$(dirname "$0")/../env.sh"
h=$LB
export MTOOLS_SKIP_CHECK=1
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?; grep -E "error:|corrupt" $HOME/baremetal-qemu/build.log | head -5
grep -c h6_slow $HOME/baremetal-qemu/tree/Emu68/src/M68k_LINE6.c
for speed in full a1200; do
    S=$HOME/perfstick.img; rm -f $S; cp $HOME/stbase.img $S
    mcopy -n -i $S ::/baremetal/configs/test.cfg /tmp/t.$$
    grep -v "^df0\|^cpuspeed\|^$" /tmp/t.$$ | tr -d '\r' > /tmp/n.$$; echo >> /tmp/n.$$; [ $speed = full ] || echo cpuspeed=$speed >> /tmp/n.$$
    mcopy -o -i $S /tmp/n.$$ ::/baremetal/configs/test.cfg; rm -f /tmp/t.$$ /tmp/n.$$
    STICK=$S timeout 300 bash $DEV/run-qemu.sh $h/rom-only.bin 90 pf-$speed "mouse_move 0 0" >/dev/null
    echo $speed; grep -aci "abort\|exception\|assert" $h/qemu/pf-$speed.serial; grep -ao "speed [0-9]*%.*MHz" $h/qemu/pf-$speed.serial | tail -2
done
sh $DEV/build-local.sh >/dev/null 2>&1; echo build $?
