#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test h6/stick_h6.c on a PC against whole-stick images: exFAT with the file in one piece, exFAT with it in many, and
# FAT32. After the writes the file system's own checker must be happy, the drive must hold what was written, and the
# other files must be as they were. Needs exfatprogs, exfat-fuse, dosfstools, mtools and python3.
# usage: idetest/stick.sh drive.vhd [work folder]        (a fixed VHD: stick/make-drive.py makes one)
set -e
here=$(cd "$(dirname "$0")" && pwd)
drive=$(realpath "$1")
work=${2:-$HOME/sticktest}
rm -rf "$work"
mkdir -p "$work/mount"
cd "$work"
gcc -O2 -Wall -Wextra -I"$here/../h6" "$here/stick.c" "$here/../h6/stick_h6.c" -o stick
head -c 300000 /dev/urandom > other

# exfat-fuse 1.4 run by an ordinary user passes fusermount3 "user=" and "blkdev" options that it refuses. Take them out of the
# arguments on the way; the mount is still made by fusermount3, with no more rights than before.
cat > strip.c <<'END'
#define _GNU_SOURCE
#include <dlfcn.h>
#include <string.h>
static void drop(char *argument, const char *option)
{
    char *p = argument;
    while ((p = strstr(p, option))) {
        if (p != argument && p[-1] != ',') {
            p++;
            continue;
        }
        char *end = strchr(p, ',');
        if (end)
            memmove(p, end + 1, strlen(end));
        else
            *(p == argument ? p : p - 1) = 0;
    }
}
static void strip(char *const *argv)
{
    for (; *argv; argv++) {
        drop(*argv, "user=");
        drop(*argv, "blkdev");
        drop(*argv, "blksize=");
    }
}
int execv(const char *path, char *const argv[])
{
    strip(argv);
    return ((int (*)(const char *, char *const *))dlsym(RTLD_NEXT, "execv"))(path, argv);
}
int execvp(const char *path, char *const argv[])
{
    strip(argv);
    return ((int (*)(const char *, char *const *))dlsym(RTLD_NEXT, "execvp"))(path, argv);
}
END
gcc -shared -fPIC strip.c -o strip.so -ldl
mountx() { LD_PRELOAD="$work/strip.so" mount.exfat-fuse -o umask=0 "$@" > /dev/null; }

# $1: the finished file system; a partition table in front of it, as on a stick from a shop
whole() {
    rm -f disk.img
    truncate -s $(($(stat -c %s "$1") + 1048576)) disk.img
    python3 - "$2" <<'END'
import struct, sys, os
entry = bytes(4) + bytes([int(sys.argv[1], 16)]) + bytes(3) + struct.pack('<II', 2048, os.path.getsize('disk.img') // 512 - 2048)
with open('disk.img', 'r+b') as f:
    f.seek(446)
    f.write(entry)
    f.seek(510)
    f.write(b'\x55\xaa')
END
    dd if="$1" of=disk.img bs=1M seek=1 conv=notrunc status=none
}

unwhole() {
    dd if="$1" of="$2" bs=1M skip=1 status=none
}

exfat() {
    name=$1
    truncate -s 400M fs.img
    mkfs.exfat -q -c 32K fs.img > /dev/null
    mountx fs.img mount
    mkdir mount/baremetal
    cp other mount/keep.bin
    if [ "$2" = pieces ]; then
        # fill the stick, then free every other file: what is written next has to go into the holes
        i=0
        while [ $i -lt 392 ]; do head -c 1000000 /dev/zero > mount/fill$i; i=$((i + 1)); done
        dd if=/dev/zero of=mount/rest bs=1M status=none 2>/dev/null || true
        rm mount/rest
        i=0
        while [ $i -lt 392 ]; do rm mount/fill$i; i=$((i + 2)); done
        rm -f mount/fill1[0-9][0-9]
    fi
    cp "$drive" mount/baremetal/drive.vhd
    cp other mount/baremetal/after.bin
    fusermount -u mount
    whole fs.img 7
    ./stick disk.img "$drive" after.img expected.vhd
    unwhole after.img after-fs.img
    fsck.exfat -n after-fs.img > fsck.txt 2>&1 || { cat fsck.txt; exit 1; }
    mountx -o ro after-fs.img mount
    cmp mount/baremetal/drive.vhd expected.vhd
    cmp mount/keep.bin other
    cmp mount/baremetal/after.bin other
    fusermount -u mount
    echo "$name: passed"
    rm -f fs.img disk.img after.img after-fs.img
}

exfat "exFAT, one piece" whole
exfat "exFAT, many pieces" pieces

truncate -s 400M fs.img
mkfs.vfat -F 32 fs.img > /dev/null
export MTOOLS_SKIP_CHECK=1
mmd -i fs.img ::baremetal
mcopy -i fs.img other ::keep.bin
mcopy -i fs.img "$drive" ::baremetal/drive.vhd
whole fs.img c
./stick disk.img "$drive" after.img expected.vhd
unwhole after.img after-fs.img
fsck.vfat -n after-fs.img > fsck.txt 2>&1 || { cat fsck.txt; exit 1; }
mcopy -i after-fs.img ::baremetal/drive.vhd got.vhd
mcopy -i after-fs.img ::keep.bin got.bin
cmp got.vhd expected.vhd
cmp got.bin other
echo "FAT32: passed"
rm -f fs.img disk.img after.img after-fs.img got.vhd got.bin expected.vhd
