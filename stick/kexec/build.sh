#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# uboot-kexec.bin: the boot loader of stick/build.sh as something a running Linux can start with kexec, set to load bare
# metal from a stick. usage: stick/kexec/build.sh <u-boot tree built by stick/build.sh> <output folder>
set -e
here=$(cd "$(dirname "$0")" && pwd)
U=$1 out=$(realpath -m "$2")
mkdir -p "$out"; rm -rf "$out/u-boot"; cp -a "$U" "$out/u-boot"; cd "$out/u-boot"
python3 -I - "$here/../../fel/stick-boot.txt" <<'PY'
import sys
boot = open(sys.argv[1]).read()
# the screen first, so that what happens can be seen; then the files and the start, as stick-boot.txt has them
start = boot[boot.index('then usb start; if ') + len('then usb start; '):boot.rindex('; fi')]
assert start.startswith('if load usb ${thea_dev} 0x44000000') and start.endswith('; fi')
cmd = ('setenv thea_screen 1; thea_screen; setenv stdout serial,vidconsole; setenv stderr serial,vidconsole; '
       'echo === FROM LINUX ===; usb start; setenv thea_dev 0; ' + start)
lines = open('.config').read().split('\n')
at = [i for i, l in enumerate(lines) if l.startswith('CONFIG_BOOTCOMMAND=')]
lines[at[0]] = 'CONFIG_BOOTCOMMAND="%s"' % cmd.replace('\\', '\\\\').replace('"', '\\"')
open('.config', 'w').write('\n'.join(lines))
PY
export CROSS_COMPILE=aarch64-linux-gnu-
make olddefconfig >/dev/null
make -j"$(nproc)" u-boot.bin >"$out/make.log" 2>&1 || { tail -20 "$out/make.log"; exit 1; }
cp "$here/stub.S" .
aarch64-linux-gnu-gcc -nostdlib -static -Wl,-Ttext=0 -Wl,--build-id=none stub.S -o stub.elf
aarch64-linux-gnu-objcopy -O binary stub.elf "$out/uboot-kexec.bin"
ls -l "$out/uboot-kexec.bin"
