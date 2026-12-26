#!/bin/sh
# Assemble bsdsocket.s and write it as ../bsdsocket_rom.h. The header is in the repository, as CI has no Amiga assembler.
# Needs vasmm68k_mot, on the path or in /opt/amiga/bin, and python3.
set -e
cd "$(dirname "$0")"
vasm=$(command -v vasmm68k_mot || echo /opt/amiga/bin/vasmm68k_mot)
rom=$(mktemp)
"$vasm" -quiet -Fbin -m68000 -o "$rom" bsdsocket.s
python3 -I - "$rom" > ../bsdsocket_rom.h <<'END'
import sys
d = open(sys.argv[1], 'rb').read()
print('/* made from bsdsocket/bsdsocket.s by bsdsocket/build.sh: do not edit */')
print('static const uint8_t bsdsocket_rom[%d] = {' % len(d))
for i in range(0, len(d), 16):
    print('    ' + ''.join('0x%02x, ' % b for b in d[i:i + 16]).rstrip())
print('};')
END
rm -f "$rom"
