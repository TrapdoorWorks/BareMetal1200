#!/bin/sh
# Assemble bars.s into an Amiga hunk file, padded to 4096 bytes (fel/uEnv-emu68.txt says that size).
# Needs binutils-m68k-linux-gnu. Usage: m68k/build.sh [output folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/../out}
mkdir -p "$out"
m68k-linux-gnu-as -m68000 -o "$out/bars.o" "$here/bars.s"
m68k-linux-gnu-objcopy -O binary -j .text "$out/bars.o" "$out/bars.bin"
long() { printf "$(printf '\\%03o\\%03o\\%03o\\%03o' $(($1 >> 24 & 255)) $(($1 >> 16 & 255)) $(($1 >> 8 & 255)) $(($1 & 255)))"; }
n=$(($(wc -c < "$out/bars.bin") / 4))
{
    # header: one hunk, its size; then the code; then the end mark
    for v in 0x3f3 0 1 0 0 $n 0x3e9 $n; do long $v; done
    cat "$out/bars.bin"
    long 0x3f2
} > "$out/bars.hunk"
truncate -s 4096 "$out/bars.hunk"
rm "$out/bars.o" "$out/bars.bin"
echo "$out/bars.hunk: $((n * 4)) bytes of code"
