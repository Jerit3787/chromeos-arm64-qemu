#!/usr/bin/env python3
"""Sets up the ChromeOS VM, or updates its drivers; the app runs it before every start.

  setup.py [--image FILE] [--storage GB]     do whatever is left to do
  setup.py --check                           exit 0: ready to start, 1: there is work, 2: only an update of the drivers

With no disk image yet, it downloads ChromeOS from Google (guest/source.json), makes the disk and adds this project's drivers.
An existing image only gets the drivers that changed: accounts, files and apps stay as they are.
Progress for the app: "@step N TOTAL Title", "@progress FRACTION Detail", "@done", "@error Message"."""
import argparse, hashlib, json, os, shutil, struct, subprocess, sys, tempfile, time, uuid, zipfile, zlib
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent)); import guest_update as g
from urllib.parse import unquote

HOME = Path(os.environ.get('SETUP_HOME') or Path(__file__).resolve().parents[1])
PACK = Path(os.environ.get('SETUP_PACK') or HOME / 'work/guest-pack')
SOURCE = Path(os.environ.get('SETUP_SOURCE') or HOME / 'guest/source.json')
ROOT_ID = uuid.UUID('2bf73fd4-b34a-854b-8292-31f6ca028bbc')          # start-rauru.sh starts from this partition
MB = 2048                                                            # sectors
BREW = {'swtpm': 'bin/swtpm', 'e2fsprogs': 'sbin/debugfs', 'glib': 'lib/libglib-2.0.0.dylib', 'pixman': 'lib/libpixman-1.0.dylib', 'gnutls': 'lib/libgnutls.30.dylib',
        'libpng': 'lib/libpng16.16.dylib', 'jpeg-turbo': 'lib/libjpeg.8.dylib', 'zstd': 'lib/libzstd.1.dylib', 'libslirp': 'lib/libslirp.0.dylib',
        'libusb': 'lib/libusb-1.0.0.dylib', 'libssh': 'lib/libssh.4.dylib', 'capstone': 'lib/libcapstone.5.dylib'}
class Failure(Exception): pass
def say(*a): print(*a, flush=True)
_last = [0.0]
def progress(part, detail):
    if part >= 1 or time.monotonic() - _last[0] > .2: _last[0] = time.monotonic(); say(f'@progress {min(part, 1):.3f} {int(min(part, 1) * 100)}% · {detail}')


def check_mac():
    if os.environ.get('SETUP_SKIP_MAC_CHECK'): return
    if os.uname().machine != 'arm64': raise Failure('This needs a Mac with Apple silicon.')
    missing = [n for n, f in BREW.items() if not Path('/opt/homebrew/opt', n, f).exists()]
    if missing: raise Failure('Some helper programs are missing. Install them with Homebrew, then try again:\nbrew install ' + ' '.join(missing))
    for f, what in ((HOME / 'work/rauru-vm/bin/qemu-system-aarch64', 'QEMU'), (HOME / 'tpm/cros-tpm', 'The TPM helper'), (PACK / 'pack.json', 'The drivers for ChromeOS')):
        if not f.exists(): raise Failure(f"{what} hasn't been built yet. See docs/building.md.\nMissing: {f.relative_to(HOME)}")


def good(path, src, detail):
    """Whether the file is exactly the one that was tested."""
    if not path.is_file() or path.stat().st_size != src['size']: return False
    h, n = hashlib.sha256(), 0
    with open(path, 'rb') as f:
        while b := f.read(4 << 20): h.update(b); n += len(b); progress(n / src['size'], detail)
    return h.hexdigest() == src['sha256']

def time_left(seconds):
    if seconds < 60: return 'less than a minute left'
    n, unit = (round(seconds / 60), 'minute') if seconds < 5400 else (round(seconds / 3600), 'hour')
    return f"about {n} {unit}{'s' * (n != 1)} left"

class Pace:
    """Says how a download is doing. The speed is that of the last 10 seconds."""
    def __init__(self, total): self.total, self.seen = total, []
    def text(self, now, size):
        self.seen = [x for x in self.seen if x[0] >= now - 10] + [(now, size)]; (t, n), out = self.seen[0], f'{size / 1e9:.2f} of {self.total / 1e9:.2f} GB'
        if now - t < 2: return out                                                # too early to tell
        speed = (size - n) / (now - t)
        return f'{out}, {speed / 1e6:.1f} MB/s, {time_left((self.total - size) / speed)}' if speed >= 1000 else out + ', waiting for the connection'

