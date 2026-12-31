#!/usr/bin/env python3
# End to end in QEMU: checkpoints on the machine. The "Kickstart" (qemu_rom.s; qemu_rom.sh makes rom.bin) writes the IDE drive at every start.
import ftplib, io, json, os, shutil, socket, struct, subprocess, sys, time, urllib.request

HERE = '/mnt/d/THEA1200-mainline/local-build'
ME = os.path.dirname(os.path.abspath(__file__))
W = os.path.expanduser('~/cp-e2e')
PW = 'testpassword1'
FTPP, DATAP, HTTPP = 2199, 50000, 8199
fails, passes = [], 0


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


MB = 32
rom = open(ME + '/rom.bin', 'rb').read()


def drive(seed):
    """a fixed VHD with a rigid disk block and something in it"""
    d = bytearray(MB << 20)
    for i in range(0, 4 << 20, 4):
        struct.pack_into('>I', d, i, (i * 2654435761 + seed) & 0xffffffff)
    d[0:4] = b'RDSK'
    d[5000 * 512:5001 * 512] = bytes(512)
    d[6000 * 512:6020 * 512] = bytes(20 * 512)
    open('raw', 'wb').write(d)
    sh('qemu-img', 'convert', '-f', 'raw', '-O', 'vpc', '-o', 'subformat=fixed,force_size=on', 'raw', 'd.vhd')
    return open('d.vhd', 'rb').read()


def booted(image, n):
    """the image file after the start that wrote number n"""
    b = bytearray(image)
    one = struct.pack('>I', n) * 128
    b[(6000 + n) * 512:(6001 + n) * 512] = one
    b[5000 * 512:5001 * 512] = one
    return bytes(b)


def number(image):
    return struct.unpack_from('>I', image, 5000 * 512)[0]


