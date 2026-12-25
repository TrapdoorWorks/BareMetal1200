#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/rtc_h6.c on a PC.   usage: rtctest/run.sh
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${TMPDIR:-/tmp}/rtctest
gcc -O2 -Wall -Wextra -I"$here/../h6" "$here/test.c" "$here/../h6/rtc_h6.c" -o "$out"
"$out" "$@"
