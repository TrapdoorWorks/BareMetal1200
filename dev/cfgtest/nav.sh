. "$(dirname "$0")/../env.sh"
h=$LB
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
grep -nE "h6/[a-z_0-9]+\.c.*(error|warning)|error:" $HOME/baremetal-qemu/build.log | head -8
export STICK=$HOME/navstick.img MTOOLS_SKIP_CHECK=1
cp $HOME/hfstick.img $STICK
mdel -i $STICK ::/baremetal/harddrives/zed.hdf
cp $STICK $HOME/navbase.img
w="mouse_move 0 0"
waits=$(for i in $(seq 40); do echo "$w"; done)
# create new.vhd, then open test's settings: it must be in Device 1's list
bash $DEV/run-qemu.sh $h/rom-only.bin 45 v1 "sendkey f12
$w
$w
$w
sendkey tab
$w
$w
sendkey n
sendkey n
sendkey e
sendkey w
sendkey left
sendkey left
sendkey ret
$waits
sendkey tab
sendkey tab
$w
sendkey ret
$w
$w
sendkey tab
sendkey down
sendkey ret
$w
$w" >/dev/null
rm -f /tmp/new.vhd; mcopy -o -i $STICK ::/baremetal/harddrives/new.vhd /tmp/new.vhd
python3 - <<'PY'
d=open('/tmp/new.vhd','rb').read(); f=d[-512:]
c=sum(f[:64])+sum(f[68:])
print(len(d), f[:8], 'type', f[63], 'checksum ok', int.from_bytes(f[64:68],'big')==(~c&0xffffffff), 'data zero', not any(d[:-512]))
PY
fsck.fat -n $STICK | tail -2
# the disk picker: the top, then into Games
nav() { bash $DEV/run-qemu.sh $h/rom-only.bin 45 $1 "sendkey f12
$w
$w
$w
sendkey ret
$w
$w
sendkey tab
sendkey down
sendkey down
sendkey down
sendkey down
sendkey ret
$2
$w
$w" >/dev/null; }
nav n1 "$w"
nav n2 "sendkey g
sendkey ret"
echo tests done
test -z "$NODEV" && sh $DEV/build-local.sh >/dev/null 2>&1; echo build $?
