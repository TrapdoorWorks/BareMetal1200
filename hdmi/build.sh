#!/bin/bash
# The boot loader with HDMI, for starting over FEL: trapdoor-linux's boot chain plus the files here.
# usage: hdmi/build.sh [output folder]     Writes nothing to any machine.
# Needs what trapdoor-linux's boot/build.sh needs.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=$(realpath -m "${1:-$here/../out/hdmi}")
TRAPDOOR_REPO=${TRAPDOOR_REPO:-https://github.com/TrapdoorWorks/trapdoor-linux.git}
TRAPDOOR_COMMIT=4493b78d82780eacbcc3c07eafc61039cabe3067
T=$out/trapdoor-linux
rm -rf "$T"; mkdir -p "$out"
git clone -q "$TRAPDOOR_REPO" "$T"
git -C "$T" checkout -q $TRAPDOOR_COMMIT
mkdir -p "$T/boot/u-boot/new/drivers/video"
cp "$here/thea_h6_video.c" "$T/boot/u-boot/new/drivers/video/"
cp "$here/u-boot-h6-hdmi.patch" "$T/boot/u-boot/0099-h6-hdmi.patch"
# USB sticks are often exFAT, and the boot loader reads bare metal from one
sed -i 's/--disable ENV_IS_IN_FAT/--disable ENV_IS_IN_FAT --enable FS_EXFAT/' "$T/boot/build.sh"
bash "$T/boot/build.sh" "$out/work"
# a driver that was configured out would build fine and show nothing
grep -q '^CONFIG_VIDEO_THEA_H6=y' "$out/work/boot/out/u-boot.config" || { echo "the HDMI driver is not in this build"; exit 1; }
grep -q '^CONFIG_FS_EXFAT=y' "$out/work/boot/out/u-boot.config" || { echo "exFAT is not in this build"; exit 1; }
cp "$out/work/boot/out/u-boot-fel.bin" "$out/"
ls -l "$out/u-boot-fel.bin"