def scenario(label, files, vhd_path, config):
    """vhd_path: below baremetal/"""
    w = W + '/' + label
    os.makedirs(w + '/fill')
    os.chdir(w)
    avhd = vhd_path[:-4] + '.avhd'
    start_image = drive(1 if config else 2)
    files = dict(files)
    files[vhd_path] = start_image
    files['api.txt'] = ('password=%s\nftp=on\ndeveloper=on\n' % PW).encode()
    sh('truncate', '-s', '256M', 'stick.img')
    sh('mkfs.vfat', '-F', '32', '-s', '8', 'stick.img')
    dirs = {''}
    for k in files:
        if '/' in k:
            dirs.add(k.rsplit('/', 1)[0])
    for d in sorted(dirs):
        sh('mmd', '-i', 'stick.img', '::baremetal' + ('/' + d if d else ''))
    for k, v in files.items():
        open('fill/f', 'wb').write(v)
        sh('mcopy', '-i', 'stick.img', 'fill/f', '::baremetal/' + k)
    for port in (FTPP, DATAP, HTTPP):
        with socket.socket() as k:
            k.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            k.bind(('127.0.0.1', port))
    machine = ('-machine virt,highmem=off,virtualization=on -cpu cortex-a53 -smp 2 -m 512 -display none '
               '-device qemu-xhci,id=x -device usb-kbd,bus=x.0 -netdev user,id=n,hostfwd=tcp:127.0.0.1:%d-:21,'
               'hostfwd=tcp:127.0.0.1:%d-:50000,hostfwd=tcp:127.0.0.1:%d-:80 -device usb-net,netdev=n,bus=x.0 '
               '-drive if=none,id=stick,format=raw,file=stick.img -device usb-storage,bus=x.0,drive=stick'
               % (FTPP, DATAP, HTTPP)).split()
    sh('qemu-system-aarch64', *[a.split(',hostfwd')[0] for a in machine], '-machine', 'dumpdtb=virt.dtb')
    at = 0x4a000000
    sh('fdtput', '-t', 'x', 'virt.dtb', '/chosen', 'linux,initrd-start', '%x' % at)
    sh('fdtput', '-t', 'x', 'virt.dtb', '/chosen', 'linux,initrd-end', '%x' % (at + len(rom)))
    shutil.copy(HERE + '/Emu68-qemu.img', 'kernel.img')
    q = subprocess.Popen(['qemu-system-aarch64', *machine, '-dtb', 'virt.dtb', '-kernel', 'kernel.img',
                          '-device', 'loader,file=%s/rom.bin,addr=0x4a000000,force-raw=on' % ME,
                          '-serial', 'file:serial.txt', '-monitor', 'none',
                          '-device', 'loader,addr=0x5e000000,data=0x10001,data-len=4',
                          '-device', 'loader,addr=0x5e000004,data=0x5fc00000,data-len=4'],
                         stdout=open('qemu.out', 'w'), stderr=subprocess.STDOUT)

    def serial():
        return open('serial.txt', 'rb').read()

    def ftp(timeout=60):
        f = ftplib.FTP()
        f.connect('127.0.0.1', FTPP, timeout=timeout)
        f.login('a1200', PW)
        f.voidcmd('TYPE I')
        return f

    def wait_ftp(seconds=150):
        end = time.time() + seconds
        while time.time() < end:
            if q.poll() is not None:
                raise RuntimeError('QEMU ended: ' + open('qemu.out').read())
            try:
                ftp(5).quit()
                return
            except Exception:
                time.sleep(1)
        raise RuntimeError('no FTP')

    def get(path):
        for attempt in range(5):
            try:
                f = ftp()
                b = io.BytesIO()
                f.retrbinary('RETR /baremetal/' + path, b.write)
                f.quit()
                time.sleep(.3)
                return b.getvalue()
            except ftplib.error_perm:
                return None
            except (OSError, ftplib.error_temp):
                time.sleep(1)

    def ftp_cmd(*commands):
        f = ftp()
        r = ''
        for c in commands:
            try:
                r = f.sendcmd(c)
            except ftplib.Error as e:
                r = str(e)
                break
        f.close()
        time.sleep(.3)
        return r

    def ftp_store(path, data):
        f = ftp()
        try:
            r = f.storbinary('STOR /baremetal/' + path, io.BytesIO(data))
        except ftplib.Error as e:
            r = str(e)
        f.close()
        time.sleep(.3)
        return r

    def api(method, path):
        for _ in range(60):
            r = urllib.request.Request('http://127.0.0.1:%d%s' % (HTTPP, path), method=method, headers={'X-Password': PW})
            try:
                with urllib.request.urlopen(r, timeout=60) as a:
                    return a.status, json.loads(a.read())
            except urllib.error.HTTPError as e:
                if e.code == 503:
                    time.sleep(.3)
                    continue
                return e.code, json.loads(e.read())
            except OSError:
                time.sleep(.5)
        return 0, {}

    def hd():
        h = api('GET', '/v1/drives')[1].get('hardDrives', [])
        return h[0] if h else {}

    def settle():
        for _ in range(600):
            h = hd()
            if h and not h['busy']:
                return h
            time.sleep(.5)
        return {}

    def wait_number(path, n, seconds=40):
        end = time.time() + seconds
        while time.time() < end:
            data = get(path)
            if data and number(data) == n:
                return data
            time.sleep(1)
        return get(path)

    def power(on, what):
        if on and not config:
            # without a configuration the API cannot power on: the machine is started afresh, as its owner would
            seen = serial().count(b'[H6] FTP on')
            r = api('PUT', '/v1/machine:reboot')
            check(what + ' (by reboot)', r[0] == 200, r)
            end = time.time() + 150
            while time.time() < end and serial().count(b'[H6] FTP on') <= seen:
                time.sleep(1)
            wait_ftp()
            time.sleep(3)
            return
        r = api('PUT', '/v1/machine:power' + ('on' if on else 'off'))
        check(what, r[0] == 200, r)
        time.sleep(3)

    try:
        wait_ftp()
        # ---- without a checkpoint ----
        parent = wait_number(vhd_path, 1)
        check('plain drive: the Amiga\'s write is in the .vhd, and nothing else changed', parent == booted(start_image, 1),
              parent and number(parent))
        h = hd()
        check('API: hd0, no checkpoint', h.get('image') == vhd_path and h.get('checkpoint') == 'none', h)
        r = api('PUT', '/v1/drives/hd0:checkpoint?size=64')
        check('take while running: 409', r[0] == 409, r)
        check('no side file from that', get(avhd) is None)
        power(False, 'power off')
        r = api('PUT', '/v1/drives/hd0:checkpoint?size=64')
        check('take', r[0] == 200, r)
        h = settle()
        check('checkpoint there', h.get('checkpoint') == 'active' and h.get('percent') == 0 and h.get('sizeMB') == 64, h)
        r = api('PUT', '/v1/drives/hd0:checkpoint')
        check('a second take: 409', r[0] == 409, r)
        p1 = parent
        check('the parent not touched by taking', get(vhd_path) == p1)

        # ---- FTP may not touch either file ----
        folder = vhd_path.rsplit('/', 1)[0] if '/' in vhd_path else ''
        for path in (vhd_path, avhd):
            r = ftp_cmd('DELE /baremetal/' + path)
            check('DELE %s refused' % path, r.startswith('550'), r)
            r = ftp_cmd('RNFR /baremetal/' + path, 'RNTO /baremetal/' + path + '.x')
            check('rename %s refused' % path, r.startswith('550'), r)
            r = ftp_store(path, b'x' * 100)
            check('STOR over %s refused' % path, r.startswith('550'), r)
        if folder:
            r = ftp_cmd('RNFR /baremetal/' + folder, 'RNTO /moved')
            check('rename of their folder refused', r.startswith('550'), r)

        # ---- writes with a checkpoint ----
        power(True, 'power on')
        end = time.time() + 40
        while time.time() < end and hd().get('percent', 0) == 0:
            time.sleep(1)
        check('the Amiga\'s writes went to the side file', hd().get('percent', 0) > 0, hd())
        check('the .vhd is byte for byte as before', get(vhd_path) == p1)
        for what in ('revert', 'merge'):
            r = api('PUT', '/v1/drives/hd0:' + what)
            check(what + ' while running: 409', r[0] == 409, r)
        r = api('PUT', '/v1/machine:reset')
        check('reset', r[0] == 200, r)
        time.sleep(4)

        # ---- revert ----
        power(False, 'power off')
        side = get(avhd)
        check('the side file is 64 MB and has the second and third starts\' numbers',
              side and len(side) == 64 << 20 and struct.pack('>I', 3) * 128 in side)
        r = api('PUT', '/v1/drives/hd0:revert')
        check('revert', r[0] == 200, r)
        h = settle()
        check('reverted: empty', h.get('checkpoint') == 'active' and h.get('percent') == 0, h)
        check('the .vhd still as before', get(vhd_path) == p1)
        power(True, 'power on after revert')
        time.sleep(4)
        check('writes again', hd().get('percent', 0) > 0, hd())

        # ---- merge: after the revert the Amiga counted from 1 again, so it wrote 2 ----
        power(False, 'power off')
        r = api('PUT', '/v1/drives/hd0:merge')
        check('merge', r[0] == 200, r)
        h = settle()
        check('merged: no checkpoint', h.get('checkpoint') == 'none' and not h.get('error'), h)
        check('side file gone', get(avhd) is None)
        p2 = booted(p1, 2)
        got = get(vhd_path)
        check('the .vhd is byte for byte the old one plus the second start\'s writes (not the third\'s)', got == p2,
              got and number(got))

        # ---- a restart of the machine with a checkpoint there ----
        r = api('PUT', '/v1/drives/hd0:checkpoint?size=64')
        check('take again', r[0] == 200, r)
        settle()
        seen = serial().count(b'[H6] FTP on')
        said = serial().count(b'has a checkpoint')
        r = api('PUT', '/v1/machine:reboot')
        check('reboot', r[0] == 200, r)
        end = time.time() + 150
        while time.time() < end and serial().count(b'[H6] FTP on') <= seen:
            time.sleep(1)
        wait_ftp()
        time.sleep(4)
        check('start-up found the checkpoint', serial().count(b'has a checkpoint') > said)
        h = hd()
        check('start-up attached through it', h.get('checkpoint') == 'active' and h.get('percent', 0) > 0, h)
        check('the .vhd not written since', get(vhd_path) == p2)
        power(False, 'power off')
        r = api('PUT', '/v1/drives/hd0:merge')
        check('merge after the restart', r[0] == 200, r)
        settle()
        p3 = booted(p2, 3)
        check('the .vhd has the third start\'s writes and nothing else new', get(vhd_path) == p3)

        # ---- and plain again ----
        power(True, 'power on without a checkpoint')
        got = wait_number(vhd_path, 4)
        p4 = booted(p3, 4)
        check('written in place again', got == p4, got and number(got))
        power(False, 'power off at the end')
    except Exception as e:
        import traceback
        traceback.print_exc()
        fails.append('exception %r' % e)
        p4 = None
    finally:
        time.sleep(3)
        q.kill()
        q.wait()
    r = subprocess.run(['fsck.vfat', '-n', 'stick.img'], capture_output=True, text=True)
    print(r.stdout)
    check('fsck clean', r.returncode == 0, r.returncode)
    sh('mcopy', '-n', '-i', 'stick.img', '::baremetal/' + vhd_path, 'out.vhd')
    check('the .vhd read off the stick image by mtools is the expected bytes', open('out.vhd', 'rb').read() == p4)
    check('no .avhd left', subprocess.run(['mdir', '-i', 'stick.img', '::baremetal/' + avhd], capture_output=True).returncode != 0)
    print('\n'.join(l for l in serial().decode('latin-1').split('\n') if 'heckpoint' in l or 'drive' in l.lower() or 'PANIC' in l.upper())[:3000])


shutil.rmtree(W, ignore_errors=True)
for which in (sys.argv[1:] or ['config', 'plain']):
    print('=== %s' % which, flush=True)
    if which == 'config':
        scenario('config', {
            'configs/Workbench.cfg': b'kickstart=roms/kick.rom\nfastmem=0\nharddrive=harddrives/Work.vhd\n',
            'configs/default.txt': b'config=Workbench\n',
            'roms/kick.rom': rom,
        }, 'harddrives/Work.vhd', True)
    else:
        scenario('plain', {}, 'drive.vhd', False)
print('%d passed, %d failed: %s' % (passes, len(fails), fails))
