#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test aga/machine/core/src/disk.c on a PC.   usage: floppytest/run.sh
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${TMPDIR:-/tmp}/floppytest
# a copy of the core with our fix, as build.sh makes it
core=$(mktemp -d)
trap 'rm -rf "$core"' EXIT
cp -r "$here/../aga/machine/core/." "$core"
sed -i 's/\r$//' "$core/src/disk.c"
patch -s -p3 -d "$core" < "$here/../h6/aga-disk.patch"
gcc -O2 -Wall -Wextra -I"$core/include" -I"$core/src" "$here/test.c" "$core/src/disk.c" -o "$out"
"$out"
