. "$(dirname "$0")/env.sh"
rm -rf ~/bmrest && mkdir -p ~/bmrest && cd $BM && tar --exclude=.git --exclude=./Emu68 --exclude=out -cf - h6 apitest idetest stick | (cd ~/bmrest && tar -xf -)
cd ~/bmrest && find . -type f \( -name '*.sh' -o -name '*.c' -o -name '*.h' -o -name '*.py' -o -name '*.html' -o -name '*.js' \) -exec sed -i 's/\r$//' {} +
sh apitest/run.sh > api.log 2>&1 && echo "ok   apitest" || { echo "FAIL apitest"; tail -6 api.log; }
timeout 900 sh idetest/stick.sh $LB/drive.vhd ~/bmrest/stickwork > ide.log 2>&1 && echo "ok   idetest/stick" || { echo "FAIL idetest/stick"; tail -8 ide.log; }
