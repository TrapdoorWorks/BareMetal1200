. "$(dirname "$0")/../env.sh"
h=$LB
export MTOOLS_SKIP_CHECK=1
sh $DEV/build-local.sh qemu >/dev/null 2>&1; echo qemu-build $?
S=$HOME/shstick.img; rm -f $S; cp $HOME/stbase.img $S
mcopy -n -i $S ::/baremetal/configs/test.cfg /tmp/test.cfg.$$
grep -v "^shared\|^sharedboot\|^$" /tmp/test.cfg.$$ | tr -d '\r' > /tmp/new.cfg.$$; echo >> /tmp/new.cfg.$$; printf 'shared=shared\nsharedboot=10\n' >> /tmp/new.cfg.$$
mcopy -o -i $S /tmp/new.cfg.$$ ::/baremetal/configs/test.cfg; echo --cfg; cat /tmp/new.cfg.$$
mmd -D s -i $S ::/baremetal/shared 2>/dev/null; mmd -D s -i $S ::/baremetal/shared/S 2>/dev/null
printf 'Echo >SYS:written-by-amiga.txt "hello from the Amiga"\n' > /tmp/ss.$$
mcopy -o -i $S /tmp/ss.$$ ::/baremetal/shared/S/Startup-Sequence
STICK=$S timeout 300 bash $DEV/run-qemu.sh $h/rom-only.bin 60 sh "mouse_move 0 0" >/dev/null
echo --on stick; mdir -i $S ::/baremetal/shared; mtype -i $S ::/baremetal/shared/written-by-amiga.txt
cp $S /tmp/part.$$; fsck.fat -n /tmp/part.$$ 2>&1 | tail -3; rm -f /tmp/part.$$ /tmp/test.cfg.$$ /tmp/new.cfg.$$ /tmp/ss.$$
sh $DEV/build-local.sh >/dev/null 2>&1; echo build $?
