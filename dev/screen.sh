. "$(dirname "$0")/env.sh"
rm -rf ~/bmscr && mkdir -p ~/bmscr/pics && cd $BM && tar --exclude=.git --exclude=./Emu68 --exclude=out -cf - h6 floppytest aga apitest cptest dirtest sharetest writetest ftptest idetest stick | (cd ~/bmscr && tar -xf -)
cd ~/bmscr && find . -type f \( -name '*.sh' -o -name '*.c' -o -name '*.h' -o -name '*.patch' \) -exec sed -i 's/\r$//' {} +
sh floppytest/run.sh ~/bmscr/pics > screen.log 2>&1 && echo "ok floppytest" || { echo FAIL; tail -8 screen.log; }
ls pics | grep -i linux; cp pics/linux-armed* $LB/ 2>/dev/null
for d in cptest dirtest sharetest writetest apitest ftptest; do sh $d/run.sh > $d.log 2>&1 && echo "ok $d" || { echo FAIL $d; tail -8 $d.log; }; done
