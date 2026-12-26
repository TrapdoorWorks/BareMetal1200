#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Build the test disk. Needs m68k-amigaos-gcc (bebbo's) and python3.   usage: bsdtest/amiga/build.sh out.adf
set -e
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
PATH=$PATH:/opt/amiga/bin
m68k-amigaos-gcc -O1 -m68000 -noixemul -nostdlib -nostartfiles -ffreestanding -fno-builtin -Wall -Wno-pointer-sign -s \
    "$here/start.s" "$here/test.c" -o "$t/test"
python3 "$here/mkdisk.py" "$t/test" "$1"
rm -rf "$t"
