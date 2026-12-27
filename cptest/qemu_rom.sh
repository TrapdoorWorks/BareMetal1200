#!/bin/sh
set -e
cd "$(dirname "$0")"
m68k-linux-gnu-as -m68000 --register-prefix-optional qemu_rom.s -o rom.o
m68k-linux-gnu-ld -Ttext=0xf80000 -e _start rom.o -o rom.elf
m68k-linux-gnu-objcopy -O binary -j .text rom.elf rom.bin
truncate -s 262144 rom.bin
od -A x -t x1 -N 16 rom.bin
