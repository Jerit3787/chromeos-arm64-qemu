#!/usr/bin/env python3
"""Puts this project's files into a ChromeOS disk image while the VM is off.

  guest_update.py IMAGE PACK            install or update; does nothing if the image already has this pack
  guest_update.py IMAGE PACK --check    exit 0: up to date, 1: there is something to do
  guest_update.py IMAGE PACK --list     show what would change

PACK is a folder with pack.json:
  {"version": "...", "files": [{"from": "x", "to": "/usr/x", "mode": "755", "label": "cros_system_file"}, ...],
   "trees": [{"from": "folder", "to": "/lib/x", "label": "...", "labels": {".ko": "..."}}], "links": [{"to": "/usr/lib64/a.so", "target": "a.so.1"}],
   "edits": [{"file": "/etc/x", "find": "old", "put": "new"} or {"file": "/etc/x", "append": "text"}],
   "patches": [{"file": "/opt/x", "with": "x/patch.py"}],   its patch(data) returns the new contents, or raises ValueError
   "wrap": [{"from": "x", "to": "/sbin/x"}]}          the original is kept as /sbin/x.real
Only the system partition (ROOT-A) is changed; accounts and files are elsewhere. A copy-on-write copy of the image
(IMAGE.before-update) is made first, and comes back if anything goes wrong. Needs e2fsprogs."""
import hashlib, json, os, re, shutil, struct, subprocess, sys, tempfile
from pathlib import Path

STAMP = '/etc/vm-pack-version'
SBIN = next((p for p in (os.environ.get('E2FSPROGS'), '/opt/homebrew/opt/e2fsprogs/sbin', '/usr/local/opt/e2fsprogs/sbin') if p and Path(p, 'debugfs').exists()), '')
class Failure(Exception): pass


def root_offset(image):
    """Where ROOT-A starts, from the image's partition table."""
    with open(image, 'rb') as f:
        head = f.read(512 * 34)
    if head[512:520] != b'EFI PART': raise Failure(f'{image} is not a disk image')
    count, size = struct.unpack_from('<II', head, 512 + 80)
    for i in range(min(count, 128)):
        e = head[1024 + i * size:1024 + (i + 1) * size]
        if e[56:128].decode('utf-16le', 'replace').rstrip('\0') == 'ROOT-A': return struct.unpack_from('<Q', e, 32)[0] * 512
    raise Failure(f'{image} has no ROOT-A partition')


