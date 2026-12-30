. "$(dirname "$0")/../env.sh"
h=$LB
cd $BM; tr -d '\r' < writetest/run.sh > writetest/.run-lf.sh; sh writetest/.run-lf.sh /tmp/writetest 2>&1 | tail -4; rm writetest/.run-lf.sh
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
grep -nE "h6/[a-z_0-9]+\.c.*(error|warning)|error:" $HOME/baremetal-qemu/build.log | head -8
export STICK=$HOME/vhdstick.img MTOOLS_SKIP_CHECK=1
cp $HOME/hfstick.img $STICK
w="mouse_move 0 0"
waits=$(for i in $(seq 40); do echo "$w"; done)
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
$waits" >/dev/null
mcopy -o -i $STICK ::/baremetal/harddrives/new.vhd /tmp/new.vhd
python3 - <<'PY'
d=open('/tmp/new.vhd','rb').read(); f=d[-512:]
c=sum(f[:64])+sum(f[68:])
print(len(d), f[:8], 'type', f[63], 'checksum ok', int.from_bytes(f[64:68],'big')==(~c&0xffffffff), 'data zero', not any(d[:-512]))
PY
which qemu-img >/dev/null && qemu-img info -f vpc /tmp/new.vhd | head -4
fsck.fat -n $STICK | tail -2
sh $DEV/build-local.sh >/dev/null 2>&1; echo build $?
