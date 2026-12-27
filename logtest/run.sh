#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/log_h6.c on a PC.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${TMPDIR:-/tmp}/logtest
gcc -O2 -Wall -Wextra -fsanitize=address,undefined -I"$here/../h6" "$here/test.c" "$here/../h6/log_h6.c" -o "$out"
"$out"
