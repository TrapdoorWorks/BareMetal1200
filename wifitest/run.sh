#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/wifi_h6.c, wifi_sta_h6.c and wifi_crypto_h6.c on a PC. usage: wifitest/run.sh [folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-/tmp/wifitest}
mkdir -p "$out"
"${CC:-gcc}" -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" \
    "$here/test.c" "$here/../h6/wifi_h6.c" "$here/../h6/wifi_sta_h6.c" "$here/../h6/wifi_crypto_h6.c" -o "$out/wifitest"
"$out/wifitest"
"${CC:-gcc}" -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" \
    "$here/join.c" "$here/../h6/wifi_sta_h6.c" "$here/../h6/wifi_crypto_h6.c" -o "$out/join"
"$out/join"
