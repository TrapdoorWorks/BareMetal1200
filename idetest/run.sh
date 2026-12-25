#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/ide_h6.c on a PC.   usage: idetest/run.sh drive.vhd the-same-drive.raw
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${TMPDIR:-/tmp}/idetest
gcc -O2 -Wall -Wextra -I"$here/../h6" "$here/test.c" "$here/../h6/ide_h6.c" -o "$out"
"$out" "$@"
