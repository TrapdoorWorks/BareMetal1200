#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/secret_h6.c on a PC.   usage: secrettest/run.sh
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
gcc -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$here/../h6" "$here/test.c" "$here/../h6/secret_h6.c" \
    -o "$out/test"
"$out/test" "$out/wifi.txt"
if command -v python3 >/dev/null && command -v openssl >/dev/null; then
    python3 "$here/check.py" "$out/wifi.txt"
fi