class Root:
    """The system partition, through debugfs."""
    def __init__(self, image, tmp):
        self.image, self.off, self.tmp = image, root_offset(image), Path(tmp)
        self.dev = f'{image}?offset={self.off}'; self.n = 0

    def run(self, cmds, write=False):
        f = self.tmp / 'cmds'; f.write_text('\n'.join(cmds) + '\n')
        r = subprocess.run([f'{SBIN}/debugfs', *(['-w'] if write else []), '-f', str(f), self.dev], capture_output=True, text=True, errors='replace')
        return r.stdout, '\n'.join(l for l in r.stderr.splitlines() if l.strip() and not l.startswith('debugfs 1'))

    def new(self):
        self.n += 1; return self.tmp / f'f{self.n}'

    def read_many(self, paths):
        """{path: (kind, contents or the link's target, mode, label)} of those that exist."""
        paths = list(dict.fromkeys(paths)); cmds, files, out = [], {}, {}
        for p in paths: files[p] = self.new(), self.new(); cmds += [f'stat "{p}"', f'dump "{p}" {files[p][0]}', f'ea_get -f {files[p][1]} "{p}" security.selinux']
        parts = re.split(r'^debugfs: stat "(.*)"$', self.run(cmds)[0], flags=re.M)
        for p, text in zip(parts[1::2], parts[2::2]):
            m = re.search(r'Type: (\w+)\s+Mode:\s+(\d+)', text)
            if not m: continue
            d, l = files[p]; t = re.search(r'link dest: "(.*)"', text)
            data = t.group(1).encode() if t else d.read_bytes() if m.group(1) == 'regular' else b''
            out[p] = m.group(1), data, m.group(2)[-4:], l.read_bytes().rstrip(b'\0').decode() if l.exists() else ''
        for d, l in files.values(): d.unlink(missing_ok=True); l.unlink(missing_ok=True)
        return out

    def read(self, path):
        """(bytes, mode, label) of a regular file, or None."""
        got = self.read_many([path]).get(path)
        if got and got[0] != 'regular': raise Failure(f'{path} is a {got[0]}, not a file')
        return got and got[1:]

    def allow_writing(self):
        """ChromeOS marks the partition read-only with an unknown feature bit; clear it (as its own dev tools do)."""
        with open(self.image, 'r+b') as f:
            f.seek(self.off + 0x464 + 3)
            if f.read(1) != b'\0': f.seek(-1, 1); f.write(b'\0')

    def write_many(self, items, folders={}):
        """items: (path, kind, contents or target, mode, label). A new folder gets the label of what is first put in it, or the one in
        folders, {path: label}, for it and everything inside."""
        labels, c, seen = {}, [], set()
        def label_file(l):
            if l not in labels: labels[l] = self.new(); labels[l].write_bytes(l.encode() + b'\0')
            return labels[l]
        parents = [str(q) for i in items for q in Path(i[0]).parents][::-1]; have = self.read_many(parents + [i[0] for i in items]); temp = []
        for path, kind, data, mode, lab in items:
            for q in [str(q) for q in Path(path).parents][::-1]:
                if q in seen or q in have: continue
                seen.add(q); c += [f'mkdir "{q}"', f'sif "{q}" mode 040755', f'sif "{q}" uid 0', f'sif "{q}" gid 0', f'ea_set -f {label_file(next((v for k, v in folders.items() if q == k or q.startswith(k + "/")), lab))} "{q}" security.selinux']
            if path in have:
                if have[path][0] == 'directory': raise Failure(f'{path} is a folder')
                c.append(f'rm "{path}"')
            if kind == 'symlink': c.append(f'symlink "{path}" "{data.decode()}"')
            else: d = self.new(); d.write_bytes(data); temp.append(d); c += [f'write {d} "{path}"', f'sif "{path}" mode 010{mode}']
            c += [f'sif "{path}" uid 0', f'sif "{path}" gid 0', f'ea_set -f {label_file(lab)} "{path}" security.selinux']
        _, err = self.run(c, True); got = self.read_many([i[0] for i in items])
        for d in temp: d.unlink()
        for path, kind, data, mode, lab in items:
            if got.get(path) != (kind, data, mode, lab): raise Failure(f"{path} wasn't written correctly. {err[:200]}")

    def write(self, path, data, mode, label): self.write_many([(path, 'regular', data, mode, label)])


def label(name): return name if ':' in name else f'u:object_r:{name}:s0'

def inside(folder): return sorted(p for p in folder.rglob('*') if p.is_file())

def pack_files(pack, conf):
    """Every file of the pack that ends up in the image, for the checksum."""
    return [pack / f['from'] for k in ('files', 'wrap') for f in conf.get(k, [])] + [pack / f['with'] for f in conf.get('patches', [])] + [p for t in conf.get('trees', []) for p in inside(pack / t['from'])]

