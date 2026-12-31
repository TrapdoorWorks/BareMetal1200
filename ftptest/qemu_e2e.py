#!/usr/bin/env python3
# End to end: the QEMU build with a USB CDC-ECM adapter and a FAT32 stick, FTP and the HTTP API from outside.
# usage (WSL): python3 -I ftpe2e.py
import ftplib, io, json, os, shutil, socket, subprocess, sys, threading, time, urllib.request

HERE = '/mnt/d/THEA1200-mainline/local-build'
W = os.path.expanduser('~/ftpe2e')
PW = 'testpassword1'
FTPP, DATAP, HTTPP = 2199, 50000, 8199
fails = []
passes = 0


def check(name, ok, detail=''):
    global passes
    if ok:
        passes += 1
        print('ok  ', name, flush=True)
    else:
        fails.append(name)
        print('FAIL', name, detail, flush=True)


def sh(*a):
    return subprocess.run(a, check=True, capture_output=True)


shutil.rmtree(W, ignore_errors=True)
os.makedirs(W + '/fill')
os.chdir(W)
rom = open(HERE + '/rom-only.bin', 'rb').read()
image = open(HERE + '/Emu68-qemu.img', 'rb').read()
alpha = os.urandom(901120)
beta = os.urandom(901120)
hdf = bytes(4 << 20)
files = {
    'api.txt': ('password=%s\nftp=on\ndeveloper=on\n' % PW).encode(),
    'configs/Workbench.cfg': b'kickstart=roms/kick.rom\nfastmem=0\ndf0=floppies/Alpha.adf\nharddrive=harddrives/Work.hdf\nshared=shared\n',
    'configs/default.txt': b'config=Workbench\n',
    'floppies/Alpha.adf': alpha,
    'floppies/Beta.adf': beta,
    'harddrives/Work.hdf': hdf,
    'harddrives/Spare.hdf': os.urandom(1 << 20),
    'roms/kick.rom': rom,
    'bin/Emu68.img': image,
    'harddrives/Small.hdf': os.urandom(1 << 20),
    'shared/hello.txt': b'hello from the shared folder\n',
}
sh('truncate', '-s', '128M', 'stick.img')
sh('mkfs.vfat', '-F', '32', '-s', '1', 'stick.img')
for d in ['', 'configs', 'floppies', 'harddrives', 'roms', 'bin', 'shared']:
    sh('mmd', '-i', 'stick.img', '::baremetal' + ('/' + d if d else ''))
for k, v in files.items():
    open('fill/f', 'wb').write(v)
    sh('mcopy', '-i', 'stick.img', 'fill/f', '::baremetal/' + k)

for port in (FTPP, DATAP, HTTPP):    # never talk to someone else's server
    with socket.socket() as k:
        k.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        k.bind(('127.0.0.1', port))
machine = ('-machine virt,highmem=off,virtualization=on -cpu cortex-a53 -smp 2 -m 512 -display none '
           '-device qemu-xhci,id=x -device usb-kbd,bus=x.0 -netdev user,id=n,hostfwd=tcp:127.0.0.1:%d-:21,'
           'hostfwd=tcp:127.0.0.1:%d-:50000,hostfwd=tcp:127.0.0.1:%d-:80 -device usb-net,netdev=n,bus=x.0 '
           '-drive if=none,id=stick,format=raw,file=stick.img -device usb-storage,bus=x.0,drive=stick'
           % (FTPP, DATAP, HTTPP)).split()
sh('qemu-system-aarch64', *[a.split(',hostfwd')[0] for a in machine], '-machine', 'dumpdtb=virt.dtb')
start = 0x4a000000
sh('fdtput', '-t', 'x', 'virt.dtb', '/chosen', 'linux,initrd-start', '%x' % start)
sh('fdtput', '-t', 'x', 'virt.dtb', '/chosen', 'linux,initrd-end', '%x' % (start + len(rom)))
shutil.copy(HERE + '/Emu68-qemu.img', 'kernel.img')
q = subprocess.Popen(['qemu-system-aarch64', *machine, '-dtb', 'virt.dtb', '-kernel', 'kernel.img',
                      '-device', 'loader,file=%s/rom-only.bin,addr=0x4a000000,force-raw=on' % HERE,
                      '-serial', 'file:serial.txt', '-monitor', 'none',
                      '-device', 'loader,addr=0x5e000000,data=0x10001,data-len=4',
                      '-device', 'loader,addr=0x5e000004,data=0x5fc00000,data-len=4'],
                     stdout=open('qemu.out', 'w'), stderr=subprocess.STDOUT)


