#!/usr/bin/env python3
"""A processor of the VM that rings a virtio device's bell, or switches to a VM of its own, must not wait for QEMU's big lock.
   notify-lock.py QEMU KERNEL     needs zig; 1 GB of memory, about 20 s"""
import json, os, re, socket, subprocess, sys, tempfile, threading, time
qemu, kernel = sys.argv[1:3]
here = os.path.dirname(os.path.abspath(__file__)); t = tempfile.mkdtemp(prefix='nl')
subprocess.run(['zig', 'cc', '-target', 'aarch64-linux-musl', '-static', '-O2', '-s', '-o', t + '/init', here + '/notify-init.c'], check=True)
open(t + '/i.cpio', 'wb').write(subprocess.run(['cpio', '-o', '-H', 'newc'], cwd=t, input=b'init\n', capture_output=True, check=True).stdout)
p = subprocess.Popen([qemu, '-M', 'virt,gic-version=3,virtualization=on', '-accel', 'hvf', '-cpu', 'host,pauth=off', '-smp', '4', '-m', '1024', '-display', 'none', '-nodefaults', '-kernel', kernel, '-initrd', t + '/i.cpio',
    '-append', 'console=ttyAMA0 rdinit=/init lsm=capability quiet', '-serial', 'stdio', '-qmp', f'unix:{t}/q,server=on,wait=off', '-device', 'virtio-balloon-pci'],
    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
busy = []
def hold():   # writing out the VM's memory keeps the lock for as long as it takes
    s = socket.socket(socket.AF_UNIX); s.connect(t + '/q'); f = s.makefile('rw'); f.readline()
    def c(x, **a):
        f.write(json.dumps({'execute': x, 'arguments': a}) + '\n'); f.flush()
        while True:
            r = json.loads(f.readline())
            if 'return' in r or 'error' in r: return r
    c('qmp_capabilities'); end = time.time() + 3
    while time.time() < end:
        b = time.time(); r = c('pmemsave', val=0x40000000, size=512 << 20, filename='/dev/null'); busy.append((time.time() - b) * 1e3)
        if 'error' in r: print(r); break
        time.sleep(.02)
threading.Timer(25, p.kill).start(); res = {}; seen = []
for l in iter(p.stdout.readline, b''):
    l = l.decode(errors='replace').strip(); seen.append(l)
    if l.startswith(('START lock', 'START kvm')): threading.Thread(target=hold, daemon=True).start()
    m = re.match(r'RESULT (\S+) rings (\d+) slow (\d+) longest ([\d.]+) ms changes (\d+)', l)
    if m: res[m[1]] = (int(m[2]), int(m[3]), float(m[4]), int(m[5]))
rc = p.wait(); ok = True
def check(name, good, text):
    global ok; ok &= good; print('ok  ' if good else 'FAIL', name + ':', text)
check('host kept the lock busy', bool(busy) and max(busy) > 50, f'{len(busy)} times, longest {max(busy or [0]):.0f} ms')
# A busy Mac can hold up a processor for some ms as well, so the limit is a quarter of the time the lock was held, not a fixed one.
limit = max(busy or [0]) / 4; r = res.get('lock'); check('bell while the lock is taken', bool(r) and r[0] > 1000 and r[2] < limit, f'{r[0]} rings, {r[1]} over 2 ms, longest {r[2]} ms (limit {limit:.0f})' if r else 'no result')
r = res.get('kvm'); check('VM in the VM while the lock is taken', bool(r) and r[0] > 1000 and r[2] < limit, f'{r[0]} switches, {r[1]} over 2 ms, longest {r[2]} ms (limit {limit:.0f})' if r else 'no result')
r = res.get('remove'); check('bell while the device goes away', bool(r) and r[0] > 1000 and r[3] > 20, f'{r[0]} rings, {r[3]} removals and additions' if r else 'no result')
check('QEMU ended normally', rc == 0 and 'END' in seen, f'exit code {rc}')
if not ok and len(res) < 3: print('\n'.join(seen[-30:]))
subprocess.run(['rm', '-r', t]); sys.stdout.flush(); os._exit(0 if ok else 1)
