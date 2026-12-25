#!/bin/sh
# Assemble each .s here into an Amiga hunk file, padded to 4096 bytes (fel/uEnv-emu68.txt says that size), and each
# amiga/*.s into a program for the Amiga shell (not padded).
# Needs binutils-m68k-linux-gnu. Usage: m68k/build.sh [output folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/../out}
mkdir -p "$out"
long() { printf "$(printf '\\%03o\\%03o\\%03o\\%03o' $(($1 >> 24 & 255)) $(($1 >> 16 & 255)) $(($1 >> 8 & 255)) $(($1 & 255)))"; }
for s in "$here"/*.s "$here"/amiga/*.s; do
    name=$(basename "$s" .s)
    case $s in */amiga/*) kind=amiga; name=$name-amiga ;; *) kind=kit ;; esac
    m68k-linux-gnu-as -m68020 -o "$out/$name.o" "$s"
    m68k-linux-gnu-objcopy -O binary -j .text "$out/$name.o" "$out/$name.bin"
    # the hunk file has no relocations: the code must not use any absolute address
    if m68k-linux-gnu-objdump -r "$out/$name.o" | grep -q R_68K; then echo "$name.s needs relocations"; exit 1; fi
    n=$(($(wc -c < "$out/$name.bin") / 4))
    [ $kind = amiga ] || [ $((n * 4 + 36)) -le 4096 ] || { echo "$name.s is too big"; exit 1; }
    {
        # header: one hunk, its size; then the code; then the end mark
        for v in 0x3f3 0 1 0 0 $n 0x3e9 $n; do long $v; done
        cat "$out/$name.bin"
        long 0x3f2
    } > "$out/$name.hunk"
    [ $kind = amiga ] || truncate -s 4096 "$out/$name.hunk"
    rm "$out/$name.o" "$out/$name.bin"
    [ $kind = kit ] || mv "$out/$name.hunk" "$out/$name"
    [ $kind = kit ] && echo "$out/$name.hunk: $((n * 4)) bytes of code" || echo "$out/$name: $((n * 4)) bytes of code"
done
# the stand-in ROM, for testing how a Kickstart is started: the code, then zeroes up to 256 KB
m68k-linux-gnu-as -m68020 -o "$out/testrom.o" "$here/rom/testrom.s"
m68k-linux-gnu-objcopy -O binary -j .text "$out/testrom.o" "$out/testrom.rom"
if m68k-linux-gnu-objdump -r "$out/testrom.o" | grep -q R_68K; then echo "testrom.s needs relocations"; exit 1; fi
truncate -s 262144 "$out/testrom.rom"
rm "$out/testrom.o"
echo "$out/testrom.rom"
# the test disk: a boot block with its checksum, "THEA" in the middle of the disk, zeroes everywhere else
m68k-linux-gnu-as -m68020 -o "$out/testboot.o" "$here/disk/testboot.s"
m68k-linux-gnu-objcopy -O binary -j .text "$out/testboot.o" "$out/testboot.bin"
if m68k-linux-gnu-objdump -r "$out/testboot.o" | grep -q R_68K; then echo "testboot.s needs relocations"; exit 1; fi
[ "$(wc -c < "$out/testboot.bin")" -le 1024 ] || { echo "testboot.s is too big"; exit 1; }
truncate -s 1024 "$out/testboot.bin"
# the checksum: all 256 long words added, each carry added back in, then inverted
sum=0
set -- $(od -An -v -tu1 "$out/testboot.bin")
while [ $# -ge 4 ]; do
    sum=$((sum + ($1 << 24) + ($2 << 16) + ($3 << 8) + $4))
    [ $sum -le 4294967295 ] || sum=$((sum - 4294967295))
    shift 4
done
{ head -c 4 "$out/testboot.bin"; long $((4294967295 - sum)); tail -c +9 "$out/testboot.bin"; } > "$out/testdisk.adf"
truncate -s 450560 "$out/testdisk.adf"
printf 'THEA' >> "$out/testdisk.adf"
truncate -s 901120 "$out/testdisk.adf"
rm "$out/testboot.o" "$out/testboot.bin"
echo "$out/testdisk.adf"
