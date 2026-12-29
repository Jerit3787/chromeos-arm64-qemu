#!/usr/bin/env python3
"""Takes the driver pack's libraries that come from official images, which can't be shared here.

  collect_libs.py CHROMEOS GENERIC OUT
    CHROMEOS   the unpacked disk image named in guest/source.json: its minigbm, patched with guest/minigbm/patch.py
    GENERIC    a ChromiumOS arm64-generic VM image (tested with R158-16868.39.0): Mesa's OpenGL files
    OUT        the BIN folder of tools/make_pack.sh
The images are only read."""
import subprocess, sys, tempfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent)); import guest_update as g

MESA = {'libEGL.so.1.0.0': 'libEGL.so.1.4.0', 'libGLESv2.so.2.0.0': 'libGLESv2.so.2.1.0', 'libglapi.so.0.0.0': 'libglapi.so.0.0.0', 'dri/virtio_gpu_dri.so': 'virtio_gpu_dri.so'}

def take(image, names):
    with tempfile.TemporaryDirectory(prefix='libs', dir='/tmp') as tmp:      # debugfs can't handle spaces in paths
        link = Path(tmp, 'image'); link.symlink_to(Path(image).resolve()); got = g.Root(str(link), tmp).read_many(['/usr/lib64/' + n for n in names])
    for n in names:
        if got.get('/usr/lib64/' + n, ('',))[0] != 'regular': raise g.Failure(f'{image} has no /usr/lib64/{n}')
    return {n: got['/usr/lib64/' + n][1] for n in names}

def main(chromeos, generic, out):
    out = Path(out); mesa = take(generic, list(MESA)); (out / 'mesa').mkdir(parents=True, exist_ok=True)
    for n, data in mesa.items(): (out / 'mesa' / MESA[n]).write_bytes(data)
    with tempfile.TemporaryDirectory() as tmp:
        original = Path(tmp, 'libminigbm.so'); original.write_bytes(take(chromeos, ['libminigbm.so.1.0.0'])['libminigbm.so.1.0.0'])
        subprocess.run([sys.executable, str(Path(__file__).resolve().parents[1] / 'guest/minigbm/patch.py'), str(original), str(out / 'libminigbm.so')], check=True)

if __name__ == '__main__':
    if len(sys.argv) != 4: sys.exit(__doc__)
    try: main(*sys.argv[1:])
    except (g.Failure, OSError, subprocess.CalledProcessError) as e: sys.exit(f'collect_libs: {e}')
