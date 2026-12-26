#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/bsd_h6.c on a PC, over the pretend network of net_fake.c.   usage: bsdtest/run.sh [rounds of noise]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${TMPDIR:-/tmp}/bsdtest.$$
gcc -g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" \
    "$here/test.c" "$here/net_fake.c" "$here/../h6/bsd_h6.c" -o "$out"
"$out" "$@"
rm -f "$out"
