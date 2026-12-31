#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/dosdir_h6.c on a PC: a fake Amiga sends it packets, on images made by sharetest/test.c. Needs a C compiler with
# the address and undefined behaviour sanitisers ($CC, cc or gcc; on Windows run it in WSL).
# usage: dirtest/run.sh [output folder [random packets]]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-/tmp/dirtest}
mkdir -p "$out"
cc=${CC:-$(command -v cc || command -v gcc)}
# the second build reads files in small pieces, so that reads of several pieces are common
for chunk in 0x8000 0x200; do
    "$cc" -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" -DCHUNK=$chunk \
        "$here/test.c" "$here/../h6/dosdir_h6.c" "$here/../h6/iso_h6.c" "$here/../h6/share_h6.c" "$here/teststore.c" "$here/../h6/store_h6.c" "$here/../h6/queue_h6.c" -o "$out/dirtest-$chunk"
    "$out/dirtest-$chunk" ${2:-}
done
