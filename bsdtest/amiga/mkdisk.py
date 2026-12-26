# SPDX-License-Identifier: GPL-2.0-only
# A bootable 880 KB disk image that runs one program without AmigaDOS: see boot.s.
# usage: mkdisk.py program(hunk) out.adf
import struct, subprocess, sys, os, tempfile

def hunks(path):
    d = open(path, 'rb').read()
    at = [0]
    def long():
        v = struct.unpack_from('>I', d, at[0])[0]
        at[0] += 4
        return v
    assert long() == 0x3f3 and long() == 0
    n = long(); long(); long()
    sizes = [(long() & 0x3fffffff) * 4 for _ in range(n)]
    base, where = [], 0
    for s in sizes:
        base.append(where)
        where += s
    image, relocs, i = bytearray(where), [], 0
    while at[0] < len(d):
        kind = long() & 0x3fffffff
        if kind in (0x3e9, 0x3ea):
            size = long() * 4
            image[base[i]:base[i] + size] = d[at[0]:at[0] + size]
            at[0] += size
        elif kind == 0x3eb:
            long()
        elif kind == 0x3ec:
            while True:
                count = long()
                if not count:
                    break
                target = long()
                for _ in range(count):
                    off = base[i] + long()
                    v = struct.unpack_from('>I', image, off)[0]
                    relocs.append((off, target, v))
        elif kind == 0x3f0:
            while True:
                count = long()
                if not count:
                    break
                at[0] += count * 4 + 4
        elif kind == 0x3f1:
            at[0] += long() * 4
        elif kind == 0x3f2:
            i += 1
        else:
            raise SystemExit('hunk %x' % kind)
    for off, target, v in relocs:
        struct.pack_into('>I', image, off, (v + base[target]) & 0xffffffff)
    return image, [r[0] for r in relocs]

image, relocs = hunks(sys.argv[1])
body = struct.pack('>%dI' % len(relocs), *relocs) + bytes(image)
sectors = (12 + len(body) + 511) // 512
body = struct.pack('>III', sectors, 0, len(relocs)) + body
here = os.path.dirname(os.path.abspath(__file__))
with tempfile.TemporaryDirectory() as t:
    obj, raw = t + '/boot.o', t + '/boot.bin'
    subprocess.check_call(['/opt/amiga/bin/m68k-amigaos-as', '--defsym', 'SECTORS=%d' % sectors, '--defsym', 'BSS=4096',
                           os.path.join(here, 'boot.s'), '-o', obj])
    subprocess.check_call(['/opt/amiga/bin/m68k-amigaos-objcopy', '-O', 'binary', '-j', '.text', obj, raw])
    boot = bytearray(open(raw, 'rb').read().ljust(1024, b'\0'))
assert len(boot) == 1024
total = 0
for (v,) in struct.iter_unpack('>I', boot):
    total += v
    total = (total & 0xffffffff) + (total >> 32)
struct.pack_into('>I', boot, 4, ~total & 0xffffffff)
disk = bytes(boot) + body
open(sys.argv[2], 'wb').write(disk.ljust(901120, b'\0'))
print('%d bytes, %d relocations, %d sectors' % (len(image), len(relocs), sectors))
