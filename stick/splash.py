"""Make thea_splash_data.h for the boot loader from the 1920x1080 picture.   usage: splash.py <splash.raw.xz> <out.h>"""
import gzip
import lzma
import sys

W, H = 1280, 720
src = lzma.decompress(open(sys.argv[1], 'rb').read())
assert len(src) == 1920 * 1080 * 4

# two thirds of the size: every screen pixel is the average of the picture under it, weights 2:1 across and down
out = bytearray(W * H * 4)
taps = [[(x * 3 // 2, 2 - x % 2), (x * 3 // 2 + 1, 1 + x % 2)] for x in range(W)]
for y in range(H):
    rows = [(y * 3 // 2, 2 - y % 2), (y * 3 // 2 + 1, 1 + y % 2)]
    for x in range(W):
        at = 4 * (y * W + x)
        for c in range(3):
            out[at + c] = (sum(src[4 * (sy * 1920 + sx) + c] * wx * wy for sy, wy in rows for sx, wx in taps[x]) + 4) // 9

packed = gzip.compress(bytes(out), 9, mtime=0)
# the share of the picture still in view, 0.015 at the end, in 65 steps, 16.16
scale = [round(65536 * 0.015 ** (i / 64)) for i in range(65)]


def rows(values, per):
    return '\n'.join('\t' + ' '.join('%s,' % v for v in values[i:i + per]) for i in range(0, len(values), per))


open(sys.argv[2], 'w', newline='\n').write(
    '/* made by splash.py */\n'
    'static const unsigned int splash_scale[65] = {\n%s\n};\n'
    'static const unsigned char splash_gz[%d] = {\n%s\n};\n' % (rows(scale, 8), len(packed), rows(list(packed), 20)))
print('picture packed to', len(packed), 'bytes')
