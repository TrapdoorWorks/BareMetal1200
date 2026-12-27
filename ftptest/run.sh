#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/ftp_h6.c and h6/ftp/ftp.c on a PC (Linux or WSL), with the address and undefined behaviour sanitisers. Needs
# gcc, python3, curl, mkfs.fat, fsck.fat, and mkfs.exfat and fsck.exfat for the exFAT half. Only image files in the
# output folder are written, and only the loopback address is used. With an AArch64 compiler there, also check that the
# files build big-endian and freestanding.   usage: ftptest/run.sh [output folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
h6=$here/../h6
out=${1:-/tmp/ftptest}
mkdir -p "$out"
PATH=$PATH:/usr/sbin:/sbin

"${CC:-gcc}" -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$h6" -I"$h6/net" \
    "$here/server.c" "$h6/ftp/ftp.c" "$h6/access_h6.c" "$h6/secret_h6.c" "$h6/ftp_h6.c" "$h6/write_h6.c" "$h6/share_h6.c" "$h6/store_h6.c" \
    "$h6/log_h6.c" "$h6/perf_h6.c" -o "$out/ftpserver"
python3 "$here/test.py" "$out"

cross=aarch64-linux-gnu-
if command -v ${cross}gcc >/dev/null; then
    for f in ftp/ftp.c ftp_h6.c write_h6.c; do
        ${cross}gcc -O3 -Wall -Wextra -Werror -mbig-endian -ffreestanding -mgeneral-regs-only -I"$h6" -I"$h6/net" \
            -c "$h6/$f" -o "$out/$(basename $f .c).o"
    done
    echo "calls outside itself:"
    ${cross}nm -u "$out/ftp.o" "$out/ftp_h6.o" "$out/write_h6.o" | awk 'NF==2{print "  " $2}' | sort -u
    echo "AArch64 big-endian freestanding build: ok"
fi
