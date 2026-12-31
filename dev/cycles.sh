#!/bin/sh
# Restarts the A1200 many times with two builds and times Wi-Fi receive after each start.
# Nothing touches the NAND: only bin/Emu68.img on the stick changes, and the new build is put back at the end.
. "$(dirname "$0")/env.sh"
cd $LB || exit 1
IP=${IP:-a1200.local}
APP=${APP-/trapdoor/apps/baremetal1200}     # where the app is; "" for builds whose FTP starts there
K=$(tr -d '\r\n' < "$KEY")
c() { printf 'user = "deploy:%s"\n' "$K" | curl -sS --connect-timeout 10 -m 550 -K - "$@"; }
a() { printf 'header = "X-Password: %s"\n' "$K" | curl -sS -K - --connect-timeout 8 --max-time 30 "$@"; }

while [ -e soak.bin ]; do sleep 20; done        # one FTP client at a time
head -c 1048576 /dev/urandom > cyc.bin
mkdir -p cycles
cp Emu68.img Emu68.new.img

put() {
    c -T "$1" ftp://$IP$APP/bin/Emu68.img && c -o back.img ftp://$IP$APP/bin/Emu68.img && cmp "$1" back.img
    r=$?; rm -f back.img; return $r
}

restart() {
    a -f -X PUT http://$IP/v1/machine:reboot >/dev/null || return 1
    sleep 40
    for i in $(seq 30); do a -f http://$IP/v1/info >/dev/null 2>&1 && return 0; sleep 5; done
    return 1
}

arm() {     # name image
    put "$2" || { echo "$1: could not copy the build"; return 1; }
    for n in 1 2 3 4 5 6 7 8 9 10; do
        restart || { echo "$1 start $n: the A1200 did not come back"; return 1; }
        sleep 10
        line="$1 start $n:"
        for t in 1 2 3 4 5 6; do
            v=$(c -T cyc.bin ftp://$IP$APP/discard.test -o /dev/null -w "%{speed_upload}")
            line="$line $(( ${v%.*} / 1000 ))"
        done
        echo "$line KB/s"
        c -o cycles/$1-$n.log ftp://$IP$APP/logs/serial.log
    done
}

arm new Emu68.new.img && arm before-mouse Emu68.old.img
if put Emu68.new.img && restart; then echo "new build put back and started"; else echo "CHECK: new build not confirmed back"; fi
rm -f cyc.bin