def ftp(timeout=40):
    f = ftplib.FTP()
    f.encoding = 'utf-8'
    f.connect('127.0.0.1', FTPP, timeout=timeout)
    f.login('a1200', PW)
    f.voidcmd('TYPE I')
    return f


def wait_ftp(seconds=120):
    end = time.time() + seconds
    while time.time() < end:
        if q.poll() is not None:
            raise RuntimeError('QEMU ended: ' + open('qemu.out').read())
        try:
            f = ftp(5)
            return f
        except Exception:
            time.sleep(1)
    raise RuntimeError('no FTP')


def get(f, path):
    b = io.BytesIO()
    f.retrbinary('RETR ' + path, b.write)
    return b.getvalue()


def put(f, path, data):
    try:
        return f.storbinary('STOR ' + path, io.BytesIO(data))
    except ftplib.Error as e:
        return str(e)


def cmd(f, c):
    try:
        return f.sendcmd(c)
    except ftplib.Error as e:
        return str(e)


def api(method, path, body=None, tries=30):
    for _ in range(tries):
        r = urllib.request.Request('http://127.0.0.1:%d%s' % (HTTPP, path), data=body, method=method,
                                   headers={'X-Password': PW, 'Authorization': 'Bearer ' + PW})
        try:
            with urllib.request.urlopen(r, timeout=30) as a:
                return a.status, a.read()
        except urllib.error.HTTPError as e:
            if e.code == 503:
                time.sleep(.2)
                continue
            return e.code, e.read()
        except OSError:
            time.sleep(.5)
    return 0, b''


