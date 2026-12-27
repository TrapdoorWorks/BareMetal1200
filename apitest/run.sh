#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/api on a PC (Linux or WSL; needs gcc), with the address and undefined behaviour sanitisers. With an AArch64
# compiler there, also check that it builds as Emu68 builds it (big-endian, freestanding) and calls nothing of a C
# library. With python3, that page_h6.h matches page.html; with node, the page's script.
# usage: apitest/run.sh [output folder [fuzz rounds]]
set -e
here=$(cd "$(dirname "$0")" && pwd)
src=$here/../h6/api
out=${1:-/tmp/apitest}
mkdir -p "$out"

"${CC:-gcc}" -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$src" \
    "$here/test.c" "$src/api.c" "$src/http.c" "$src/../access_h6.c" "$src/../secret_h6.c" -o "$out/apitest"
"$out/apitest" ${2:-}

cross=aarch64-linux-gnu-
if command -v ${cross}gcc >/dev/null; then
    for f in api http; do
        ${cross}gcc -O3 -Wall -Wextra -Werror -mbig-endian -ffreestanding -mgeneral-regs-only -I"$src" \
            -c "$src/$f.c" -o "$out/$f.o"
    done
    for f in access_h6 secret_h6; do
        ${cross}gcc -O3 -Wall -Wextra -Werror -mbig-endian -ffreestanding -mgeneral-regs-only \
            -c "$src/../$f.c" -o "$out/$f.o"
    done
    # memcpy, memmove and memset are Emu68's own
    other=$(${cross}nm -u "$out/api.o" "$out/http.o" "$out/access_h6.o" "$out/secret_h6.o" | awk '$1 == "U" {print $2}' | grep -vxE 'http_[a-z]+|h6_[a-z0-9_]+|memcpy|memmove|memset' || true)
    [ -z "$other" ] || { echo "calls what Emu68 has not: $other" >&2; exit 1; }
    echo "AArch64 big-endian freestanding build: ok"
fi

if command -v python3 >/dev/null; then
    python3 "$src/mkpage.py" --check
    echo "page_h6.h: up to date"
fi

node=$(command -v node || command -v node.exe || true)
if [ -n "$node" ]; then
    (cd "$here" && "$node" page_test.js)
else
    echo "no node: the page's script is not tested"
fi
