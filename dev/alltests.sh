. "$(dirname "$0")/env.sh"
rm -rf ~/bmall && mkdir -p ~/bmall && cd $BM && tar --exclude=.git --exclude=./Emu68 --exclude=out -cf - . | (cd ~/bmall && tar -xf -)
cd ~/bmall && find . -type f \( -name '*.sh' -o -name '*.c' -o -name '*.h' -o -name '*.patch' -o -name '*.py' \) -exec sed -i 's/\r$//' {} +
for d in cptest adftest configtest configwritetest dirtest isotest floppytest padtest rtctest sharetest usbtest writetest bsdtest logtest apitest secrettest difftest ftptest idetest; do
  if [ -f $d/run.sh ]; then
    if timeout 600 sh $d/run.sh > ~/bmall/$d.log 2>&1; then echo "ok   $d"; else echo "FAIL $d ($?)"; tail -6 ~/bmall/$d.log; fi
  else echo "--   $d (no run.sh)"; fi
done
(cd mcp && command -v node >/dev/null && node test.mjs) || echo "(mcp tested on Windows)"
