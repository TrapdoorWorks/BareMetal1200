#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test aga/machine/core/src/disk.c and the Machine page of h6/floppy_h6.c on a PC.   usage: floppytest/run.sh [pictures]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${TMPDIR:-/tmp}/floppytest
# a copy of the core with our fix, as build.sh makes it
core=$(mktemp -d)
screen=$(mktemp -d)
trap 'rm -rf "$core" "$screen"' EXIT
cp -r "$here/../aga/machine/core/." "$core"
sed -i 's/\r$//' "$core/src/disk.c"
patch -s -p3 -d "$core" < "$here/../h6/aga-disk.patch"
gcc -O2 -Wall -Wextra -I"$core/include" -I"$core/src" "$here/test.c" "$core/src/disk.c" -o "$out"
"$out"

# the settings screen: the Machine page, with the rest of the machine stood in for
inc="-I$here/stub -I$here/../h6 -I$here/../h6/net -I$here/../aga/machine/core/include"
for c in floppy_h6 secret_h6 access_h6; do
    gcc -O2 -g -Wall -Wextra -fsanitize=address,undefined $inc -c "$here/../h6/$c.c" -o "$screen/$c.o"
done
gcc -O2 -g -Wall -Wextra -fsanitize=address,undefined $inc "$here/screen.c" "$screen/floppy_h6.o" "$screen/secret_h6.o" "$screen/access_h6.o" \
    -o "$screen/screen"
"$screen/screen" "$@"
