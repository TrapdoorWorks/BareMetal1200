#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Two hard drive files and blank ones through h6/stick_h6.c on a PC, on FAT32 with one file in many pieces, and on
# exFAT. After the writes the file system's checker must be happy and every file must hold what it should. Each run
# works in a new folder under /tmp and leaves it there.
# Needs exfatprogs, exfat-fuse, dosfstools, mtools and python3.   usage: idetest/twostick.sh
set -e
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d /tmp/twostick.XXXXXX)
cd "$work"
mkdir mount files expect got
gcc -O2 -Wall -Wextra -fsanitize=address,undefined -I"$here/../h6" "$here/twostick.c" "$here/../h6/stick_h6.c" \
    "$here/../h6/share_h6.c" -o twostick

python3 - <<'END'
import os, struct
def put(path, d):
    open(path, 'wb').write(d)
def make(name, sectors, at={}):
    d = bytearray(sectors * 512)
    for off, b in at.items():
        d[off:off + len(b)] = b
    put('files/' + name, d)
    return d
a = make('a.hdf', 8192, {1024: b'RDSK'})
b = bytearray(os.urandom(8192 * 512)); b[:512] = b'RDSK' + bytes(508)
put('files/b.hdf', b)
make('blank.hdf', 4096)
make('nordb.hdf', 4096, {0: os.urandom(8192)})
make('dos.hdf', 4096, {0: b'DOS\3'})
make('late.hdf', 4096, {2047 * 512 + 9: b'x'})
make('tiny.hdf', 1007)
make('least.hdf', 1008)
footer = b'conectix' + bytes(52) + struct.pack('>I', 2) + bytes(512 - 64)
put('files/blank.vhd', bytes(4096 * 512) + footer)
# what every file must hold afterwards
for name in os.listdir('files'):
    put('expect/' + name, open('files/' + name, 'rb').read())
for name, d, seed in (('a.hdf', a, 10), ('b.hdf', b, 50)):
    for i, at in enumerate((100, 1000, 4003, 8192 - 64)):
        d[at * 512:(at + 64) * 512] = bytes((k * 7 + seed + i + (k >> 9)) & 255 for k in range(64 * 512))
    put('expect/' + name, d)
END

check() {
    for f in expect/*; do cmp "$1/${f#expect/}" "$f"; done
}

export MTOOLS_SKIP_CHECK=1
truncate -s 128M fat.img
mkfs.vfat -F 32 -s 1 fat.img > /dev/null
# fill the whole volume, then free every other small file: b.hdf has to go into the holes
head -c 200000 /dev/zero > fill
i=0; while [ $i -lt 300 ]; do mcopy -i fat.img fill ::fill$i; i=$((i + 1)); done
free=$(mdir -i fat.img :: | tail -2 | tr -d ' ' | sed -n 's/bytesfree//p')
head -c $free /dev/zero > rest
mcopy -i fat.img rest ::rest
i=0; while [ $i -lt 300 ]; do mdel -i fat.img ::fill$i; i=$((i + 2)); done
mcopy -i fat.img files/b.hdf ::b.hdf
for f in files/*; do [ $f = files/b.hdf ] || mcopy -i fat.img $f ::${f#files/}; done
echo "b.hdf is in $(mshowfat -i fat.img ::b.hdf | grep -o '<[^>]*>' | wc -l) pieces"
./twostick fat.img fat-after.img
fsck.vfat -n fat-after.img > fsck.txt 2>&1 || { cat fsck.txt; exit 1; }
for f in expect/*; do mcopy -i fat-after.img ::${f#expect/} got/; done
check got
echo "FAT32: passed"

# exfat-fuse 1.4 as an ordinary user: see stick.sh
cat > strip.c <<'END'
#define _GNU_SOURCE
#include <dlfcn.h>
#include <string.h>
static void drop(char *argument, const char *option)
{
    char *p = argument;
    while ((p = strstr(p, option))) {
        if (p != argument && p[-1] != ',') { p++; continue; }
        char *end = strchr(p, ',');
        if (end) memmove(p, end + 1, strlen(end));
        else *(p == argument ? p : p - 1) = 0;
    }
}
static void strip(char *const *argv)
{
    for (; *argv; argv++) { drop(*argv, "user="); drop(*argv, "blkdev"); drop(*argv, "blksize="); }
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
truncate -s 64M ex.img
mkfs.exfat -q -c 4K ex.img > /dev/null
mountx ex.img mount
cp files/* mount/
fusermount -u mount
./twostick ex.img ex-after.img
fsck.exfat -n ex-after.img > fsck.txt 2>&1 || { cat fsck.txt; exit 1; }
mountx -o ro ex-after.img mount
check mount
fusermount -u mount
echo "exFAT: passed"
echo "work folder: $work"
