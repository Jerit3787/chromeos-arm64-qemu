#!/usr/bin/env python3
"""tools/setup.py with a small made-up ChromeOS download. Run: python3 tests/app/test_setup.py"""
import hashlib, json, os, shutil, struct, subprocess, sys, tempfile, unittest, zipfile
from pathlib import Path
R = Path(__file__).resolve().parents[2]; sys.path.insert(0, str(R / 'tools')); import guest_update as g
def gpt(path):
    with open(path, 'rb') as f:
        f.seek(512); h = f.read(92); f.seek(struct.unpack_from('<Q', h, 72)[0] * 512); out = {}
        for i in range(128):
            e = f.read(128)
            if e[:16] != bytes(16): out[e[56:].decode('utf-16le').rstrip('\0')] = i + 1, *struct.unpack_from('<QQ', e, 32), e[16:32]
        return out
class T(unittest.TestCase):
    def setUp(self):
        self.d = Path(tempfile.mkdtemp(prefix='set up', dir='/tmp')); d = self.d; self.home = d / 'home'; (self.home / 'images').mkdir(parents=True)
        t = d / 'tree'; (t / 'sbin').mkdir(parents=True); (t / 'root').mkdir(); (t / 'sbin/tool').write_text('original'); fs = Path('/tmp', d.name.replace(' ', '') + '.ext4')
        subprocess.run([g.SBIN + '/mke2fs', '-q', '-t', 'ext4', '-d', str(t), str(fs), '16384k'], check=True); root = fs.read_bytes(); fs.unlink()
        img = bytearray(4096 * 512) + b'O' * 512 * 8 + b'E' * 512 * 16; img += bytes(-len(img) % 512); at = len(img) // 512; img += root + bytes(512 * 40)
        img[512:520] = b'EFI PART'; struct.pack_into('<QII', img, 512 + 72, 2, 128, 128)
        for i, (n, a, b) in {0: ('STATE', 3000, 3007), 1: ('KERN-A', 3100, 3200), 2: ('ROOT-A', at, at + len(root) // 512 - 1), 7: ('OEM', 4096, 4103), 11: ('EFI-SYSTEM', 4104, 4119)}.items():
            e = 1024 + i * 128; img[e:e + 32] = bytes([i + 1]) * 32; struct.pack_into('<QQ', img, e + 32, a, b); x = n.encode('utf-16le'); img[e + 56:e + 56 + len(x)] = x
        self.zip = d / 'os image.zip'
        with zipfile.ZipFile(self.zip, 'w', zipfile.ZIP_DEFLATED) as z: z.writestr('chromeos.bin', bytes(img))
        self.root = root; p = self.home / 'pack'; p.mkdir(); (p / 'a').write_text('driver'); self.pack('1'); self.source(hashlib.sha256(self.zip.read_bytes()).hexdigest())
        self.image = self.home / 'images/vm.bin'; self.env = dict(os.environ, SETUP_HOME=str(self.home), SETUP_PACK=str(p), SETUP_SOURCE=str(d / 'source.json'), SETUP_SKIP_MAC_CHECK='1')
    def tearDown(self): shutil.rmtree(self.d)
    def pack(self, v): (self.home / 'pack/pack.json').write_text(json.dumps({'version': v, 'files': [{'from': 'a', 'to': '/usr/a', 'mode': '644', 'label': 'cros_system_file'}]}))
    def source(self, sha): (self.d / 'source.json').write_text(json.dumps({'name': 'ChromeOS 1', 'url': 'file://' + str(self.zip).replace(' ', '%20'), 'sha256': sha, 'size': self.zip.stat().st_size}))
    def run_(self, *a): return subprocess.run([sys.executable, str(R / 'tools/setup.py'), '--image', 'images/vm.bin', '--storage', '1', *a], capture_output=True, text=True, env=self.env)
    def read(self, p):
        t = tempfile.mkdtemp(dir='/tmp'); l = Path(t, 'i'); l.symlink_to(self.image); r = g.Root(str(l), t).read_many([p]).get(p); shutil.rmtree(t); return r
    def test_from_nothing(self):
        self.assertEqual(self.run_('--check').returncode, 1); r = self.run_(); self.assertEqual(r.returncode, 0, r.stdout + r.stderr); self.assertIn('@done', r.stdout)
        steps = [l for l in r.stdout.splitlines() if l.startswith('@step')]; self.assertTrue(steps[0].startswith(f'@step 1 {len(steps)} '), steps)
        p = gpt(self.image); self.assertEqual([p[n][0] for n in ('STATE', 'ROOT-A', 'OEM', 'EFI-SYSTEM')], [1, 3, 8, 12])
        self.assertEqual(p['ROOT-A'][3].hex(), 'd43ff72b4ab34b85829231f6ca028bbc')
        b = self.image.read_bytes(); self.assertEqual(b[p['OEM'][1] * 512:][:512 * 8], b'O' * 4096); self.assertEqual(b[p['EFI-SYSTEM'][1] * 512:][:512 * 16], b'E' * 8192)
        ranges = sorted((v[1], v[2]) for v in p.values()); self.assertTrue(all(x[1] < y[0] for x, y in zip(ranges, ranges[1:])), 'partitions overlap'); self.assertLess(ranges[-1][1], len(b) // 512 - 33)
        self.assertEqual(p['STATE'][2] - p['STATE'][1] + 1, 1 << 21); self.assertEqual(b[p['STATE'][1] * 512 + 0x438:][:2], b'\x53\xef', 'no file system for accounts')
        self.assertTrue(b[p['STATE'][1] * 512 + 0x45c + 1] & 8, 'no stable inode numbers: nobody could sign in')
        self.assertEqual(self.read('/usr/a')[1], b'driver'); self.assertIn(b'ssh-', self.read('/root/.ssh/authorized_keys')[1]); self.assertEqual(self.read('/root/.ssh/authorized_keys')[2], '0600')
        self.assertTrue((self.home / 'testing_rsa').exists()); self.assertEqual(self.run_('--check').returncode, 0); self.assertFalse(list(self.home.glob('images/*.new*')))
        self.assertEqual(subprocess.run(['/usr/sbin/gpt', '-r', 'show', str(self.image)], capture_output=True).returncode, 0)
    def test_update_keeps_accounts(self):
        self.run_(); p = gpt(self.image); at = p['STATE'][1] * 512 + (100 << 20)
        with open(self.image, 'r+b') as f: f.seek(at); f.write(b'my account')
        self.zip.unlink(); (self.home / 'pack/a').write_text('driver 2'); self.pack('2'); self.assertEqual(self.run_('--check').returncode, 2); r = self.run_(); self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(self.read('/usr/a')[1], b'driver 2')
        with open(self.image, 'rb') as f: f.seek(at); self.assertEqual(f.read(10), b'my account')
    def test_wrong_download(self):
        self.source('0' * 64); r = self.run_(); self.assertNotEqual(r.returncode, 0); self.assertIn('@error', r.stdout); self.assertFalse(self.image.exists()); self.assertEqual(self.run_('--check').returncode, 1)
    def test_resumes_a_download(self):
        part = self.home / 'work/download' / 'os image.zip.part'; part.parent.mkdir(parents=True); part.write_bytes(self.zip.read_bytes()[:1000]); r = self.run_(); self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
    def test_percentage(self):
        lines = [l.split(' ', 2) for l in self.run_().stdout.splitlines() if l.startswith('@progress')]; self.assertTrue(lines)
        for _, part, text in lines: self.assertRegex(text, r'^\d+% · \S'); self.assertAlmostEqual(int(text.split('%')[0]), float(part) * 100, delta=1.1)
        self.assertTrue(any(t.startswith('100% · Unpacking') for *_, t in lines), lines)
    def test_speed_and_time_left(self):
        import setup
        p = setup.Pace(1000e6); self.assertEqual(p.text(0, 100e6), '0.10 of 1.00 GB')                      # already there from an earlier try: not speed
        for t in range(1, 11): x = p.text(t, 100e6 + t * 5e6)
        self.assertEqual(x, '0.15 of 1.00 GB, 5.0 MB/s, about 3 minutes left')
        for t in range(11, 31): x = p.text(t, 150e6 + (t - 10) * 20e6)                                      # faster now: only the last seconds count
        self.assertEqual(x, '0.55 of 1.00 GB, 20.0 MB/s, less than a minute left')
        for t in range(31, 51): x = p.text(t, 550e6)
        self.assertEqual(x, '0.55 of 1.00 GB, waiting for the connection')
        self.assertEqual([setup.time_left(s) for s in (20, 61, 600, 7300)], ['less than a minute left', 'about 1 minute left', 'about 10 minutes left', 'about 2 hours left'])
    def test_no_network(self):
        self.zip.unlink(); r = self.run_(); self.assertNotEqual(r.returncode, 0); self.assertIn('@error', r.stdout); self.assertNotIn('Traceback', r.stderr)
unittest.main()
