. "$(dirname "$0")/../env.sh"
h=$LB
export STICK=$HOME/cfgstick.img MTOOLS_SKIP_CHECK=1
mcopy -o -i $STICK $WB ::baremetal/floppies/wb.adf
printf 'kickstart=roms/kick31.rom\ndf0=floppies/wb.adf\nshared=shared\n' > /tmp/f.cfg
mcopy -o -i $STICK /tmp/f.cfg ::baremetal/configs/Floppy.cfg
w="mouse_move 0 0"
# the list is Floppy, test (in use), Workbench: up, then Return
bash $DEV/run-qemu.sh $h/rom-only.bin 90 switch1 "sendkey f12
$w
sendkey tab
sendkey tab
$w
sendkey up
$w
$w
sendkey ret
$(for i in $(seq 90); do echo "$w"; done)" > /dev/null
grep -a "\[H6\]" $h/qemu/switch1.serial | grep -v speed
