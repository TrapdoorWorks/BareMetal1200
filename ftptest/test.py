#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Drive ftpserver (h6/ftp_h6.c on a PC) with ftplib, curl and bare sockets, on FAT32 and exFAT images. See run.sh"""

import ftplib, hashlib, io, os, random, signal, socket, struct, subprocess, sys, time

OUT = sys.argv[1]
PORT = 2121
PASSWORD = 'correct-horse-1'
failures = []
checks = 0
label = ''
HOME = '/baremetal'         # the app's folder on this image


def check(ok, what):
    global checks
    checks += 1
    if not ok:
        failures.append('%s: %s' % (label, what))
        print('FAIL', label, what)


def home():
    return {} if HOME == '/baremetal' else {'FTPHOME': HOME[1:]}


class Server:
    def __init__(self, image, password=PASSWORD, env=None):
        e = dict(os.environ, FTPPORT=str(PORT), **home(), **(env or {}))
        self.log = open(image + '.log', 'a+')
        self.p = subprocess.Popen([OUT + '/ftpserver', image, password], stdout=subprocess.PIPE, stderr=self.log, env=e,
                                  text=True)
        self.state = self.p.stdout.readline().strip()
        time.sleep(0.05)

    def stop(self):
        if self.p.poll() is None:
            self.p.terminate()
        code = self.p.wait(10)
        self.log.seek(0)
        errors = self.log.read()
        check('Sanitizer' not in errors and 'runtime error' not in errors, 'sanitiser: ' + errors[-3000:])
        check(code in (0, 9, -15), 'server ended with %s: %s' % (code, errors[-2000:]))


def connect(user=True):
    for _ in range(50):
        try:
            f = ftplib.FTP()
            f.connect('127.0.0.1', PORT, timeout=20)
            break
        except OSError:
            time.sleep(0.05)
    if user:
        f.login('owner', PASSWORD)
        f.cwd(HOME)
    return f


def put(f, path, data, blocksize=8192):
    f.storbinary('STOR ' + path, io.BytesIO(data), blocksize)


def get(f, path):
    b = io.BytesIO()
    f.retrbinary('RETR ' + path, b.write)
    return b.getvalue()


def refused(what, call, code=None):
    try:
        r = call()
    except ftplib.all_errors as e:
        check(code is None or str(e).startswith(str(code)), '%s: wanted %s, got %s' % (what, code, e))
        return str(e)
    check(False, '%s was not refused (%r)' % (what, r))
    return ''


def names(f, path=''):
    return sorted(f.nlst(path) if path else f.nlst())


def raw_upload(f, path, data, allo=None):
    """STOR with the data connection in our hands"""
    f.voidcmd('TYPE I')
    if allo is not None:
        f.voidcmd('ALLO %d' % allo)
    s = f.transfercmd('STOR ' + path)
    s.sendall(data)
    return s


