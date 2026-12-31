#!/bin/sh
# Put a build on the A1200 while it runs bare metal: upload over FTP, read it back, restart it.
#   sh dev/deploy.sh [host] [image]
# The key is read from the file $KEY names and handed to curl on its standard input, never on a command line.
. "$(dirname "$0")/env.sh"
set -eu
host=${1:-a1200.local}
image=${2:-$LB/Emu68.img}
key=$(cat "$KEY")
[ -s "$image" ] || { echo "no image at $image"; exit 1; }
back=$(mktemp)
trap 'rm -f "$back"' EXIT

ftp() { printf 'user = "deploy:%s"\n' "$key" | curl -sS -K - --connect-timeout 8 --max-time 300 "$@"; }
api() { printf 'header = "X-Password: %s"\n' "$key" | curl -sS -K - --connect-timeout 5 --max-time 20 "$@"; }

# FTP starts at the top of the stick; in builds from before that, in the app's folder
app=${APP:-/trapdoor/apps/baremetal1200}
ftp "ftp://$host$app/" >/dev/null 2>&1 || app=
ftp -T "$image" "ftp://$host$app/bin/Emu68.img"
ftp -o "$back" "ftp://$host$app/bin/Emu68.img"
cmp -s "$image" "$back" || { echo "what is on the drive differs from the build: not restarting"; exit 1; }
echo "uploaded and read back"

api -f -X PUT "http://$host/v1/machine:reboot" >/dev/null
echo "restarting"
sleep 8
for i in $(seq 40); do
    if api -f "http://$host/v1/info" 2>/dev/null; then
        echo
        exit 0
    fi
    sleep 2
done
echo "no answer yet"
exit 1
