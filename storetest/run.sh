#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/store_h6.c's free count on a PC (Linux or WSL), with mkfs.fat and fsck.fat. usage: storetest/run.sh [folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-/tmp/storetest}
mkdir -p "$out"
PATH=$PATH:/usr/sbin:/sbin
"${CC:-gcc}" -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" \
    "$here/test.c" "$here/../h6/store_h6.c" -o "$out/storetest"
cd "$out" && ./storetest
