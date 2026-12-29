#!/usr/bin/env python3
"""tools/guest_update.py on a small made-up disk. Run: python3 tests/app/test_guest_update.py"""
import json, os, shutil, struct, subprocess, sys, tempfile, unittest
from pathlib import Path
R = Path(__file__).resolve().parents[2]; sys.path.insert(0, str(R / 'tools')); import guest_update as g
S, N = 2048, 32 << 20                                       # ROOT-A's first sector, its size
class T(unittest.TestCase):
    def setUp(self):
        self.d = Path(tempfile.mkdtemp(prefix='a b', dir='/tmp')); self.i = self.d / 'disk.bin'; self.p = self.d / 'pack'; self.p.mkdir()
        t = self.d / 'tree'; (t / 'sbin').mkdir(parents=True); (t / 'etc').mkdir(); (t / 'sbin/tool').write_text('original'); (t / 'sbin/tool').chmod(0o755); (t / 'etc/keep').write_text('keep')
        fs = self.d.parent / (self.d.name.replace(' ', '') + '.ext4'); self.fs = fs
        subprocess.run([g.SBIN + '/mke2fs', '-q', '-t', 'ext4', '-d', str(t), str(fs), f'{N >> 10}k'], check=True)
        head = bytearray(S * 512); head[512:520] = b'EFI PART'; struct.pack_into('<II', head, 512 + 80, 128, 128)
        for n, (a, b, name) in enumerate([(64, 100, 'STATE'), (S, S + N // 512 - 1, 'ROOT-A')]):
            struct.pack_into('<QQ', head, 1024 + n * 128 + 32, a, b); x = name.encode('utf-16le'); head[1024 + n * 128 + 56:1024 + n * 128 + 56 + len(x)] = x; head[1024 + n * 128] = 1
        self.i.write_bytes(bytes(head) + fs.read_bytes() + b'\0' * 4096)
        with open(self.i, 'r+b') as f: f.seek(S * 512 + 0x467); f.write(b'\xff')               # read-only marker, as in ChromeOS
        self.pack('1')
    def tearDown(self): shutil.rmtree(self.d); self.fs.unlink()
    def pack(self, version, **files):
        (self.p / 'a').write_text(files.get('a', 'new file')); (self.p / 'w').write_text(files.get('w', 'wrapper'))
        (self.p / 'pack.json').write_text(json.dumps({'version': version, 'files': [{'from': 'a', 'to': '/usr/share/My Dir/a', 'mode': '640', 'label': 'cros_system_file'}], 'wrap': [{'from': 'w', 'to': '/sbin/tool'}]}))
    def run_(self, *f): return subprocess.run([sys.executable, str(R / 'tools/guest_update.py'), str(self.i), str(self.p), *f], capture_output=True, text=True)
    def read(self, p):
        t = tempfile.mkdtemp(dir='/tmp'); l = Path(t, 'i'); l.symlink_to(self.i); r = g.Root(str(l), t).read(p); shutil.rmtree(t); return r
    def test_install_update_and_nothing_to_do(self):
        self.assertEqual(self.run_('--check').returncode, 1); r = self.run_(); self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.read('/usr/share/My Dir/a'), (b'new file', '0640', 'u:object_r:cros_system_file:s0'))
        self.assertEqual(self.read('/sbin/tool')[:2], (b'wrapper', '0755')); self.assertEqual(self.read('/sbin/tool.real')[:2], (b'original', '0755')); self.assertEqual(self.read('/etc/keep')[0], b'keep')
        self.assertEqual(self.run_('--check').returncode, 0); before = self.i.read_bytes(); self.assertIn('up to date', self.run_().stdout); self.assertEqual(self.i.read_bytes(), before)
        self.pack('2', w='wrapper 2'); self.assertEqual(self.run_('--check').returncode, 1); r = self.run_(); self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.read('/sbin/tool')[0], b'wrapper 2'); self.assertEqual(self.read('/sbin/tool.real')[0], b'original', 'the wrapper was wrapped')
    def test_same_version_new_contents(self):
        self.run_(); self.pack('1', a='changed'); self.assertEqual(self.run_('--check').returncode, 1); self.run_(); self.assertEqual(self.read('/usr/share/My Dir/a')[0], b'changed')
    def test_repairs_old_damage(self):
        t = tempfile.mkdtemp(dir='/tmp'); l = Path(t, 'i'); l.symlink_to(self.i); r = g.Root(str(l), t); r.allow_writing()
        r.run(['sif /etc/keep links_count 7'], True); shutil.rmtree(t)                                # a wrong link count
        r = self.run_(); self.assertEqual(r.returncode, 0, r.stderr); self.assertIn('repaired', r.stdout); self.assertEqual(self.read('/etc/keep')[0], b'keep')
    def more(self, **k):
        c = json.loads((self.p / 'pack.json').read_text()); c.update(k); (self.p / 'pack.json').write_text(json.dumps(c))
    def test_trees_links_and_edits(self):
        for n in range(150): f = self.p / f'mods/kernel/d{n % 7}/m{n}.ko'; f.parent.mkdir(parents=True, exist_ok=True); f.write_text(f'module {n}')
        (self.p / 'mods/modules.dep').write_text('dep')
        self.more(trees=[{'from': 'mods', 'to': '/lib/modules/x', 'label': 'cros_kernel_modules', 'labels': {'.ko': 'ko_file'}}], links=[{'to': '/usr/lib64/liba.so', 'target': 'liba.so.1'}],
                  edits=[{'file': '/etc/keep', 'find': 'keep', 'put': 'kept'}, {'file': '/sbin/tool', 'append': '\n--flag'}], wrap=[])
        r = self.run_(); self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.read('/lib/modules/x/kernel/d2/m149.ko'), (b'module 149', '0644', 'u:object_r:ko_file:s0')); self.assertEqual(self.read('/lib/modules/x/modules.dep')[2], 'u:object_r:cros_kernel_modules:s0')
        t = tempfile.mkdtemp(dir='/tmp'); l = Path(t, 'i'); l.symlink_to(self.i); q = g.Root(str(l), t).read_many(['/usr/lib64/liba.so', '/lib/modules/x/kernel', '/nothing']); shutil.rmtree(t)
        self.assertEqual(q['/usr/lib64/liba.so'][:2], ('symlink', b'liba.so.1')); self.assertEqual(q['/lib/modules/x/kernel'][0], 'directory'); self.assertEqual(q['/lib/modules/x/kernel'][3], 'u:object_r:cros_kernel_modules:s0'); self.assertNotIn('/nothing', q)
        self.assertEqual(self.read('/etc/keep')[0], b'kept'); self.assertEqual(self.read('/sbin/tool')[:2], (b'original\n--flag', '0755'))
        self.assertEqual(self.run_('--check').returncode, 0); self.more(version='2'); r = self.run_(); self.assertIn('(0 files)', r.stdout + r.stderr)      # the edits aren't made twice
    def test_an_edit_that_no_longer_fits(self):
        before = self.i.read_bytes(); self.more(edits=[{'file': '/etc/keep', 'find': 'something else', 'put': 'x'}]); r = self.run_()
        self.assertEqual(r.returncode, 3); self.assertIn('/etc/keep', r.stderr); self.assertEqual(self.i.read_bytes(), before)
    def patcher(self, old, new):
        (self.p / 'fix').mkdir(exist_ok=True); (self.p / 'fix/patch.py').write_text(f"def patch(data):\n    if {new!r} in data: return data\n    if {old!r} not in data: raise ValueError('not the one this was written for')\n    return data.replace({old!r}, {new!r})\n")
        self.more(patches=[{'file': '/etc/keep', 'with': 'fix/patch.py'}])
    def test_patches_a_file_that_is_in_the_image(self):
        self.patcher(b'ee', b'oo'); label = self.read('/etc/keep')[1:]; r = self.run_(); self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.read('/etc/keep'), (b'koop', *label)); self.assertEqual(self.run_('--check').returncode, 0)
        self.more(version='2'); r = self.run_(); self.assertIn('(0 files)', r.stdout + r.stderr)
        self.patcher(b'oo', b'aa'); self.assertEqual(self.run_('--check').returncode, 1, 'a new patch was not noticed')
    def test_a_patch_that_does_not_fit(self):
        before = self.i.read_bytes(); self.patcher(b'xx', b'yy'); r = self.run_()
        self.assertEqual(r.returncode, 3); self.assertIn('/etc/keep', r.stderr); self.assertIn('not the one', r.stderr); self.assertEqual(self.i.read_bytes(), before)
    def test_a_file_replaces_a_link(self):
        self.more(links=[{'to': '/usr/share/My Dir/a', 'target': 'b'}], files=[], wrap=[]); self.run_(); self.pack('2'); r = self.run_(); self.assertEqual(r.returncode, 0, r.stderr); self.assertEqual(self.read('/usr/share/My Dir/a')[0], b'new file')
    def test_failure_puts_the_image_back(self):
        before = self.i.read_bytes(); (self.p / 'a').write_bytes(os.urandom(N)); r = self.run_()      # doesn't fit
        self.assertEqual(r.returncode, 3, r.stdout + r.stderr); self.assertEqual(self.i.read_bytes(), before)
    def test_list_changes_nothing(self):
        before = self.i.read_bytes(); r = self.run_('--list'); self.assertIn('/sbin/tool.real', r.stdout); self.assertEqual(self.i.read_bytes(), before)
    def test_refuses_a_running_vm(self):
        before = self.i.read_bytes()
        with open(self.i, 'rb'): self.assertEqual(self.run_().returncode, 3)
        self.assertEqual(self.i.read_bytes(), before)
    def test_not_a_disk(self): self.i.write_bytes(bytes(1 << 20)); self.assertEqual(self.run_().returncode, 3)
unittest.main()
