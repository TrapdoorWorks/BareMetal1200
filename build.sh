#!/bin/sh
# Build Emu68 for the H6. Meant for the GitHub build (or a throwaway checkout): it applies h6/emu68.patch to the Emu68
# submodule and copies the H6 files into it.   usage: ./build.sh [output folder]
# Needs: cmake ninja device-tree-compiler xxd, gcc-15 and g++-15 for aarch64-linux-gnu and powerpc-linux-gnu.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=$(realpath -m "${1:-$here/out}")
src=$here/Emu68
git -C "$src" apply --reverse --check ../h6/emu68.patch 2>/dev/null || git -C "$src" apply ../h6/emu68.patch
mkdir -p "$src/src/h6" && cp "$here"/h6/*.c "$here"/h6/*.h "$src/src/h6/"
rm -rf "$src/src/h6/net" "$src/src/h6/lwip" && cp -r "$here/h6/net" "$here/h6/lwip" "$src/src/h6/"
rm -rf "$src/src/h6/api" && cp -r "$here/h6/api" "$src/src/h6/"
rm -rf "$src/src/h6/ftp" && cp -r "$here/h6/ftp" "$src/src/h6/"
# the AGA chip core
rm -rf "$src/src/aga" && cp -r "$here/aga/machine/core" "$src/src/aga"
# our fix to it, on the copy only (a Windows checkout has CRLF line ends, which the patch would not match)
sed -i 's/\r$//' "$src/src/aga/src/disk.c" "$src/src/aga/src/internal.h" "$src/src/aga/include/aga/chipset.h" \
  "$src/src/aga/src/custom.c"
git -C "$src" apply -p3 --directory=src/aga ../h6/aga-disk.patch
# and what is needed to save the disks' writes
git -C "$src" apply -p3 --directory=src/aga ../h6/aga-disk-save.patch
# and how many output lines actually hold picture, PAL vs NTSC
git -C "$src" apply -p3 --directory=src/aga ../h6/aga-video.patch
cmake -G Ninja -S "$src" -B "$out/build" -DCMAKE_BUILD_TYPE=Release -DTARGET=h6 \
  -DCMAKE_TOOLCHAIN_FILE="$src/toolchains/aarch64-linux-gnu.cmake"
cmake --build "$out/build"
gzip -dc "$out/build/Emu68.img.gz" > "$out/Emu68.img"
ls -l "$out/Emu68.img"
