. "$(dirname "$0")/env.sh"
cd ~/ut/out
wc -l trace.txt
grep -n -E "port_(at|de)tach" trace.txt | head -20
n=$(grep -n -E "port_detach" trace.txt | tail -1 | cut -d: -f1)
echo "--- after last detach $n"
tail -n +$n trace.txt | sed 's/0x55[0-9a-f]*/Q/' | head -90
echo "--- end"
tail -40 trace.txt | sed 's/0x55[0-9a-f]*/Q/'
