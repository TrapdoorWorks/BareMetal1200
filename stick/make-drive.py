#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Make the hard drive for the stick: a dynamic (sparse) VHD written out whole, as a fixed VHD. Bare metal writes into
the file and cannot make it grow, so it needs all of it. Amiga Forever and WinUAE read a fixed VHD as before.

usage: make-drive.py thea1200_system.vhd E:/baremetal/drive.vhd"""
import struct
import sys

d = open(sys.argv[1], 'rb').read()
be = lambda o, n=4: int.from_bytes(d[o:o + n], 'big')
if d[:8] != b'conectix' or be(60) != 3 or d[512:520] != b'cxsparse':
    sys.exit('not a dynamic VHD')
size, bat, entries, block = be(48, 8), be(512 + 16, 8), be(512 + 28), be(512 + 32)
bitmap = (block // 512 // 8 + 511) // 512 * 512

footer = bytearray(d[:512])
footer[16:24] = b'\xff' * 8                     # a fixed disk has no further header
footer[60:64] = struct.pack('>I', 2)
footer[64:68] = bytes(4)
footer[64:68] = struct.pack('>I', ~sum(footer) & 0xffffffff)

with open(sys.argv[2], 'wb') as out:
    for i in range((size + block - 1) // block):
        at = be(bat + 4 * i) if i < entries else 0xffffffff
        part = bytes(block) if at == 0xffffffff else d[at * 512 + bitmap:at * 512 + bitmap + block]
        out.write(part[:size - i * block])
    out.write(footer)
print('%s: %d MB' % (sys.argv[2], size >> 20))
