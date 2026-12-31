#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test on a PC the new hard drives and the VHDs of files without a partition table (h6/write_h6.c): made on a stick's
# image and read back by amitools, which finds the table, the volume and its free blocks, and puts files on it. Needs
# dosfstools, mtools, python3 and amitools (xdftool, rdbtool); mkfs.exfat and fsck.exfat for that half.
# usage: writetest/drives.sh [work folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
work=${1:-$HOME/drivestest}
PATH=$PATH:$HOME/.local/bin:/usr/sbin:/sbin
rm -rf "$work"
mkdir -p "$work"
cd "$work"
gcc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../h6" "$here/drives.c" \
    "$here/../h6/write_h6.c" "$here/../h6/share_h6.c" -o drives
head -c 3000000 /dev/urandom > file

sound() {       # the stick's image $1 of kind $2
    if [ "$2" = exfat ]; then fsck.exfat -n "$1" > "$1.fsck" 2>&1; else fsck.vfat -n "$1" > "$1.fsck" 2>&1; fi ||
        { cat "$1.fsck"; exit 1; }
}

use() {         # drive $1 of $2 bytes with the volume $3: what is free, then a file onto it and back
    head -c "$2" "$1" > "$1.d"
    rdbtool "$1.d" info > "$1.info"
    grep -q DH0 "$1.info"
    xdftool "$1.d" open part=DH0 + info > "$1.free"
    xdftool "$1.d" open part=DH0 + list > "$1.list"
    grep -q "^$3 .*VOLUME" "$1.list" || { cat "$1.list"; exit 1; }
    [ "$4" = full ] || cmp "$1.free" "$1.want"
    xdftool "$1.d" open part=DH0 + makedir D + write file D/again
    xdftool "$1.d" open part=DH0 + read D/again "$1.back"
    cmp file "$1.back"
}

new() {         # $1 fat32 or exfat, $2 MB, $3 vhd or hdf, $4 ready or table
    n=$1-$2-$3-$4
    truncate -s $(($2 + 200))M "$n.img"
    if [ "$1" = exfat ]; then mkfs.exfat "$n.img"; else mkfs.vfat -F 32 "$n.img"; fi > /dev/null
    ./drives "$n.img" new Games.$3 "$2" $3 $4
    sound "$n.img" "$1"
    ./drives "$n.img" get Games.$3 "$n"
    bytes=$(($2 * 1048576))
    if [ $3 = vhd ]; then
        [ "$(stat -c %s "$n")" = $((bytes + 512)) ]
        [ "$(tail -c 512 "$n" | head -c 8)" = conectix ]
    else
        [ "$(stat -c %s "$n")" = $bytes ]
    fi
    if [ $4 = ready ]; then
        # the same volume as amitools formats
        cyls=$(($2 * 2048 / 1008 * 1008 / 512))
        rm -f "$n.ref"
        rdbtool "$n.ref" create chs=$cyls,16,32 + init rdb_cyls=2 + add name=DH0 start=2 end=$((cyls - 1)) dostype=DOS3 > /dev/null
        xdftool "$n.ref" open part=DH0 + format Games intl+ffs + info > "$n.want"
        use "$n" $bytes Games
    else
        rdbtool "$n" info > "$n.info"
        ! grep -q Partition "$n.info"
        [ "$(tr -d '\0' < "$n" | head -c 4)" = RDSK ]
    fi
    rm -f "$n" "$n".*
    echo "new $n: ok"
}

around() {      # $1 a name, $2 a stick's sectors per cluster or exfat, $3 its MB, $4 the geometry, $5 the file system, $6 more bytes
    n=$1
    xdftool "$n.hdf" create chs="$4" + format Work "$5" + write file > /dev/null
    truncate -s +"$6" "$n.hdf"
    truncate -s "$3"M "$n.img"
    if [ "$2" = exfat ]; then mkfs.exfat "$n.img"; else mkfs.vfat -F 32 -s "$2" "$n.img"; fi > /dev/null
    if [ "$2" = exfat ]; then
        ./drives "$n.img" put one.hdf "$n.hdf"          # in one piece
    else
        # in pieces: every other one of many small files goes first
        mkdir -p "$n.bits"
        for i in $(seq 100 219); do head -c 20000 file > "$n.bits/$i"; done
        mcopy -i "$n.img" "$n.bits"/* ::
        for i in $(seq 100 2 219); do echo ::$i; done | xargs mdel -i "$n.img"
        # mtools looks from where it last was: from the start instead
        mcopy -i "$n.img" "$n.hdf" ::one.hdf
    fi
    ./drives "$n.img" vhd one.hdf one.vhd
    sound "$n.img" "$2"
    ./drives "$n.img" get one.hdf "$n.same"
    cmp "$n.hdf" "$n.same"
    ./drives "$n.img" get one.vhd "$n"
    size=$(($(stat -c %s "$n") - 512))
    [ $((size % 516096)) = 0 ]
    [ "$(tail -c 512 "$n" | head -c 8)" = conectix ]
    head -c $size "$n" > "$n.first"
    xdftool "$n.first" open part=DH0 + read file "$n.back"
    cmp file "$n.back"
    use "$n" $size Work full
    rm -rf "$n" "$n".*
    echo "around $n: ok"
}

refused() {     # the hard file $1 is not converted, and $2 says why
    rm -f no.img
    truncate -s 100M no.img
    mkfs.vfat -F 32 no.img > /dev/null
    mcopy -i no.img "$1" ::one.hdf
    ! ./drives no.img vhd one.hdf one.vhd > said
    grep -q "$2" said || { cat said; exit 1; }
    ! mdir -i no.img ::one.vhd > /dev/null 2>&1
    echo "$1 is refused: ok"
}

# side by side, as they share nothing but the program and the file they put on the drives
all=
go() { ( "$@" ) > "$(echo "$*" | tr ' ,+' '----').log" 2>&1 & all="$all $!"; }
go new fat32 100 vhd ready
go new fat32 250 hdf ready
go new exfat 100 hdf ready
go new exfat 2000 vhd ready
go new fat32 1000 vhd ready
go new fat32 100 vhd table
go new exfat 100 hdf table
bad=0
for i in $all; do wait $i || bad=1; done
all=
go around usual 1 80 640,1,32 ffs 0
go around ofs 8 400 640,1,32 ofs 0
go around rest 8 400 1280,1,32 ffs+intl 5120
go around uneven 64 2600 20490,1,1 ffs 0
go around heads 8 400 21,16,63 ffs 5120
go around exfat exfat 200 640,1,32 ffs 0
go around exfatodd exfat 200 20491,1,1 ofs 512
for i in $all; do wait $i || bad=1; done
cat new*.log around*.log
[ $bad = 0 ] || { echo "drives: FAILED"; exit 1; }

xdftool plain.hdf create chs=640,1,32 + format Work ffs > /dev/null
cp plain.hdf root.hdf
dd if=/dev/zero of=root.hdf bs=512 seek=10240 count=1 conv=notrunc status=none
refused root.hdf "not the Amiga's own"
cp plain.hdf kind.hdf
printf 'DOS\011' | dd of=kind.hdf conv=notrunc status=none
refused kind.hdf "not the Amiga's own"
head -c 5000000 file > other.hdf
refused other.hdf "not one without a table"
echo "drives: OK"
