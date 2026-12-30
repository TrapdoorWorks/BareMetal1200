. "$(dirname "$0")/../env.sh"
h=$LB
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
grep -nE "h6/[a-z_0-9]+\.c.*(error|warning)|error:" $HOME/baremetal-qemu/build.log | head -12
export MTOOLS_SKIP_CHECK=1
s=$HOME/hfstick.img
cp $HOME/cfgstick.img $s
dd if=/dev/zero of=$HOME/blank.adf bs=1024 count=880 2>/dev/null
head -c 8388608 /dev/urandom > $HOME/small.hdf
printf 'kickstart=roms/kick31.rom\nharddrive=harddrives/small.hdf\n' > $HOME/Hf.cfg
mmd -i $s ::/baremetal/harddrives ::/baremetal/floppies/Games ::/baremetal/floppies/Workbench
mcopy -i $s $HOME/blank.adf "::/baremetal/floppies/Games/Defender Disk1.adf"
mcopy -i $s $HOME/blank.adf ::/baremetal/floppies/Workbench/wb.adf
mcopy -i $s $HOME/small.hdf ::/baremetal/harddrives/small.hdf
mcopy -i $s $HOME/Hf.cfg ::/baremetal/configs/Hf.cfg
export STICK=$s
run() { name=$1; secs=$2; cp $s $HOME/step-$name.img; cmds=""; shift 2; for k in "$@"; do
  case $k in w*) n=${k#w}; i=0; while [ $i -lt $n ]; do cmds="$cmds
mouse_move 0 0"; i=$((i+1)); done;; *) cmds="$cmds
sendkey $k";; esac; done; bash $DEV/run-qemu.sh $h/rom-only.bin $secs $name "${cmds#?}" >/dev/null; echo == $name; }
run p1 45 f12 w3 ret w2 tab down down down down ret w4
run h1 45 f12 w3 tab w3 n z e d left left w2 ret w40
run h2 45 f12 w3 tab w3 right down ret w2 t w o ret w20 down ret w2 backspace backspace backspace backspace backspace s i x ret w10
mdir -i $s ::/baremetal/harddrives
mtype -i $s ::/baremetal/configs/Hf.cfg
run h3 45 f12 w3 tab w3 right down down down ret w3
run h4 45 f12 w3 tab w3 right down down down ret w3 ret w8
mdir -i $s ::/baremetal/harddrives
mtype -i $s ::/baremetal/configs/Hf.cfg; echo
off=$(mdir -i $s ::/ >/dev/null 2>&1 && echo 0)
fsck.fat -n $s | tail -4
echo shots done
