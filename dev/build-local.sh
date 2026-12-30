#!/bin/sh
# Build BareMetal1200's Emu68.img in WSL from a copy of the working tree (so the repository stays clean), with GCC 14.
# GitHub's build uses GCC 15. usage, in WSL: sh dev/build-local.sh
. "$(dirname "$0")/env.sh"
set -e
src=$BM
work=$HOME/baremetal-local
# "dev/build-local.sh qemu" makes Emu68-qemu.img for QEMU's virt machine: its serial port, and the display registers in RAM
[ "$1" = qemu ] && work=$HOME/baremetal-qemu
out=$LB
mkdir -p $work
# the sources fresh each time; the build folder stays, for quick rebuilds
rm -rf $work/tree
mkdir -p $work/tree
(cd $src && tar --exclude=.git --exclude=out --exclude=./Emu68 -cf - .) | (cd $work/tree && tar -xf -)
# Emu68 and its own submodules from git's stored files: LF line ends, nothing already patched
export_tree() {
  mkdir -p "$2"
  git -c safe.directory='*' -c core.autocrlf=false -C "$1" archive HEAD | tar -xf - -C "$2"
}
export_tree $src/Emu68 $work/tree/Emu68
(cd $src/Emu68 && git -c safe.directory='*' submodule --quiet foreach --recursive 'echo "$displaypath"') | while read -r m; do
  export_tree $src/Emu68/$m $work/tree/Emu68/$m
done
cd $work/tree
# text files may have Windows line ends here
find . -name '*.sh' -exec sed -i 's/\r$//' {} +
find h6 -type f -exec sed -i 's/\r$//' {} +
sed -i 's/-gcc-15)/-gcc-14)/; s/-g++-15)/-g++-14)/' Emu68/toolchains/*.cmake
rm -rf $work/out
git init -q Emu68
if [ "$1" = qemu ]; then
  sed -i 's/^#define UART0 .*/#define UART0       0x09000000UL/; s/while ((rd32le((intptr_t)io_base + UART_LSR) \& (1 << 5)) == 0) {}/(void)io_base;/' h6/support_h6.c
  sed -i 's/map_device(0x05000000);/map_device(0x09000000);/; s/0x0300160cUL/0x5e000000UL/; s/0x01101810UL/0x5e000004UL/; s/0x01100008UL/0x5e000008UL/' h6/start_h6.c
fi
sh build.sh $work/out > $work/build.log 2>&1 || { tail -30 $work/build.log; exit 1; }
name=Emu68.img
[ "$1" = qemu ] && name=Emu68-qemu.img
cp $work/out/Emu68.img $out/$name
ls -l $out/$name