def image(kind, size_mb, cluster):
    path = '%s/%s.img' % (OUT, kind)
    for p in (path, path + '.log', path + '.inuse'):
        if os.path.exists(p):
            os.remove(p)
    with open(path, 'wb') as g:
        g.truncate(size_mb << 20)
    if kind.startswith('fat'):
        subprocess.run(['mkfs.fat', '-F', '32', '-s', str(cluster // 512), path], check=True, capture_output=True)
    else:
        subprocess.run(['mkfs.exfat', '-c', str(cluster), path], check=True, capture_output=True)
    subprocess.run([OUT + '/ftpserver', path, 'x', '--init'], check=True, env=dict(os.environ, **home()))
    return path


def fsck(path, lost_allowed=False):
    cmd = ['fsck.fat', '-n', path] if os.path.basename(path).startswith('fat') else ['fsck.exfat', '-n', path]
    r = subprocess.run(cmd, capture_output=True, text=True)
    text = r.stdout + r.stderr
    if lost_allowed:
        return r.returncode, text
    check(r.returncode == 0, 'fsck: ' + text[-2000:])
    return r.returncode, text


def used_clusters(path):
    """clusters taken, by the table (FAT32) or the bitmap as fsck counts files (exFAT)"""
    with open(path, 'rb') as g:
        b = g.read(512)
        if b[3:11] == b'EXFAT   ':
            heap, count = struct.unpack_from('<II', b, 88)
            root = struct.unpack_from('<I', b, 96)[0]
            per = 1 << b[109]
            g.seek((heap + (root - 2) * per) * 512)
            d = g.read(per * 512)
            for i in range(0, len(d), 32):
                if d[i] == 0x81:
                    first = struct.unpack_from('<I', d, i + 20)[0]
                    g.seek((heap + (first - 2) * per) * 512)
                    bits = g.read((count + 7) // 8)
                    return sum(bin(x).count('1') for x in bits)
            raise ValueError('no bitmap')
        reserved, fats = struct.unpack_from('<H', b, 14)[0], b[16]
        size, total = struct.unpack_from('<I', b, 36)[0], struct.unpack_from('<I', b, 32)[0]
        count = (total - reserved - fats * size) // b[13]
        g.seek(reserved * 512)
        t = g.read((count + 2) * 4)
        return sum(1 for i in range(2, count + 2) if struct.unpack_from('<I', t, 4 * i)[0] & 0x0fffffff)


def emu68(seed, size=600000):
    d = bytearray(random.Random(seed).randbytes(size))
    d[56:60] = b'ARMd'
    return bytes(d)


def curl(*args, data=None, timeout=120):
    return subprocess.run(['curl', '-s', '-S', '--user', 'owner:' + PASSWORD] + list(args), input=data,
                          capture_output=True, timeout=timeout)


def url():
    return 'ftp://127.0.0.1:%d%s' % (PORT, HOME)


def basics(img, cluster):
    f = connect(user=False)
    refused('before login', lambda: f.sendcmd('PWD'), 530)
    refused('wrong password', lambda: f.login('owner', 'wrong-password'), 530)
    f.login('owner', PASSWORD)
    check(f.pwd() == '/', 'pwd')
    check('UNIX' in f.sendcmd('SYST'), 'syst')
    check('MLST' in f.sendcmd('FEAT'), 'feat')
    check(names(f) == (['Amiga', 'THEA1200', 'trapdoor'] if HOME.startswith('/trapdoor') else
                       ['Amiga', 'THEA1200', 'baremetal', 'trapdoor']), 'top: %s' % names(f))
    f.cwd(HOME)
    check(names(f) == ['bin', 'floppies', 'harddrives', 'logs', 'shared'], 'root: %s' % names(f))
    lines = []
    f.retrlines('LIST', lines.append)
    check(len(lines) == 5 and all(l.startswith('d') for l in lines), 'LIST %s' % lines)
    lines = []
    f.retrlines('LIST -la floppies', lines.append)
    check(lines == [], 'LIST with options of an empty folder %s' % lines)
    facts = dict(f.mlsd())
    check(facts['bin']['type'] == 'dir', 'mlsd')

    f.cwd('floppies')
    check(f.pwd() == HOME + '/floppies', 'pwd after cwd')
    for i, size in enumerate([0, 1, 511, 512, 513, cluster - 1, cluster, cluster + 1, 3 * cluster, 16384, 16385,
                              65536, 901120]):
        d = random.Random(i).randbytes(size)
        put(f, 'Disk %d.adf' % i, d, [1, 100, 1460, 8192, 65536][i % 5] if size < 5000 else 8192)
        check(f.size('Disk %d.adf' % i) == size, 'SIZE of %d' % size)
        check(get(f, 'disk %d.ADF' % i) == d, 'round trip of %d' % size)
    lines = []
    f.retrlines('LIST Disk 12.adf', lines.append)
    check(len(lines) == 1 and '901120' in lines[0], 'LIST of a file %s' % lines)
    check(f.sendcmd('MDTM Disk 1.adf').startswith('213 '), 'MDTM')
    check('type=file;size=1;' in f.sendcmd('MLST Disk 1.adf'), 'MLST')
    # replace, smaller and larger
    for n, size in enumerate([10, 2000000, 0, 700]):
        d = random.Random(100 + n).randbytes(size)
        put(f, 'Disk 12.adf', d)
        check(get(f, 'Disk 12.adf') == d, 'replaced with %d' % size)
    # enough names to fill the folder's clusters over and over: it is made longer
    many = ['A game with quite a long name, disk number %d.adf' % i for i in range(60)]
    for i, n in enumerate(many):
        put(f, n, b'%d' % i)
    check(all(n in names(f) for n in many), 'many names')
    check(not [n for n in names(f) if n.startswith('~')], 'no spare left')
    check(get(f, many[59]) == b'59', 'content of the last')
    for n in many:
        f.delete(n)
    for i in range(13):
        f.delete('Disk %d.adf' % i)
    check(names(f) == [], 'empty again: %s' % names(f))

    # folders and renames
    f.mkd('Sub')
    refused('MKD twice', lambda: f.mkd('sub'), 550)
    put(f, 'Sub/one.txt', b'one')
    refused('RMD not empty', lambda: f.rmd('Sub'), 550)
    refused('DELE of a folder', lambda: f.delete('Sub'), 550)
    refused('RMD of a file', lambda: f.rmd('Sub/one.txt'), 550)
    f.rename('Sub/one.txt', 'Sub/A much longer name for the same file.txt')
    check(names(f, 'Sub') == ['A much longer name for the same file.txt'], 'renamed')
    f.rename('Sub/A much longer name for the same file.txt', 'Sub/a MUCH longer name for the same file.txt')
    check(names(f, 'Sub') == ['a MUCH longer name for the same file.txt'], 'case rename')
    put(f, 'Sub/two.txt', b'two')
    refused('rename onto another', lambda: f.rename('Sub/two.txt', 'Sub/a much longer name for the same file.txt'), 550)
    refused('rename to another folder', lambda: f.rename('Sub/two.txt', '/two.txt'), 553)
    refused('RNTO alone', lambda: f.voidcmd('RNTO x'), 503)
    f.rename('Sub', 'Other')
    check(get(f, 'Other/two.txt') == b'two', 'folder renamed')
    f.mkd('Away')
    f.rename('Other', 'Away/Moved')
    check(get(f, 'Away/Moved/two.txt') == b'two' and names(f) == ['Away'], 'folder moved: %s' % names(f))
    refused('folder into itself', lambda: f.rename('Away', 'Away/Moved/Away'), 550)
    refused('folder into no folder', lambda: f.rename('Away', 'nowhere/Away'), 550)
    f.rename('Away/Moved', 'Other')
    f.rmd('Away')
    f.delete('Other/two.txt')
    f.delete('Other/a MUCH longer name for the same file.txt')
    f.rmd('Other')
    check(names(f) == [], 'folder gone')
    refused('no such folder', lambda: put(f, 'nowhere/x', b'x'), 550)
    refused('bad name', lambda: put(f, 'what?.txt', b'x'), 553)
    refused('trailing dot', lambda: put(f, 'dot.', b'x'), 553)
    refused('device name', lambda: f.mkd('CON'), 553)
    refused('non-ASCII new name', lambda: put(f, 'caf\u00e9', b'x'))
    refused('too long', lambda: put(f, 'n' * 200, b'x'), 553)
    refused('very long line', lambda: f.sendcmd('CWD ' + 'a' * 3000))
    f = connect()

    # binary only
    f.voidcmd('TYPE A')
    f.makepasv()
    refused('ASCII upload', lambda: f.voidcmd('STOR x'), 550)
    refused('PORT', lambda: f.voidcmd('PORT 127,0,0,1,4,1'), 502)
    refused('EPRT', lambda: f.voidcmd('EPRT |1|127.0.0.1|1025|'), 502)
    refused('REST', lambda: f.voidcmd('REST 100'), 502)
    refused('APPE', lambda: f.voidcmd('APPE x'), 502)
    refused('RETR without PASV', lambda: f.voidcmd('RETR bin'), 425)
    f.quit()


def large(img):
    data = random.Random(5).randbytes(12 << 20)
    open(OUT + '/large.bin', 'wb').write(data)
    r = curl('-T', OUT + '/large.bin', url() + '/harddrives/large.hdf')
    check(r.returncode == 0, 'curl upload: %s' % r.stderr)
    r = curl(url() + '/harddrives/large.hdf')
    check(r.returncode == 0 and r.stdout == data, 'curl download %s' % r.stderr)
    r = curl('--disable-epsv', url() + '/harddrives/')
    check(r.returncode == 0 and b'large.hdf' in r.stdout, 'curl list with PASV %s' % r.stderr)
    r = curl('-I', url() + '/harddrives/large.hdf')
    check(b'Content-Length: %d' % len(data) in r.stdout, 'curl SIZE %s' % r.stdout)
    r = curl('-Q', 'DELE %s/harddrives/large.hdf' % HOME, 'ftp://127.0.0.1:%d/' % PORT)
    check(r.returncode == 0, 'curl delete %s' % r.stderr)


def speed(img):
    """/speed.txt writes a file, reads it back, deletes it and says how fast."""
    server = Server(img)
    f = connect()
    said = get(f, 'speed.txt').decode('latin-1')
    check('the data came back right' in said, 'speed test: ' + said.strip())
    check('speed.tmp' not in names(f), 'speed test leaves no file')
    f.quit()
    server.stop()
    fsck(img)


def interrupted(img):
    """the old file survives every way an upload can end badly, and the room comes back"""
    old = emu68(1)
    new = emu68(2, 900000)
    f = connect()
    put(f, 'bin/Emu68.img', old)
    check(get(f, 'bin/Emu68.img') == old, 'image in place')

    def intact(what):
        g = connect()
        check(get(g, 'bin/Emu68.img') == old, what + ': the old image is there')
        check(names(g, 'bin') == ['Emu68.img'], what + ': nothing else in bin')
        check(used_clusters(img) == before, '%s: room not given back (%d, %d)' % (what, used_clusters(img), before))
        g.quit()
        fsck(img)

    # a rename is held to what an upload is
    put(f, 'bin/junk', b'junk' * 1000)
    f.rename('bin/Emu68.img', 'bin/Emu68.old')
    refused('junk renamed to the image', lambda: f.rename('bin/junk', 'bin/Emu68.img'), 550)
    f.rename('bin/Emu68.old', 'bin/Emu68.img')
    f.delete('bin/junk')

    before = used_clusters(img)
    f.quit()
    time.sleep(0.2)

    # ABOR
    f = connect()
    s = raw_upload(f, 'bin/Emu68.img', new[:300000])
    time.sleep(0.2)
    f.putcmd('ABOR')
    check(f.getmultiline().startswith('426'), 'ABOR 426')
    check(f.getmultiline().startswith('226'), 'ABOR 226')
    s.close()
    f.quit()
    intact('ABOR')

    # ABOR just after the data connection has closed
    f = connect()
    s = raw_upload(f, 'bin/Emu68.img', new[:400000])
    s.close()
    f.putcmd('ABOR')
    check(f.getmultiline().startswith('426'), 'late ABOR')
    f.getmultiline()
    f.quit()
    intact('late ABOR')

    # the data connection is reset
    f = connect()
    s = raw_upload(f, 'bin/Emu68.img', new[:300000])
    time.sleep(0.2)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
    s.close()
    check(f.getmultiline().startswith('426'), 'reset')
    f.quit()
    intact('reset')

    # both closed at once, as when the client is killed
    for data_first in (True, False):
        f = connect()
        s = raw_upload(f, 'bin/Emu68.img', new[:300000])
        time.sleep(0.2)
        if data_first:
            s.close()
            time.sleep(0.05)
            f.close()
        else:
            f.sock.shutdown(socket.SHUT_RDWR)
            f.close()
            time.sleep(0.05)
            s.close()
        time.sleep(0.9)
        intact('closed, data first %s' % data_first)

    # curl killed in the middle
    open(OUT + '/new.bin', 'wb').write(new)
    p = subprocess.Popen(['curl', '-s', '--limit-rate', '200k', '--user', 'owner:' + PASSWORD, '-T', OUT + '/new.bin',
                          url() + '/bin/Emu68.img'])
    time.sleep(1.5)
    check(p.poll() is None, 'curl still sending')
    p.kill()
    p.wait()
    time.sleep(1.0)
    intact('curl killed')

    # not the announced size
    f = connect()
    s = raw_upload(f, 'bin/Emu68.img', new[:300000], allo=len(new))
    s.close()
    check(f.getmultiline().startswith('426'), 'ALLO short')
    f.quit()
    intact('ALLO')

    # not an image, and a cut-off one
    f = connect()
    refused('text as the image', lambda: put(f, 'bin/Emu68.img', b'x' * 400000), 550)
    refused('short image', lambda: put(f, 'bin/EMU68.IMG', new[:1000]), 550)
    f.quit()
    intact('bad image')

    # silence: the idle and stall clocks
    f = connect()
    s = raw_upload(f, 'bin/Emu68.img', new[:300000])
    time.sleep(0.2)
    server.p.send_signal(signal.SIGUSR1)
    check(f.getmultiline().startswith('426'), 'stall')
    s.close()
    time.sleep(0.1)
    server.p.send_signal(signal.SIGUSR1)
    check(f.getmultiline().startswith('421'), 'idle')
    f.close()
    intact('stall')

    # and a good one
    f = connect()
    s = raw_upload(f, 'bin/Emu68.img', new, allo=len(new))
    s.close()
    check(f.getmultiline().startswith('226'), 'good replacement')
    check(get(f, 'bin/Emu68.img') == new, 'new image there')
    f.quit()


def power_cut(img):
    """the server dies after so many sectors written, as a power cut: old or new, never a mixture, nothing else lost"""
    base = open(img, 'rb').read()
    old = emu68(3, 300000)
    new = emu68(4, 350000)
    global server
    f = connect()
    put(f, 'bin/Emu68.img', old)
    put(f, 'floppies/keep.adf', b'keep' * 1000)
    f.quit()
    server.stop()
    start = open(img, 'rb').read()
    results = {'old': 0, 'new': 0}
    for cut in [0, 1, 2, 3, 5, 9, 40, 100, 200, 400, 600, 683, 684, 685, 686, 687, 688, 689, 690, 691, 692, 693, 695,
                697, 700, 705, 710, 720, 100000]:
        open(img, 'wb').write(start)
        server = Server(img, env={'FTPCUT': str(cut)})
        try:
            f = connect()
            put(f, 'bin/Emu68.img', new)
            f.quit()
        except ftplib.all_errors:
            pass
        server.stop()
        server = Server(img)
        f = connect()
        got = get(f, 'bin/Emu68.img')
        check(got in (old, new), 'cut %d: the image is neither' % cut)
        results['old' if got == old else 'new'] += 1
        check(get(f, 'floppies/keep.adf') == b'keep' * 1000, 'cut %d: another file' % cut)
        check(names(f, 'bin') == ['Emu68.img'], 'cut %d: bin %s' % (cut, names(f, 'bin')))
        f.quit()
        server.stop()
        code, text = fsck(img, lost_allowed=True)
        for bad in ('share clusters', 'circular', 'Contains a free cluster', 'corrupted'):
            check(bad not in text, 'cut %d: fsck %s' % (cut, text[-1500:]))
    check(results['old'] and results['new'], 'cuts on both sides: %s' % results)
    open(img, 'wb').write(start)
    server = Server(img)


def full(img, cluster):
    f = connect()
    old = emu68(6)
    put(f, 'bin/Emu68.img', old)
    before = used_clusters(img)
    big = os.urandom(os.path.getsize(img))
    s_error = ''
    try:
        put(f, 'floppies/big.adf', big)
    except ftplib.all_errors as e:
        s_error = str(e)
    except OSError as e:
        s_error = 'socket'
    f.close()
    time.sleep(0.8)
    f = connect()
    check(s_error, 'the full stick was not noticed')
    check('big.adf' not in names(f, 'floppies'), 'no half file: %s' % names(f, 'floppies'))
    check(used_clusters(img) == before, 'room given back %d %d' % (used_clusters(img), before))
    check(get(f, 'bin/Emu68.img') == old, 'image intact')
    # leave some 4 MB, less than the replacement below wants
    put(f, 'floppies/fill.adf', big[:os.path.getsize(img) - used_clusters(img) * cluster - (4 << 20)])
    before = used_clusters(img)
    refused_text = ''
    try:
        put(f, 'bin/Emu68.img', emu68(7, 6 << 20))
    except ftplib.all_errors as e:
        refused_text = str(e)
    except OSError:
        refused_text = 'socket'
    f.close()
    time.sleep(0.8)
    f = connect()
    check(refused_text, 'no room for a replacement was not noticed')
    check(get(f, 'bin/Emu68.img') == old, 'image intact with a full stick')
    check(used_clusters(img) == before, 'room given back after the second %d %d' % (used_clusters(img), before))
    f.delete('floppies/fill.adf')
    f.quit()


def traversal(img):
    f = connect(user=False)
    f.login('owner', PASSWORD)
    for path in ['..', '../..', '/..', './/..//..//', '%s/../../../../..' % HOME]:
        f.cwd(path)
        check(f.pwd() == '/', 'CWD %s went to %s' % (path, f.pwd()))
    for path in ['..\\THEA1200\\kick.rom', '%2e%2e/THEA1200/kick.rom', '.../THEA1200/kick.rom', 'Amiga/.. /THEA1200/kick.rom']:
        refused('RETR ' + path, lambda: get(f, path))
        refused('DELE ' + path, lambda: f.delete(path))
        refused('RNFR ' + path, lambda: f.rename(path, 'stolen'))
        refused('SIZE ' + path, lambda: f.size(path))
    # ".." can only ever stop at the top
    put(f, '../../../landed.txt', b'here')
    check('landed.txt' in names(f, '/'), 'landed at the top')
    f.delete('landed.txt')
    f.cwd(HOME)
    refused('NUL in a line', lambda: f.sendcmd('DELE a\x00b'), 502)
    # a short alias is not the file
    put(f, 'floppies/A long file name.adf', b'long')
    refused('delete by short name', lambda: f.delete('floppies/ALONGF~1.ADF'), 550)
    try:
        put(f, 'floppies/ALONGF~1.ADF', b'short')
        check(os.path.basename(img).startswith('exfat'), 'a short alias was written over')
        f.delete('floppies/ALONGF~1.ADF')
    except ftplib.all_errors:
        pass
    f.close()
    f = connect()
    check(get(f, 'floppies/A long file name.adf') == b'long', 'long name untouched')
    f.delete('floppies/A long file name.adf')
    f.quit()


def guards(img):
    f = connect()
    put(f, 'floppies/spare.adf', b'spare')
    f.mkd('shared/amigaopen')
    # a file that is put to use while its replacement is on the way
    s = raw_upload(f, 'floppies/spare.adf', b'new one')
    open(img + '.inuse', 'w').write('floppies/spare.adf')
    s.close()
    check(f.getmultiline().startswith('550'), 'in use at the end of an upload')
    check(get(f, 'floppies/spare.adf') == b'spare', 'and kept')
    refused('STOR over a used file', lambda: put(f, 'floppies/SPARE.adf', b'x'), 550)
    refused('DELE of a used file', lambda: f.delete('floppies/spare.adf'), 550)
    refused('RNFR of a used file', lambda: f.rename('floppies/spare.adf', 'floppies/other.adf'), 550)
    os.remove(img + '.inuse')
    f.delete('floppies/spare.adf')
    refused('RMD open on the Amiga', lambda: f.rmd('shared/amigaopen'), 450)
    f.close()
    f = connect()

    # the logs
    check(names(f, 'logs') == ['serial.log', 'timing.txt'], 'logs: %s' % names(f, 'logs'))
    check(get(f, 'logs/serial.log') == b'serial log line one\r\nline two\r\n', 'serial.log')
    t = get(f, HOME.upper() + '/Logs/timing.txt')
    check(b'usb 1 25 25' in t, 'timing %r' % t)
    check(f.size('logs/serial.log') == len(get(f, 'logs/serial.log')), 'size of a log')
    refused('write a log', lambda: put(f, 'logs/serial.log', b'x'), 550)
    refused('delete a log', lambda: f.delete('logs/serial.log'), 550)
    refused('make in logs', lambda: f.mkd('logs/x'), 550)
    refused('remove logs', lambda: f.rmd('logs'), 550)
    refused('rename logs', lambda: f.rename('logs', 'x'), 550)

    # one client at a time
    s = socket.create_connection(('127.0.0.1', PORT), timeout=10)
    check(s.recv(100).startswith(b'421'), 'second client')
    s.close()
    # the data port answers only the control connection's address
    f.voidcmd('TYPE I')
    host, port = ftplib.parse227(f.sendcmd('PASV'))
    other = socket.socket()
    other.settimeout(10)
    other.bind(('127.0.0.2', 0))
    other.connect((host, port))
    try:
        got = other.recv(100)
    except ConnectionResetError:
        got = b''
    check(got == b'', 'a stranger on the data port got %r' % got)
    mine = socket.create_connection((host, port), timeout=10)
    check(f.sendcmd('NLST').startswith('150'), 'NLST 150')
    check(b'floppies' in mine.recv(1000), 'and the real one gets the list')
    f.voidresp()
    mine.close()

    # restart
    s = raw_upload(f, 'floppies/r.adf', b'r' * 100000)
    refused('REBOOT during an upload', lambda: (f.putcmd('SITE REBOOT'), f.getresp()), 450)
    s.close()
    f.voidresp()
    check(f.sendcmd('SITE REBOOT').startswith('200'), 'SITE REBOOT')
    check(server.p.stdout.readline().strip() == 'REBOOT', 'the callback ran')
    f.delete('floppies/r.adf')
    f.quit()
    time.sleep(0.1)
    r = curl(url() + '/logs/serial.log')
    check(b'line two' in r.stdout, 'curl log %s' % r.stderr)
    f = connect()
    f.quit()


def whole(img):
    """all of the stick: what may be changed, and that a file in use is so by every name it can be given"""
    f = connect()
    f.cwd('/')
    app = HOME[1:]
    d = os.urandom(70000)
    f.mkd('Amiga/harddrives')
    put(f, 'Amiga/harddrives/new.vhd', d)
    check(get(f, '/amiga/HARDDRIVES/NEW.vhd') == d, 'a file elsewhere on the stick')
    put(f, 'top.vhd', d)
    f.rename('top.vhd', 'top2.vhd')
    check(get(f, 'top2.vhd') == d and 'top.vhd' not in names(f), 'a file at the top')
    f.delete('top2.vhd')
    f.rename('Amiga/harddrives', 'moved')
    check(get(f, 'moved/new.vhd') == d, 'a folder moved to the top')
    f.rename('moved', HOME + '/shared/moved')
    check(get(f, HOME + '/shared/moved/new.vhd') == d, 'and into the app folder')
    f.rename(HOME + '/shared/moved', 'Amiga/harddrives')
    for i in range(40):                 # the top folder is made longer
        put(f, 'a long name to fill the top folder with, number %d' % i, b'x')
    for i in range(40):
        f.delete('a long name to fill the top folder with, number %d' % i)

    # what starts the machine, and the stock system's
    for path, old in [('trapdoor/boot/boot.txt', b'not to change\n'), ('THEA1200/kick.rom', b'not to change\n')]:
        check(get(f, path) == old, 'read ' + path)
        folder = path[:path.rindex('/')]
        for p in (path, path.upper(), '//' + path):
            refused('STOR ' + p, lambda: put(f, p, b'x'), 550)
            refused('DELE ' + p, lambda: f.delete(p), 550)
            refused('RNFR ' + p, lambda: f.rename(p, folder + '/other'), 550)
        refused('STOR new in ' + folder, lambda: put(f, folder + '/new', b'x'), 550)
        refused('MKD in ' + folder, lambda: f.mkd(folder + '/new'), 550)
        refused('RMD ' + folder, lambda: f.rmd(folder), 550)
        refused('move ' + folder, lambda: f.rename(folder, 'away'), 550)
        refused('move into ' + folder, lambda: f.rename('Amiga', folder + '/Amiga'), 550)
        check(get(f, path) == old, 'still ' + path)
    refused('move trapdoor', lambda: f.rename('trapdoor', 'td'), 550)
    refused('RMD of the app folder', lambda: f.rmd(app), 550)
    refused('move the app folder', lambda: f.rename(app, 'elsewhere'), 550)
    refused('RMD of the top', lambda: f.rmd('/'), 550)
    if app != 'baremetal':
        refused('move what the app folder is in', lambda: f.rename('trapdoor/apps', 'apps'), 550)
        f.mkd('baremetal')              # only a folder of that name
        put(f, 'baremetal/x', b'x')
        check(names(f, 'baremetal') == ['x'] and 'x' not in names(f, app), 'baremetal at the top is not the app folder')
        check(names(f, app) == ['bin', 'floppies', 'harddrives', 'logs', 'shared'], 'the app folder is as it was')
        f.delete('baremetal/x')
        f.rmd('baremetal')

    # in use, by any spelling
    put(f, app + '/harddrives/x.vhd', d)
    open(img + '.inuse', 'w').write('harddrives/x.vhd')
    for p in ('/' + app + '/harddrives/x.vhd', '/' + app.upper() + '//HARDDRIVES/X.VHD', app + '/./shared/../harddrives/x.vhd'):
        refused('STOR of a drive in use, ' + p, lambda: put(f, p, b'x'), 550)
        refused('DELE of a drive in use, ' + p, lambda: f.delete(p), 550)
        refused('RNFR of a drive in use, ' + p, lambda: f.rename(p, app + '/harddrives/y.vhd'), 550)
    open(img + '.inuse', 'w').write('/Amiga/harddrives/new.vhd')
    refused('DELE of a drive in use elsewhere', lambda: f.delete('amiga/harddrives/NEW.vhd'), 550)
    os.remove(img + '.inuse')
    f.delete(app + '/harddrives/x.vhd')
    f.delete('Amiga/harddrives/new.vhd')
    f.rmd('Amiga/harddrives')

    # the app folder's own things, in any case, and not at the top
    refused('junk as the image', lambda: put(f, app.upper() + '/BIN/emu68.IMG', b'x' * 400000), 550)
    refused('logs at the top', lambda: get(f, 'logs/serial.log'), 550)
    refused('speed.txt at the top', lambda: get(f, 'speed.txt'), 550)
    put(f, app + '/discard.test', b'x' * 5000)
    check('discard.test' not in names(f, app), 'thrown away')
    f.quit()


def lockout(img):
    global server
    server.stop()
    server = Server(img)
    for i in range(5):
        f = connect(user=False)
        try:
            f.login('owner', 'guess number %d' % i)
        except ftplib.all_errors as e:
            check(str(e).startswith('421' if i == 4 else '530'), 'guess %d: %s' % (i, e))
        f.close()
        time.sleep(0.05)
    s = socket.create_connection(('127.0.0.1', PORT), timeout=10)
    check(s.recv(100).startswith(b'421 Locked'), 'locked out')
    s.close()
    server.p.send_signal(signal.SIGUSR1)
    time.sleep(0.1)
    f = connect()
    check(f.pwd() == HOME, 'and let in later')
    f.quit()
    server.stop()
    for bad in ['short', '']:
        server = Server(img, password=bad)
        f = connect(user=False)
        refused('password %r: nobody gets in' % bad, lambda: f.login('owner', bad or 'x'), 530)
        f.close()
        server.stop()
    server = Server(img)


for kind, size, cluster in [('fat32', 64, 512), ('fat32b', 300, 4096), ('exfat', 64, 4096), ('exfat2', 64, 512)]:
    HOME = '/trapdoor/apps/BareMetal' if kind in ('fat32', 'exfat') else '/baremetal'
    img = image(kind, size, cluster)
    server = Server(img)
    for name, test in [('basics', lambda: basics(img, cluster)), ('large', lambda: large(img)), ('speed', lambda: speed(img)),
                       ('interrupted', lambda: interrupted(img)), ('power cut', lambda: power_cut(img)),
                       ('full', lambda: full(img, cluster)), ('traversal', lambda: traversal(img)),
                       ('guards', lambda: guards(img)), ('whole', lambda: whole(img)), ('lockout', lambda: lockout(img))]:
        label = '%s %s' % (kind, name)
        print(label, flush=True)
        try:
            test()
        except Exception as e:
            import traceback
            traceback.print_exc()
            check(False, 'stopped by %r' % e)
            server.stop()
            server = Server(img)
        if name != 'power cut':
            fsck(img)
    server.stop()
    with open(img, 'rb') as g:
        check(g.read().count(b'not to change') == 2, 'the protected files are still there')

print('%d checks, %d failures' % (checks, len(failures)))
for x in failures[:40]:
    print(' ', x[:400])
sys.exit(1 if failures else 0)
