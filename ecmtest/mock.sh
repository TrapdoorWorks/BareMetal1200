#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/ecm_h6.c on a PC against a pretend adapter, with the address sanitiser.   usage: ecmtest/mock.sh [out folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-/tmp/ecmtest}
mkdir -p "$out"
${CC:-gcc} -O2 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" \
    "$here/mock.c" "$here/../h6/ecm_h6.c" -o "$out/mock"
"$out/mock"
