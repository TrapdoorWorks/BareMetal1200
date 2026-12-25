#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/share_h6.c on a PC, on images the test builds itself. Needs a C compiler: $CC, cc or gcc, or in Git Bash on
# Windows Visual Studio. The address sanitiser is on.    usage: sharetest/run.sh [output folder [fuzz rounds]]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-/tmp/sharetest}
mkdir -p "$out"

cc=${CC:-$(command -v cc || command -v gcc || true)}
if [ -n "$cc" ]; then
    "$cc" -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" \
        "$here/test.c" "$here/../h6/share_h6.c" -o "$out/sharetest"
    "$out/sharetest" ${2:-}
    exit
fi

vswhere="/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe"
[ -x "$vswhere" ] || { echo "no C compiler found" >&2; exit 1; }
vs=$("$vswhere" -latest -products '*' -property installationPath | tr -d '\r')
cp "$here/test.c" "$here/../h6/share_h6.c" "$here/../h6/share_h6.h" "$out"
printf '@echo off\r\ncall "%s\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\ncd /d "%%~dp0"\r\ncl /nologo /W3 /O1 /Zi /fsanitize=address /D_CRT_SECURE_NO_WARNINGS test.c share_h6.c /Fesharetest.exe || exit /b 1\r\n.\\sharetest.exe %%*\r\n' \
    "$vs" > "$out/build.bat"
# the batch file is named to cmd by its Windows path
MSYS2_ARG_CONV_EXCL='*' cmd /c "$(cygpath -w "$out/build.bat")" ${2:-}
