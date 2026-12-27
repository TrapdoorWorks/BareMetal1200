#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/queue_h6.c on a PC. usage: queuetest/run.sh [folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-/tmp/queuetest}
mkdir -p "$out"
"${CC:-gcc}" -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" \
    "$here/test.c" "$here/../h6/queue_h6.c" -o "$out/queuetest"
"$out/queuetest"
