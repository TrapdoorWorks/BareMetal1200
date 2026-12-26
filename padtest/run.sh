#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/pad_h6.c on a PC with the address and undefined-behaviour sanitisers. Needs gcc ($CC).
# usage: padtest/run.sh [output folder [fuzz rounds]]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-/tmp/padtest}
mkdir -p "$out"
${CC:-gcc} -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" \
    "$here/test.c" "$here/../h6/pad_h6.c" -o "$out/padtest"
"$out/padtest" ${2:-}
${CC:-gcc} -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" \
    "$here/joy.c" "$here/../h6/joy_h6.c" "$here/../h6/pad_h6.c" -o "$out/joytest"
"$out/joytest"