def download(src):
    name = unquote(src['url'].rsplit('/', 1)[1]); folder = HOME / 'work/download'; file, part = folder / name, folder / (name + '.part'); total = src['size']
    for f in ([HOME / src['local']] if src.get('local') else []) + [file]:
        if good(f, src, 'Checking the download'): return f
    folder.mkdir(parents=True, exist_ok=True)
    if part.exists() and part.stat().st_size >= total: part.unlink()              # nothing left to resume
    p = subprocess.Popen(['/usr/bin/curl', '-fsSL', '--retry', '5', '--connect-timeout', '20', '--speed-limit', '1000', '--speed-time', '60', '-C', '-', '-o', str(part), src['url']], stderr=subprocess.PIPE, text=True)
    pace = Pace(total)
    try:
        while p.poll() is None:
            n = part.stat().st_size if part.exists() else 0; progress(n / total, pace.text(time.monotonic(), n)); time.sleep(.1)
    finally:
        if p.poll() is None: p.terminate(); p.wait()                              # what is there is kept, for the next try
    if p.returncode: raise Failure('The download stopped. Check the internet connection and try again; it goes on where it stopped.\n' + p.stderr.read().strip()[:200])
    if not good(part, src, 'Checking the download'): part.unlink(missing_ok=True); raise Failure("The download isn't the file that was expected, so it was deleted. Please try again.")
    os.replace(part, file); return file


def partitions(head):
    """{number: (type, first, sectors, name)} from the start of a disk."""
    if head[512:520] != b'EFI PART': raise Failure("Google's file isn't a disk image")
    lba, count, size = struct.unpack_from('<QII', head, 512 + 72); out = {}
    for i in range(min(count, 128)):
        e = head[lba * 512 + i * size:][:128]
        if e[:16] != bytes(16): a, b = struct.unpack_from('<QQ', e, 32); out[i + 1] = e[:16], a, b - a + 1, e[56:].decode('utf-16le').rstrip('\0')
    return out

def write_gpt(f, parts, total):
    """parts: {number: (type, first, sectors, name)}"""
    table = bytearray(128 * 128); disk = uuid.uuid4().bytes_le
    for n, (kind, first, size, name) in parts.items():
        struct.pack_into('<16s16sQQQ', table, (n - 1) * 128, kind, (ROOT_ID if name == 'ROOT-A' else uuid.uuid4()).bytes_le, first, first + size - 1, 0)
        x = name.encode('utf-16le'); table[(n - 1) * 128 + 56:(n - 1) * 128 + 56 + len(x)] = x
    def head(here, other, at):
        h = bytearray(struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 0x10000, 92, 0, 0, here, other, 34, total - 34, disk, at, 128, 128, zlib.crc32(table)))
        struct.pack_into('<I', h, 16, zlib.crc32(h)); return bytes(h).ljust(512, b'\0')
    mbr = bytearray(512); struct.pack_into('<BBBBBBBBII', mbr, 446, 0, 0, 2, 0, 0xee, 255, 255, 255, 1, min(total - 1, 0xffffffff)); mbr[510:] = b'\x55\xaa'
    f.seek(0); f.write(mbr + head(1, total - 1, 2) + table); f.seek((total - 33) * 512); f.write(table + head(total - 1, 1, total - 33))

