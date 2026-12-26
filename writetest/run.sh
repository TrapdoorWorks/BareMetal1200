#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/write_h6.c on a PC (Linux or WSL), with the address and undefined behaviour sanitisers. Needs gcc, mkfs.fat,
# fsck.fat, mtools and sfdisk; mkfs.exfat and fsck.exfat for the exFAT half. Only image files in the output folder are
# written. With an AArch64 compiler there, also check that it builds as Emu68 builds it (big-endian, freestanding) and
# calls nothing outside itself.   usage: writetest/run.sh [output folder [fuzz rounds]]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-/tmp/writetest}
mkdir -p "$out"
PATH=$PATH:/usr/sbin:/sbin

"${CC:-gcc}" -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" \
    "$here/test.c" "$here/../h6/write_h6.c" "$here/../h6/share_h6.c" -o "$out/writetest"
(cd "$out" && ./writetest ${2:-})

cross=aarch64-linux-gnu-
if command -v ${cross}gcc >/dev/null; then
    ${cross}gcc -O3 -Wall -Wextra -Werror -mbig-endian -ffreestanding -mgeneral-regs-only -I"$here/../h6" \
        -c "$here/../h6/write_h6.c" -o "$out/write_h6.o"
    # memcpy and memset are Emu68's own
    other=$(${cross}nm -u "$out/write_h6.o" | awk '{print $2}' | grep -vxE 'memcpy|memset' || true)
    [ -z "$other" ] || { echo "calls what Emu68 has not: $other" >&2; exit 1; }
    echo "AArch64 big-endian freestanding build: ok"
fi
