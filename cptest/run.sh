#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/checkpoint_h6.c on a PC (Linux or WSL), with the address and undefined behaviour sanitisers. Needs gcc,
# mkfs.fat and fsck.fat, and mkfs.exfat and fsck.exfat for the exFAT half. Only image files in the output folder are
# written.   usage: cptest/run.sh [output folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
h6=$here/../h6
out=${1:-/tmp/cptest}
mkdir -p "$out"
PATH=$PATH:/usr/sbin:/sbin

"${CC:-gcc}" -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$h6" \
    "$here/test.c" "$h6/checkpoint_h6.c" "$h6/diffvhd_h6.c" "$h6/stick_h6.c" "$h6/share_h6.c" "$h6/write_h6.c" \
    "$h6/store_h6.c" -o "$out/cptest"

for fs in fat32 exfat; do
    : > "$out/empty.img"
    truncate -s 96M "$out/empty.img"
    if [ $fs = fat32 ]; then
        mkfs.fat -F 32 -s 1 "$out/empty.img" >/dev/null
        check="fsck.fat -n"
    else
        command -v mkfs.exfat >/dev/null || { echo "no mkfs.exfat: exFAT not tested"; continue; }
        mkfs.exfat -q -c 4K "$out/empty.img" >/dev/null
        check="fsck.exfat -n"
    fi
    echo "== $fs"
    "$out/cptest" "$out/empty.img" "$out/after.img"
    $check "$out/after.img" > "$out/fsck.txt" 2>&1 || { cat "$out/fsck.txt"; exit 1; }
    echo "$fs: the file system's checker is content"
done

cross=aarch64-linux-gnu-
if command -v ${cross}gcc >/dev/null; then
    ${cross}gcc -O3 -Wall -Wextra -Werror -mbig-endian -ffreestanding -mgeneral-regs-only -I"$h6" \
        -c "$h6/checkpoint_h6.c" -o "$out/checkpoint_h6.o"
    echo "AArch64 big-endian freestanding build: ok"
fi