def slow_put(path, data, at_half):
    """upload, calling at_half() when half of the data has gone; the reply"""
    f = ftp()
    try:
        s = f.transfercmd('STOR ' + path)
    except ftplib.Error as e:
        return str(e)
    s.sendall(data[:len(data) // 2])
    time.sleep(.5)
    at_half()
    s.sendall(data[len(data) // 2:])
    s.close()
    try:
        r = f.voidresp()
    except ftplib.Error as e:
        r = str(e)
    f.quit()
    return r


try:
    f = wait_ftp()
    check('login', True)
    bad = ftplib.FTP()
    f.quit()
    time.sleep(.3)
    bad.connect('127.0.0.1', FTPP, timeout=20)
    try:
        bad.login('a1200', 'wrongwrong')
        check('wrong password refused', False)
    except ftplib.error_perm as e:
        check('wrong password refused', str(e).startswith('530'), e)
    check('LIST before login refused', cmd(bad, 'PWD').startswith('530'))
    bad.close()
    time.sleep(.3)
    f = ftp()

    # listing
    names = f.nlst('/baremetal')
    taken = get(f, '/trapdoor/config/network.txt')
    check('old settings taken over', all(x in taken for x in (b'api=on', b'ftp=on', b'developer=on', b'password-hash=')), taken)
    check('no password in the clear', PW.encode() not in get(f, '/baremetal/api.txt') + taken)
    check('list root', {'logs', 'configs', 'floppies', 'bin', 'api.txt'} <= set(names), names)
    lines = []
    f.retrlines('LIST /baremetal/floppies', lines.append)
    check('LIST floppies', sorted(l.split()[-1] for l in lines) == ['Alpha.adf', 'Beta.adf'], lines)
    m = dict(f.mlsd('/baremetal/harddrives'))
    check('MLSD sizes', m.get('Work.hdf', {}).get('size') == str(4 << 20), m)
    check('logs listing', sorted(f.nlst('/baremetal/logs')) == ['serial.log', 'timing.txt'])

    # download
    check('download Beta.adf', get(f, '/baremetal/floppies/Beta.adf') == beta)
    check('download mounted Alpha.adf', get(f, '/baremetal/floppies/Alpha.adf') == alpha)
    check('download 5 MB image', get(f, '/baremetal/bin/Emu68.img') == image)
    log = get(f, '/baremetal/logs/serial.log')
    check('serial.log', b'[H6] FTP on' in log, log[-300:])
    check('timing.txt', get(f, '/baremetal/logs/timing.txt').startswith(b'job runs'))
    c = subprocess.run(['curl', '-sS', '--ftp-skip-pasv-ip', '-u', 'a1200:' + PW,
                        'ftp://127.0.0.1:%d/baremetal/shared/hello.txt' % FTPP], capture_output=True, timeout=60) \
        if f.quit() else None
    time.sleep(.3)
    check('curl download', c.stdout == files['shared/hello.txt'], c.stderr)
    c = subprocess.run(['curl', '-sS', '--ftp-skip-pasv-ip', '--disable-epsv', '-u', 'a1200:' + PW, '-T', 'fill/f',
                        'ftp://127.0.0.1:%d/baremetal/shared/curl.bin' % FTPP], capture_output=True, timeout=90)
    check('curl upload (PASV)', c.returncode == 0, c.stderr)
    time.sleep(1)
    f = ftp()

    # upload
    big = os.urandom(3 * 1000 * 1000 + 7)
    check('upload new 3 MB', put(f, '/baremetal/shared/big.bin', big).startswith('226'))
    check('it reads back', get(f, '/baremetal/shared/big.bin') == big)
    small = os.urandom(12345)
    check('replace it', put(f, '/baremetal/shared/big.bin', small).startswith('226'))
    check('replaced reads back', get(f, '/baremetal/shared/big.bin') == small)
    check('empty file', put(f, '/baremetal/shared/empty', b'').startswith('226') and get(f, '/baremetal/shared/empty') == b'')
    check('ADF copy over', put(f, '/baremetal/floppies/New.adf', beta).startswith('226') and get(f, '/baremetal/floppies/New.adf') == beta)
    check('non-ASCII new name refused', put(f, '/baremetal/shared/Überå.txt', b'x').startswith('553'))
    r = cmd(f, 'STOR /baremetal/logs/x')
    check('logs are read-only', r.startswith(('550', '425')), r)
    check('DELE log refused', cmd(f, 'DELE /baremetal/logs/serial.log').startswith('550'))
    f.voidcmd('TYPE A')
    f.voidcmd('PASV')
    check('ASCII upload refused', cmd(f, 'STOR /baremetal/shared/a.txt').startswith('550'))
    f.voidcmd('TYPE I')

    # folders, delete, rename
    f.mkd('/baremetal/shared/sub')
    check('upload into new folder', put(f, '/baremetal/shared/sub/a.bin', small).startswith('226'))
    check('RMD not empty', cmd(f, 'RMD /baremetal/shared/sub').startswith('550'))
    f.rename('/baremetal/shared/sub/a.bin', '/baremetal/shared/sub/b.bin')
    check('rename', f.nlst('/baremetal/shared/sub') == ['b.bin'], f.nlst('/baremetal/shared/sub'))
    f.rename('/baremetal/shared/sub/b.bin', '/baremetal/shared/sub/B.BIN')
    check('rename case only', f.nlst('/baremetal/shared/sub') == ['B.BIN'], f.nlst('/baremetal/shared/sub'))
    f.delete('/baremetal/shared/sub/B.BIN')
    f.rmd('/baremetal/shared/sub')
    check('delete and RMD', 'sub' not in f.nlst('/baremetal/shared'))
    f.mkd('/baremetal/shared/A longer folder name')
    f.rename('/baremetal/shared/A longer folder name', '/baremetal/shared/renamed folder')
    check('rename folder', 'renamed folder' in f.nlst('/baremetal/shared'))
    for i in range(70):
        r = put(f, '/baremetal/shared/renamed folder/file number %02d with a long name.bin' % i, bytes([i]) * 100)
        if not r.startswith('226'):
            break
    check('folder grows past a cluster', r.startswith('226') and len(f.nlst('/baremetal/shared/renamed folder')) == 70, r)

    # in use
    for what, c_ in [('DELE mounted floppy', 'DELE /baremetal/floppies/Alpha.adf'),
                     ('DELE mounted floppy, other case', 'DELE /BareMetal/FLOPPIES/alpha.ADF'),
                     ('rename mounted floppy', 'RNFR /baremetal/floppies/Alpha.adf'),
                     ('DELE attached hard drive', 'DELE /baremetal/harddrives/Work.hdf'),
                     ('rename folder of mounted disk', 'RNFR /baremetal/floppies'),
                     ('rename folder of hard drive', 'RNFR /baremetal/harddrives')]:
        r = cmd(f, c_)
        if r.startswith('350'):
            r = cmd(f, 'RNTO ' + c_.split(' ', 1)[1] + '.x')
        check(what + ' refused', r.startswith('550'), r)
    for what, path in [('STOR over mounted floppy', '/baremetal/floppies/Alpha.adf'), ('STOR over hard drive', '/baremetal/harddrives/Work.hdf')]:
        r = put(f, path, small)
        check(what + ' refused', r.startswith('550'), r)
    check('both still whole', get(f, '/baremetal/floppies/Alpha.adf') == alpha and get(f, '/baremetal/harddrives/Work.hdf') == hdf)
    check('spare hard file may go', cmd(f, 'DELE /baremetal/harddrives/Spare.hdf').startswith('250'))

    # the image
    check('junk image refused', put(f, '/baremetal/bin/Emu68.img', os.urandom(600000)).startswith('550'))
    check('short image refused', put(f, '/baremetal/bin/Emu68.img', image[:100000]).startswith('550'))
    check('old image kept', get(f, '/baremetal/bin/Emu68.img') == image)
    new_image = image + b'\0' * 4096
    r = put(f, '/baremetal/bin/Emu68.img', new_image)
    check('replace Emu68.img', r.startswith('226') and get(f, '/baremetal/bin/Emu68.img') == new_image, r)
    put(f, '/baremetal/bin/junk', b'junk' * 1000)
    f.rename('/baremetal/bin/Emu68.img', '/baremetal/bin/Emu68.old')
    r = cmd(f, 'RNFR /baremetal/bin/junk')
    r = cmd(f, 'RNTO /baremetal/bin/Emu68.img')
    check('junk cannot be renamed to Emu68.img', r.startswith('550'), r)
    if r.startswith('250'):
        f.rename('/baremetal/bin/Emu68.img', '/baremetal/bin/junk')
    f.rename('/baremetal/bin/Emu68.old', '/baremetal/bin/Emu68.img')
    check('image renamed back', get(f, '/baremetal/bin/Emu68.img') == new_image)
    f.quit()
    time.sleep(.5)

    # API and FTP at once
    got = {}

    def during():
        # connections that say nothing, as a browser opens ahead of need, are not to hold up a request
        idle = [socket.create_connection(('127.0.0.1', HTTPP)) for _ in range(3)]
        time.sleep(.5)
        status = api('GET', '/v1/info', tries=1)
        check('answered past idle connections', status is not None and status[0] == 200, status)
        for c in idle:
            c.close()
        got['info'] = api('GET', '/v1/info')
        got['cfg'] = api('PUT', '/v1/configs/Other', b'kickstart=roms/kick.rom\n')
        got['mount'] = api('PUT', '/v1/drives/df0:mount?image=Beta.adf')
        got['log'] = api('GET', '/v1/debug/status')

    r = slow_put('/baremetal/floppies/Beta.adf', os.urandom(901120), during)
    check('API answers during upload', got['info'][0] == 200 and got['log'][0] == 200, got)
    check('config write refused during upload', got['cfg'][0] != 200, got['cfg'])
    check('mount refused during upload', got['mount'][0] == 409, got['mount'])
    check('upload finishes', r.startswith('226'), r)
    f = ftp()
    f.quit()
    time.sleep(.5)
    a = api('PUT', '/v1/configs/Other', b'kickstart=roms/kick.rom\n')
    check('config write after upload', a[0] == 200, a)
    f = ftp()
    check('serial: hard drive attached', b'Device 0 from the stick' in open('serial.txt', 'rb').read())
    check('FTP sees the API config', 'Other.cfg' in f.nlst('/baremetal/configs'))
    check('now Alpha is free', cmd(f, 'RNFR /baremetal/floppies/Alpha.adf').startswith('350'))
    f.quit()
    time.sleep(.5)
    stop = []
    hits = []

    def poll_api():
        while not stop:
            hits.append(api('GET', '/v1/drives')[0])

    t = threading.Thread(target=poll_api)
    t.start()
    f = ftp()
    ok = put(f, '/baremetal/shared/conc.bin', big).startswith('226') and get(f, '/baremetal/shared/conc.bin') == big
    stop.append(1)
    t.join()
    check('transfers with API polled', ok and hits and set(hits) == {200}, (len(hits), set(hits)))
    f.quit()
    time.sleep(.5)

    # an Amiga reset during transfers
    data = os.urandom(2000000)
    r = slow_put('/baremetal/shared/reset.bin', data, lambda: got.update(reset=api('PUT', '/v1/machine:reset')))
    check('reset refused during an upload, which finishes', got['reset'][0] == 409 and r.startswith('226'), (got['reset'], r))
    f = ftp()
    check('it reads back after reset', get(f, '/baremetal/shared/reset.bin') == data)
    s = f.transfercmd('RETR /baremetal/bin/Emu68.img')
    part = s.recv(65536)
    a = api('PUT', '/v1/machine:reset')
    while True:
        b = s.recv(65536)
        if not b:
            break
        part += b
    s.close()
    check('download across an Amiga reset', a[0] == 200 and f.voidresp().startswith('226') and part == new_image)

    # an upload given up
    s = f.transfercmd('STOR /baremetal/shared/big.bin')
    s.sendall(os.urandom(500000))
    time.sleep(.5)
    f.close()
    s.close()
    time.sleep(1.5)
    f = ftp()
    check('client gone mid-upload: old file kept', get(f, '/baremetal/shared/big.bin') == small)
    s = f.transfercmd('STOR /baremetal/shared/never.bin')
    s.sendall(os.urandom(500000))
    time.sleep(.5)
    f.putcmd('ABOR')
    r1, r2 = f.getmultiline(), f.getmultiline()
    s.close()
    check('ABOR mid-upload', r1.startswith('426') and r2.startswith('226') and 'never.bin' not in f.nlst('/baremetal/shared'), (r1, r2))
    check('writes work afterwards', put(f, '/baremetal/shared/after.bin', small).startswith('226'))

    # restart
    before = open('serial.txt', 'rb').read().count(b'[H6] FTP on')
    r = cmd(f, 'SITE REBOOT')
    check('SITE REBOOT accepted', r.startswith('200'), r)
    f.close()
    end = time.time() + 90
    while time.time() < end and open('serial.txt', 'rb').read().count(b'[H6] FTP on') <= before:
        time.sleep(1)
    check('it restarts', open('serial.txt', 'rb').read().count(b'[H6] FTP on') > before)
    f = wait_ftp()
    check('FTP after restart', get(f, '/baremetal/shared/after.bin') == small)
    f.quit()

    # the machine's settings, saved by the firmware itself
    a = api('GET', '/v1/settings')
    check('settings read', a[0] == 200 and b'"api":true' in a[1], a)
    a = api('PUT', '/v1/settings/hostname', b'amiga')
    check('name saved', a[0] == 200 and b'"hostname":"amiga"' in api('GET', '/v1/settings')[1], a)
    a = api('PUT', '/v1/settings/timezone', b'-300')
    check('time zone saved', a[0] == 200 and b'"timezone":-300' in api('GET', '/v1/settings')[1], a)
    check('odd time zone refused', api('PUT', '/v1/settings/timezone', b'17')[0] == 400)
    # disk images made, copied, renamed and deleted by the firmware
    disks = lambda: json.loads(api('GET', '/v1/floppies')[1])['floppies']
    a = api('PUT', '/v1/floppies/Fresh:new')
    check('new disk', a[0] == 200 and 'Fresh.adf' in disks(), a)
    a = api('PUT', '/v1/floppies/Fresh.adf:copy?to=Second')
    check('copied disk', a[0] == 200 and 'Second.adf' in disks(), a)
    a = api('PUT', '/v1/floppies/Second.adf:rename?to=Third')
    check('renamed disk', a[0] == 200 and 'Third.adf' in disks() and 'Second.adf' not in disks(), a)
    check('name in use refused', api('PUT', '/v1/floppies/Fresh:new')[0] == 409)
    a = api('DELETE', '/v1/floppies/Third.adf')
    check('deleted disk', a[0] == 200 and 'Third.adf' not in disks(), a)
    check('no such disk', api('DELETE', '/v1/floppies/Third.adf')[0] == 404)
    # a drive file made, copied, renamed and deleted: the long ones go on by themselves
    hards = lambda: json.loads(api('GET', '/v1/hardfiles')[1])['hardfiles']
    def written():
        for _ in range(600):
            j = json.loads(api('GET', '/v1/hardfiles:job')[1])
            if not j['busy']:
                return j['message']
            time.sleep(.5)
        return 'still busy'
    a = api('PUT', '/v1/hardfiles/New.hdf:new?size=100')
    m = written()
    check('new drive file', a[0] == 200 and m == 'Done.' and 'harddrives/New.hdf' in hards(), (a, m, hards()))
    time.sleep(1)
    a = api('PUT', '/v1/hardfiles/Small.hdf:copy?to=Twin')
    m = written()
    check('copied drive file', a[0] == 200 and m == 'Done.' and 'harddrives/Twin.hdf' in hards(), (a, m))
    time.sleep(1)
    a = api('PUT', '/v1/hardfiles/Twin.hdf:rename?to=Other')
    check('renamed drive file', a[0] == 200 and 'harddrives/Other.hdf' in hards(), a)
    a = api('DELETE', '/v1/hardfiles/Other.hdf')
    check('deleted drive file', a[0] == 200 and 'harddrives/Other.hdf' not in hards(), a)
    a = api('DELETE', '/v1/hardfiles/New.hdf')
    a = api('PUT', '/v1/hardfiles/Twin2.hdf:tovhd')
    check('nothing to convert', a[0] == 404, a)
    a = api('GET', '/v1/screen')
    check('screenshot', a[0] == 200 and a[1][:2] == b'BM' and len(a[1]) == 54 + 1280 * 720 * 3 and len(set(a[1][54:])) > 2,
          (a[0], len(a[1])))
    open(HERE + '/screen.bmp', 'wb').write(a[1])
    a = api('PUT', '/v1/hardfiles/Small.hdf:tovhd')
    check('drive made a VHD', a[0] == 200 and 'harddrives/Small.vhd' in hards() and 'harddrives/Small.hdf' not in hards(), a)
    check('menu opens', api('PUT', '/v1/machine:menu')[0] == 200)
    time.sleep(1)
    check('menu closes', api('PUT', '/v1/machine:menu')[0] == 200)
    time.sleep(1)
    a = api('PUT', '/v1/settings/password', b'another one 2')
    time.sleep(1)
    old = api('GET', '/v1/info')
    PW = 'another one 2'
    check('new password in force', a[0] == 200 and old[0] == 403 and api('GET', '/v1/info')[0] == 200, (a, old))
except Exception as e:
    import traceback
    traceback.print_exc()
    fails.append('exception %r' % e)
finally:
    time.sleep(3)
    q.kill()
    q.wait()

# the stick afterwards
with open('stick.img', 'rb') as s:
    pass
r = subprocess.run(['fsck.vfat', '-n', 'stick.img'], capture_output=True, text=True)
print(r.stdout)
check('fsck clean', r.returncode == 0, r.returncode)
print('%d passed, %d failed: %s' % (passes, len(fails), fails))