def plan(root, pack, conf):
    """[(path, kind, contents, mode, label)] of everything that is missing or different."""
    want = [(f['to'], 'regular', (pack / f['from']).read_bytes(), f['mode'][-4:].zfill(4), label(f['label'])) for f in conf.get('files', [])]
    want += [(t['to'] + '/' + p.relative_to(pack / t['from']).as_posix(), 'regular', p.read_bytes(), '0644', label(t.get('labels', {}).get(p.suffix, t['label']))) for t in conf.get('trees', []) for p in inside(pack / t['from'])]
    want += [(l['to'], 'symlink', l['target'].encode(), '0777', label(l.get('label', 'cros_system_file'))) for l in conf.get('links', [])]
    edits, wraps, patches = conf.get('edits', []), conf.get('wrap', []), conf.get('patches', [])
    have = root.read_many([w[0] for w in want] + [e['file'] for e in edits + patches] + [w['to'] + x for w in wraps for x in ('', '.real')])
    for e in edits:
        now = have.get(e['file'])
        if not now: raise Failure(f"{e['file']} is missing")
        text = next((w[2] for w in want if w[0] == e['file']), now[1])
        if 'append' in e: new = text if e['append'].encode() in text else text + e['append'].encode()
        elif e['find'].encode() in text: new = text.replace(e['find'].encode(), e['put'].encode(), 1)
        elif not e['put'] or e['put'].encode() in text: new = text
        else: raise Failure(f"{e['file']} has changed: \"{e['find']}\" isn't in it")
        want = [w for w in want if w[0] != e['file']] + [(e['file'], 'regular', new, *now[2:])]
    for p in patches:
        now = have.get(p['file'])
        if not now: raise Failure(f"{p['file']} is missing")
        code = {}; exec(compile((pack / p['with']).read_text(), p['with'], 'exec'), code)
        try: want.append((p['file'], 'regular', code['patch'](now[1]), *now[2:]))
        except ValueError as e: raise Failure(f"{p['file']}: {e}")
    for w in wraps:
        data, now, real = (pack / w['from']).read_bytes(), have.get(w['to']), have.get(w['to'] + '.real')
        if not now: raise Failure(f"{w['to']} is missing")
        if not real: want.append((w['to'] + '.real', *now))
        want.append((w['to'], now[0], data, *now[2:]))
    return [w for w in want if have.get(w[0]) != w[1:]]

def in_use(image): return subprocess.run(['/usr/sbin/lsof', '-t', '--', str(image)], capture_output=True, text=True).stdout.split()


def main(argv):
    flags = [a for a in argv if a.startswith('--')]; args = [a for a in argv if not a.startswith('--')]
    if len(args) != 2 or set(flags) - {'--check', '--list'}: print(__doc__, file=sys.stderr); return 2
    if not SBIN: raise Failure('e2fsprogs is missing (brew install e2fsprogs)')
    image, pack = Path(args[0]).resolve(), Path(args[1]).resolve(); conf = json.loads((pack / 'pack.json').read_text())
    with tempfile.TemporaryDirectory(prefix='guest', dir='/tmp') as tmp:      # debugfs can't handle spaces in paths
        link = Path(tmp, 'image'); link.symlink_to(image); root = Root(str(link), tmp)
        digest = hashlib.sha256(b''.join([json.dumps(conf, sort_keys=True).encode()] + [p.read_bytes() for p in pack_files(pack, conf)])).hexdigest()
        stamp = f"{conf['version']} {digest}\n".encode(); have = root.read(STAMP)
        if '--check' in flags: return 0 if have and have[0] == stamp else 1
        if have and have[0] == stamp: print('up to date'); return 0
        todo = plan(root, pack, conf)
        for t in todo: print(t[0], flush=True)
        if '--list' in flags: return 0
        if in_use(image): raise Failure('the VM is running; shut it down first')
        backup = image.with_name(image.name + '.before-update'); backup.unlink(missing_ok=True)
        subprocess.run(['/bin/cp', '-c', str(image), str(backup)], check=True)
        try:
            root.allow_writing()
            r = subprocess.run([f'{SBIN}/e2fsck', '-fy', root.dev], capture_output=True, text=True, errors='replace')
            if r.returncode > 1: raise Failure('the system partition is damaged: ' + (r.stdout.strip().splitlines() or ['?'])[-1])
            if r.returncode: print('repaired the system partition', flush=True)
            root.write_many(todo, {t['to']: label(t['label']) for t in conf.get('trees', [])})
            r = subprocess.run([f'{SBIN}/e2fsck', '-fn', root.dev], capture_output=True, text=True, errors='replace')
            if r.returncode: raise Failure('the system partition has errors: ' + (r.stdout.strip().splitlines() or ['?'])[-1])
            root.write(STAMP, stamp, '0644', label('cros_conf_file'))         # last: an interrupted update runs again
        except BaseException:
            os.replace(backup, image); raise
        print(f"updated to {conf['version']} ({len(todo)} files)"); return 0

if __name__ == '__main__':
    try: sys.exit(main(sys.argv[1:]))
    except Failure as e: print(f'guest_update: {e}', file=sys.stderr); sys.exit(3)
