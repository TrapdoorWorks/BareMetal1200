#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/iso_h6.c on a PC. Needs a C compiler with the address and undefined behaviour sanitisers ($CC, cc or gcc; on
# Windows run it in WSL).   usage: isotest/run.sh [output folder [a real .iso to read through]]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-/tmp/isotest}
mkdir -p "$out"
cc=${CC:-$(command -v cc || command -v gcc)}
"$cc" -O1 -g -Wall -Wextra -D_FILE_OFFSET_BITS=64 -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" \
    "$here/test.c" "$here/../h6/iso_h6.c" -o "$out/isotest"
"$out/isotest"
[ -z "$2" ] || "$out/isotest" "$2"
