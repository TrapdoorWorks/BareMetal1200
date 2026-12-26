#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/adf_h6.c on a PC, with the chip core patched on a copy (aga-disk.patch, then aga-disk-save.patch). Needs gcc
# and git. The address and undefined behaviour sanitisers are on.    usage: adftest/run.sh [output folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-/tmp/adftest}
rm -rf "$out/core" && mkdir -p "$out/core/machine" "$out/obj"
cp -r "$here/../aga/machine/core" "$out/core/machine/"
for p in aga-disk aga-disk-save; do
    tr -d '\r' < "$here/../h6/$p.patch" > "$out/$p.patch"
done
sed -i 's/\r$//' "$out"/core/machine/core/src/*.[ch] "$out"/core/machine/core/include/aga/*.h
(cd "$out/core" && git init -q . && git apply "$out/aga-disk.patch" "$out/aga-disk-save.patch")

san="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all"
inc="-I$out/core/machine/core/include"
for c in "$out"/core/machine/core/src/*.c; do
    gcc $san -w $inc -c "$c" -o "$out/obj/$(basename "$c" .c).o"            # the core's own warnings are not ours
done
for c in "$here/test.c" "$here/../h6/adf_h6.c" "$here/../h6/share_h6.c"; do
    gcc $san -Wall -Wextra -Werror $inc -I"$here/../h6" -c "$c" -o "$out/obj/ours-$(basename "$c" .c).o"
done
gcc $san "$out"/obj/*.o -o "$out/adftest" -lm
"$out/adftest"
