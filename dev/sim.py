# replay a trace of stick commands through the read cache of usb_h6.c
import sys, collections
for f in sys.argv[1:]:
    cmds = [(l.split()[0], int(l.split()[1]), int(l.split()[2])) for l in open(f)]
    r = [c for c in cmds if c[0] == 'r']
    print(f, 'reads', len(r), 'writes', len(cmds) - len(r), 'read sizes', collections.Counter(c[2] for c in r).most_common(6))
    for size, most in ((512, 32), (512, 128), (4096, 128), (16384, 128)):
        tag = {}; miss = 0; by = collections.Counter()
        for op, lba, n in cmds:
            if op == 'r' and n <= most and all(tag.get((lba+i) % size) == lba+i for i in range(n)):
                continue
            if op == 'r':
                miss += 1; by[n] += 1
            if op == 'r' and n <= most:
                for i in range(n): tag[(lba+i) % size] = lba+i
        print('  cache %6d sectors, up to %3d: %6d reads reach the stick' % (size, most, miss), by.most_common(4))
