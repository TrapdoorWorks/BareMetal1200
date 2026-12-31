#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test the hard files with no partition table (h6/stick_h6.c) on a PC: what the Amiga is shown is read back by amitools,
# which finds the partition and the files in it. Needs dosfstools, mtools, python3 and amitools (xdftool, rdbtool).
# usage: idetest/bare.sh [work folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
work=${1:-$HOME/baretest}
PATH=$PATH:$HOME/.local/bin
rm -rf "$work"
mkdir -p "$work"
cd "$work"
gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" "$here/bare.c" \
    "$here/../h6/stick_h6.c" "$here/../h6/config_h6.c" "$here/../h6/share_h6.c" -o bare
printf "\021\024\116\371\000\370\000\322" > kick.rom
truncate -s 524288 kick.rom
head -c 300000 /dev/urandom > file

# a stick with one hard file; $1: the file, $2: the size of its partition or 0
try() {
    rm -f stick.img
    truncate -s 80M stick.img
    mkfs.vfat -F 32 stick.img > /dev/null
    mmd -i stick.img ::baremetal
    mcopy -i stick.img kick.rom "$1" ::baremetal/
    printf '%s: ' "$1"
    ./bare stick.img "$1" "$2" shown.img
    [ "$2" != 0 ] || return 0
    rdbtool shown.img info > info
    grep -q "HF1" info
    rm -f back
    xdftool shown.img open part=HF1 + read file back
    cmp file back
}
make() { xdftool "$1" create chs="$2" + format Work "$3" + write file > /dev/null; }

make usual.hdf 640,1,32 ffs                     # 10 MB, as WinUAE lays them out
try usual.hdf 20480
make old.hdf 640,1,32 ofs
try old.hdf 20480
make intl.hdf 1280,1,32 ffs+intl
try intl.hdf 40960
cp usual.hdf more.hdf                           # a rest that is no whole cylinder
head -c 5120 /dev/zero >> more.hdf
try more.hdf 20480
make uneven.hdf 20490,1,1 ffs                   # formatted to the last sector
try uneven.hdf 20490
make heads.hdf 21,16,63 ffs                     # cylinders as a real drive has them
head -c 5120 /dev/zero >> heads.hdf
try heads.hdf 21168

# what cannot be had
cp usual.hdf root.hdf                           # no root block where it should be
dd if=/dev/zero of=root.hdf bs=512 seek=10240 count=1 conv=notrunc status=none
try root.hdf 0
cp usual.hdf kind.hdf                           # another file system
printf 'PFS\003' | dd of=kind.hdf conv=notrunc status=none
try kind.hdf 0
cp usual.hdf long.hdf                           # far more behind it than fits any size
head -c 1048576 /dev/zero >> long.hdf
try long.hdf 0
echo "bare: OK"
