#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Build keycheck.bin (see main.c).   usage: stick/keycheck/build.sh [output folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/../../out/keycheck}
mkdir -p "$out"
gcc="aarch64-linux-gnu-gcc -mgeneral-regs-only -mstrict-align -ffixed-x18 -ffreestanding -fno-pic -nostdlib -static -O2 \
    -Wall -Wextra -I$here -I$here/../../h6 -Wl,--build-id=none"
$gcc -Wl,-T,"$here/link.ld" "$here/start.S" "$here/main.c" "$here/../../h6/usb_h6.c" \
    "$here/../../h6/pad_h6.c" -o "$out/keycheck.elf"
aarch64-linux-gnu-objcopy -O binary "$out/keycheck.elf" "$out/keycheck.bin"
ls -l "$out/keycheck.bin"