def make_disk(zip_path, out, storage):
    """Google's system partition in a new layout, with room for accounts and apps at the end."""
    with zipfile.ZipFile(zip_path) as z:
        info = max(z.infolist(), key=lambda i: i.file_size)
        with z.open(info) as src, open(out, 'wb') as f:
            head = src.read(512 * 64); old = partitions(head); names = {v[3]: n for n, v in old.items()}
            if not {'ROOT-A', 'STATE'} <= set(names): raise Failure("Google's file has no system partition")
            keep = {names[n]: old[names[n]][2] for n in ('ROOT-A', 'OEM', 'EFI-SYSTEM') if n in names}; new, at = {}, MB
            # The other system partition stays tiny: a ChromeOS update must not fit, since it would replace the drivers.
            for n in sorted(old, key=lambda n: (n == names['STATE'], n)):
                size = keep.get(n) or {'STATE': storage << 21, 'KERN-A': 64 * MB, 'KERN-B': 64 * MB, 'ROOT-B': 2 * MB}.get(old[n][3], MB)
                new[n] = old[n][0], at, size, old[n][3]; at += -(-size // MB) * MB
            total = at + MB; f.truncate(total * 512); pos = len(head) // 512; end = max(old[n][1] + keep[n] for n in keep)
            for n in sorted(keep, key=lambda n: old[n][1]):
                first, size = old[n][1], keep[n]
                if first < pos: raise Failure("Google's file has an unexpected layout")
                while pos < first: b = src.read(min(8 * MB, first - pos) * 512); pos += len(b) // 512; progress(pos / end, 'Unpacking ChromeOS')
                f.seek(new[n][1] * 512); left = size * 512
                while left:
                    b = src.read(min(4 << 20, left)); left -= len(b); pos += len(b) // 512
                    if not b: raise Failure("Google's file is cut short")
                    if b.count(0) == len(b): f.seek(len(b), 1)                    # leave a hole
                    else: f.write(b)
                    progress(pos / end, 'Unpacking ChromeOS')
            write_gpt(f, new, total)
    # Without stable_inodes this board's ChromeOS can't make anyone's home folder (it uses fscrypt's IV_INO_LBLK_64).
    state = next(v for v in new.values() if v[3] == 'STATE')
    r = subprocess.run([f'{g.SBIN}/mke2fs', '-q', '-F', '-t', 'ext4', '-b', '4096', '-L', 'STATE', '-O', 'encrypt,stable_inodes,verity', '-E', f'offset={state[1] * 512}', str(out), f'{state[2] // 2}k'], capture_output=True, text=True)
    if r.returncode: raise Failure('The storage for accounts could not be made.\n' + r.stderr[:200])


def ssh_key():
    """The key the app uses to shut ChromeOS down properly. Only this Mac can reach the VM."""
    key = HOME / 'testing_rsa'
    if not key.exists(): subprocess.run(['/usr/bin/ssh-keygen', '-q', '-t', 'rsa', '-b', '3072', '-N', '', '-C', 'chromeos-vm', '-f', str(key)], check=True)
    return subprocess.run(['/usr/bin/ssh-keygen', '-y', '-f', str(key)], capture_output=True, check=True).stdout

def add_drivers(image, first=False):
    r = subprocess.run([sys.executable, str(Path(g.__file__)), str(image), str(PACK)], capture_output=True, text=True)
    if r.returncode: raise Failure((r.stderr.strip() or 'The drivers could not be added.').replace('guest_update: ', ''))
    if first:
        Path(str(image) + '.before-update').unlink(missing_ok=True)               # nothing in it yet
        with tempfile.TemporaryDirectory(prefix='setup', dir='/tmp') as tmp:
            link = Path(tmp, 'image'); link.symlink_to(image); root = g.Root(str(link), tmp); root.write('/root/.ssh/authorized_keys', ssh_key(), '0600', g.label('cros_system_file'))
            root.run(['sif /root/.ssh mode 040700'], True)
    say(r.stdout.strip().splitlines()[-1])


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument('--image', default='images/chromeos.bin'); a.add_argument('--storage', type=int, default=32, metavar='GB'); a.add_argument('--check', action='store_true'); a = a.parse_args()
    image = (HOME / a.image).resolve()
    if a.check:
        if not image.exists(): return 1
        if not (PACK / 'pack.json').exists(): return 0                            # no newer drivers to compare with
        return 2 * subprocess.run([sys.executable, str(Path(g.__file__)), str(image), str(PACK), '--check']).returncode and 2
    if image.exists():
        if (PACK / 'pack.json').exists(): say('@step 1 1 Updating the drivers'); check_mac(); add_drivers(image)
        say('@done'); return 0
    say('@step 1 4 Checking this Mac'); check_mac(); src = json.loads(SOURCE.read_text()); image.parent.mkdir(parents=True, exist_ok=True)
    if shutil.disk_usage(image.parent).free < src['size'] + (12 << 30) and not os.environ.get('SETUP_SKIP_MAC_CHECK'): raise Failure('There is not enough free space. ChromeOS needs about 14 GB to start with, and more as you use it.')
    say(f"@step 2 4 Getting {src['name'].split(' (')[0]} from Google"); file = download(src)
    new = image.with_name(image.name + '.new')
    try:
        say('@step 3 4 Making the disk'); make_disk(file, new, a.storage)
        say('@step 4 4 Adding the drivers'); add_drivers(new, True); os.replace(new, image)            # last: a half-made disk never looks finished
    finally:
        for f in (new, Path(str(new) + '.before-update')): f.unlink(missing_ok=True)
    say('@done'); return 0

if __name__ == '__main__':
    try: sys.exit(main())
    except (Failure, g.Failure, OSError, zipfile.BadZipFile, subprocess.SubprocessError) as e: say('@error ' + str(e).replace('\n', '\\n')); sys.exit(3)
    except KeyboardInterrupt: sys.exit(130)
