#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/diffvhd_h6.c on a PC (Linux or WSL).   usage: difftest/run.sh [seed ...]
# Builds with the address and undefined-behaviour sanitizers, runs, and where there is an aarch64 compiler checks that
# the layer also builds big endian without a C library. windows.ps1 asks Windows itself about the files.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
flags="-std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
gcc $flags -I"$here/../h6" -o "$out/test" "$here/test.c" "$here/../h6/diffvhd_h6.c"
for seed in ${@:-1}; do
    "$out/test" "$seed"
done

if command -v aarch64-linux-gnu-gcc >/dev/null; then
    aarch64-linux-gnu-gcc -mbig-endian -ffreestanding -O2 -Wall -Wextra -Werror -c -o "$out/be.o" "$here/../h6/diffvhd_h6.c"
    echo "aarch64 big endian: builds; needs from outside: $(aarch64-linux-gnu-nm -u "$out/be.o" | awk '{print $2}' | tr '\n' ' ')"
fi

# qemu's VHD driver knows nothing of differencing disks: it is shown only that the file parses as a VHD
if command -v qemu-img >/dev/null; then
    truncate -s 16M "$out/p.raw"
    qemu-img convert -f raw -O vpc -o subformat=fixed,force_size=on "$out/p.raw" "$out/p.vhd"
    "$out/test" make "$out/p.vhd" "$out/c.avhd" "$out/want.raw"
    echo "qemu-img info (it does not follow the parent, so its contents are not compared):"
    qemu-img info -f vpc "$out/c.avhd" 2>&1 | sed 's/^/    /' || true
fi
